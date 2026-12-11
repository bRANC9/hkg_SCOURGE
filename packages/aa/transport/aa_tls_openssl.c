/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * OpenSSL memory-BIO provider for the AA TLS sequencing seam. It acts as a TLS
 * client (the phone is the server) and leaves all TLS records in memory so the
 * AAP session can carry them inside SSL_HANDSHAKE messages.
 */
#include "aa_tls_openssl.h"

#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>

/* The transport uses the stable verification API shared with target OpenSSL 1.0.2. */
#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

static bool nonempty(const char *text)
{
    return text != NULL && text[0] != '\0';
}

/* Enforce DNS identity during certificate verification, before the peer can
 * receive the head-unit client certificate. */
static int verify_peer_callback(int preverified, X509_STORE_CTX *store)
{
    if (!preverified)
        return 0;
    if (X509_STORE_CTX_get_error_depth(store) != 0)
        return 1;
    SSL *ssl = X509_STORE_CTX_get_ex_data(store,
                                          SSL_get_ex_data_X509_STORE_CTX_idx());
    if (ssl == NULL)
        return 0;
    aa_tls_openssl *state = SSL_get_app_data(ssl);
    if (state == NULL || !nonempty(state->peer_name))
        return 0;
    X509 *certificate = X509_STORE_CTX_get_current_cert(store);
    if (certificate == NULL ||
        X509_check_host(certificate, state->peer_name, strlen(state->peer_name),
                        0u, NULL) != 1)
        return 0;
    state->peer_verified = true;
    return 1;
}

static SSL_CTX *ssl_context_new(bool server_mode)
{
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    return SSL_CTX_new(server_mode ? TLS_server_method() : TLS_client_method());
#else
    return SSL_CTX_new(server_mode ? SSLv23_server_method() : SSLv23_client_method());
#endif
}

static bool configure_protocols(SSL_CTX *context)
{
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(context, TLS1_2_VERSION) != 1)
        return false;
#else
    const long disabled = SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 | SSL_OP_NO_TLSv1_1;
    (void)SSL_CTX_set_options(context, disabled);
#endif
#ifdef SSL_OP_NO_COMPRESSION
    (void)SSL_CTX_set_options(context, SSL_OP_NO_COMPRESSION);
#endif
    return true;
}

static aa_tls_status provider_reset(void *opaque)
{
    aa_tls_openssl *state = opaque;
    if (state == NULL || !state->initialized || state->ssl_context == NULL)
        return AA_TLS_ERR_STATE;

    if (state->ssl != NULL) {
        SSL_free((SSL *)state->ssl);
        state->ssl = NULL;
        state->incoming_bio = NULL;
        state->outgoing_bio = NULL;
    }

    SSL *ssl = SSL_new((SSL_CTX *)state->ssl_context);
    if (ssl == NULL)
        return AA_TLS_ERR_PROVIDER;
    BIO *incoming = BIO_new(BIO_s_mem());
    BIO *outgoing = BIO_new(BIO_s_mem());
    if (incoming == NULL || outgoing == NULL) {
        BIO_free(incoming);
        BIO_free(outgoing);
        SSL_free(ssl);
        return AA_TLS_ERR_PROVIDER;
    }
    SSL_set_app_data(ssl, state);
    if (!state->server_mode && nonempty(state->peer_name) &&
        SSL_set_tlsext_host_name(ssl, state->peer_name) != 1) {
        BIO_free(incoming);
        BIO_free(outgoing);
        SSL_free(ssl);
        return AA_TLS_ERR_PROVIDER;
    }
    (void)BIO_set_mem_eof_return(incoming, -1);
    (void)BIO_set_mem_eof_return(outgoing, -1);
    SSL_set_bio(ssl, incoming, outgoing); /* SSL now owns both BIOs. */
    if (state->server_mode)
        SSL_set_accept_state(ssl);
    else
        SSL_set_connect_state(ssl);
    state->ssl = ssl;
    state->incoming_bio = incoming;
    state->outgoing_bio = outgoing;
    state->peer_verified = false;
    return AA_TLS_OK;
}

static aa_tls_status provider_handshake(void *opaque)
{
    aa_tls_openssl *state = opaque;
    if (state == NULL || state->ssl == NULL)
        return AA_TLS_ERR_STATE;
    SSL *ssl = (SSL *)state->ssl;
    const int result = SSL_do_handshake(ssl);
    if (result == 1) {
        if (state->verify_peer &&
            (SSL_get_verify_result(ssl) != X509_V_OK || !state->peer_verified))
            return AA_TLS_ERR_PROVIDER;
        return AA_TLS_ESTABLISHED;
    }
    const int error = SSL_get_error(ssl, result);
    if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE)
        return AA_TLS_OK;
    return AA_TLS_ERR_PROVIDER;
}

static aa_tls_status provider_feed(void *opaque, const uint8_t *data, size_t len)
{
    aa_tls_openssl *state = opaque;
    if (state == NULL || state->ssl == NULL || (data == NULL && len != 0u))
        return AA_TLS_ERR_ARGUMENT;
    if (len == 0u)
        return AA_TLS_OK;
    if (len > (size_t)INT_MAX)
        return AA_TLS_ERR_OVERSIZE;
    const int written = BIO_write((BIO *)state->incoming_bio, data, (int)len);
    return written == (int)len ? AA_TLS_OK : AA_TLS_ERR_PROVIDER;
}

static aa_tls_status provider_take(void *opaque, uint8_t *out, size_t out_cap,
                                  size_t *out_len)
{
    aa_tls_openssl *state = opaque;
    if (state == NULL || state->ssl == NULL || out_len == NULL ||
        (out == NULL && out_cap != 0u))
        return AA_TLS_ERR_ARGUMENT;
    *out_len = 0u;
    const long pending = BIO_ctrl_pending((BIO *)state->outgoing_bio);
    if (pending < 0L)
        return AA_TLS_ERR_PROVIDER;
    if ((unsigned long)pending > out_cap || pending > INT_MAX)
        return AA_TLS_ERR_BUFFER;
    if (pending == 0L)
        return AA_TLS_OK;
    const int count = BIO_read((BIO *)state->outgoing_bio, out, (int)pending);
    if (count < 0 || count != pending)
        return AA_TLS_ERR_PROVIDER;
    *out_len = (size_t)count;
    return AA_TLS_OK;
}

static aa_tls_status provider_write(void *opaque, const uint8_t *data, size_t len)
{
    aa_tls_openssl *state = opaque;
    if (state == NULL || state->ssl == NULL || (data == NULL && len != 0u))
        return AA_TLS_ERR_ARGUMENT;
    if (len == 0u)
        return AA_TLS_OK;
    if (len > (size_t)INT_MAX)
        return AA_TLS_ERR_OVERSIZE;
    const int written = SSL_write((SSL *)state->ssl, data, (int)len);
    return written == (int)len ? AA_TLS_OK : AA_TLS_ERR_PROVIDER;
}

static aa_tls_status provider_read(void *opaque, uint8_t *out, size_t out_cap,
                                 size_t *out_len)
{
    aa_tls_openssl *state = opaque;
    if (state == NULL || state->ssl == NULL || out_len == NULL || out == NULL ||
        out_cap == 0u)
        return AA_TLS_ERR_ARGUMENT;
    *out_len = 0u;
    if (out_cap > (size_t)INT_MAX)
        out_cap = (size_t)INT_MAX;
    const int count = SSL_read((SSL *)state->ssl, out, (int)out_cap);
    if (count > 0) {
        *out_len = (size_t)count;
        return AA_TLS_OK;
    }
    const int error = SSL_get_error((SSL *)state->ssl, count);
    /* AAP may deliver a partial TLS record in one message; keep the provider
     * alive and let the next record drive SSL_read again. */
    if (error == SSL_ERROR_WANT_READ)
        return AA_TLS_OK;
    return AA_TLS_ERR_PROVIDER;
}

static aa_tls_status init_with_files(aa_tls_openssl *state, const char *ca_file,
                                     const char *certificate_file, const char *key_file,
                                     const char *peer_name, bool server_mode,
                                     bool verify_peer)
{
    if (state == NULL || !nonempty(certificate_file) || !nonempty(key_file) ||
        (verify_peer && (!nonempty(ca_file) || !nonempty(peer_name))))
        return AA_TLS_ERR_ARGUMENT;

    const size_t peer_name_len = nonempty(peer_name) ? strlen(peer_name) : 0u;
    if (peer_name_len >= sizeof state->peer_name)
        return AA_TLS_ERR_ARGUMENT;

    memset(state, 0, sizeof *state);
    if (peer_name_len != 0u)
        memcpy(state->peer_name, peer_name, peer_name_len + 1u);
    state->server_mode = server_mode;
    state->verify_peer = verify_peer;
#if OPENSSL_VERSION_NUMBER < 0x10100000L
    if (SSL_library_init() != 1)
        return AA_TLS_ERR_PROVIDER;
    SSL_load_error_strings();
    OpenSSL_add_all_algorithms();
#endif
    ERR_clear_error();
    SSL_CTX *context = ssl_context_new(server_mode);
    if (context == NULL)
        return AA_TLS_ERR_PROVIDER;
    bool ok = configure_protocols(context);
    if (ok && verify_peer)
        ok = SSL_CTX_load_verify_locations(context, ca_file, NULL) == 1;
    if (ok)
        ok = SSL_CTX_use_certificate_chain_file(context, certificate_file) == 1;
    if (ok)
        ok = SSL_CTX_use_PrivateKey_file(context, key_file, SSL_FILETYPE_PEM) == 1;
    if (ok)
        ok = SSL_CTX_check_private_key(context) == 1;
    if (!ok) {
        SSL_CTX_free(context);
        return AA_TLS_ERR_PROVIDER;
    }
    const int verify_mode = server_mode ? (SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT)
                                        : (verify_peer ? SSL_VERIFY_PEER : SSL_VERIFY_NONE);
    SSL_CTX_set_verify(context, verify_mode,
                       verify_peer ? verify_peer_callback : NULL);
    if (verify_peer)
        SSL_CTX_set_verify_depth(context, 4);
    state->ssl_context = context;
    state->initialized = true;
    state->provider.context = state;
    state->provider.reset = provider_reset;
    state->provider.handshake = provider_handshake;
    state->provider.feed = provider_feed;
    state->provider.take = provider_take;
    state->provider.write = provider_write;
    state->provider.read = provider_read;
    return AA_TLS_OK;
}

aa_tls_status aa_tls_openssl_init(aa_tls_openssl *state,
                                 const aa_tls_openssl_config *config)
{
    if (config == NULL ||
        (config->peer_policy != AA_TLS_PEER_VERIFY_STRICT &&
         config->peer_policy != AA_TLS_PEER_AASDK_COMPAT))
        return AA_TLS_ERR_ARGUMENT;
    const bool verify_peer = config->peer_policy == AA_TLS_PEER_VERIFY_STRICT;
    return init_with_files(state, config->ca_file, config->client_cert_file,
                           config->client_key_file, config->peer_name, false,
                           verify_peer);
}

aa_tls_status aa_tls_openssl_init_server(aa_tls_openssl *state,
                                        const aa_tls_openssl_server_config *config)
{
    if (config == NULL)
        return AA_TLS_ERR_ARGUMENT;
    return init_with_files(state, config->ca_file, config->server_cert_file,
                           config->server_key_file, config->peer_name, true, true);
}

void aa_tls_openssl_destroy(aa_tls_openssl *state)
{
    if (state == NULL)
        return;
    if (state->ssl != NULL)
        SSL_free((SSL *)state->ssl);
    if (state->ssl_context != NULL)
        SSL_CTX_free((SSL_CTX *)state->ssl_context);
    memset(state, 0, sizeof *state);
}

const aa_tls_provider *aa_tls_openssl_provider(aa_tls_openssl *state)
{
    return state != NULL && state->initialized && !state->wpp_socket_mode
               ? &state->provider
               : NULL;
}


/* Direct WPP transport: unlike the AAP memory-BIO provider above, WPP performs
 * TLS on the accepted TCP socket first, then carries ordinary AA framing. The
 * caller owns accepted_fd and must close it after aa_wpp_tls_socket_destroy. */
static aa_tls_status wpp_set_socket_timeout(int fd, int timeout_ms)
{
    if (fd < 0 || timeout_ms <= 0)
        return AA_TLS_ERR_ARGUMENT;
    struct timeval timeout;
    timeout.tv_sec = timeout_ms / 1000;
    timeout.tv_usec = (timeout_ms % 1000) * 1000;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout) < 0 ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout) < 0)
        return AA_TLS_ERR_PROVIDER;
    return AA_TLS_OK;
}

aa_tls_status aa_wpp_tls_socket_init(aa_wpp_tls_socket *socket,
                                     const aa_tls_openssl_config *config,
                                     int accepted_fd, int timeout_ms)
{
    if (socket == NULL || config == NULL || accepted_fd < 0 || timeout_ms <= 0)
        return AA_TLS_ERR_ARGUMENT;
    memset(socket, 0, sizeof *socket);
    socket->accepted_fd = accepted_fd;
    const aa_tls_status timeout_status = wpp_set_socket_timeout(accepted_fd, timeout_ms);
    if (timeout_status != AA_TLS_OK)
        return timeout_status;
    const aa_tls_status init_status = aa_tls_openssl_init(&socket->tls, config);
    if (init_status != AA_TLS_OK)
        return init_status;

    SSL *ssl = SSL_new((SSL_CTX *)socket->tls.ssl_context);
    if (ssl == NULL) {
        aa_tls_openssl_destroy(&socket->tls);
        socket->accepted_fd = -1;
        return AA_TLS_ERR_PROVIDER;
    }
    SSL_set_app_data(ssl, &socket->tls);
    if (socket->tls.peer_name[0] != '\0' &&
        SSL_set_tlsext_host_name(ssl, socket->tls.peer_name) != 1) {
        SSL_free(ssl);
        aa_tls_openssl_destroy(&socket->tls);
        socket->accepted_fd = -1;
        return AA_TLS_ERR_PROVIDER;
    }
    if (SSL_set_fd(ssl, accepted_fd) != 1) {
        SSL_free(ssl);
        aa_tls_openssl_destroy(&socket->tls);
        socket->accepted_fd = -1;
        return AA_TLS_ERR_PROVIDER;
    }
    SSL_set_connect_state(ssl); /* The phone is the WPP TLS server. */
    socket->tls.ssl = ssl;
    socket->tls.wpp_socket_mode = true;
    socket->established = false;
    return AA_TLS_OK;
}

aa_tls_status aa_wpp_tls_socket_handshake(aa_wpp_tls_socket *socket)
{
    if (socket == NULL || !socket->tls.initialized || !socket->tls.wpp_socket_mode ||
        socket->tls.ssl == NULL || socket->accepted_fd < 0)
        return AA_TLS_ERR_STATE;
    const int result = SSL_connect((SSL *)socket->tls.ssl);
    if (result == 1) {
        if (socket->tls.verify_peer &&
            (SSL_get_verify_result((SSL *)socket->tls.ssl) != X509_V_OK ||
             !socket->tls.peer_verified))
            return AA_TLS_ERR_PROVIDER;
        socket->established = true;
        return AA_TLS_ESTABLISHED;
    }
    const int error = SSL_get_error((SSL *)socket->tls.ssl, result);
    if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE)
        return AA_TLS_OK;
    return AA_TLS_ERR_PROVIDER;
}

aa_tls_status aa_wpp_tls_socket_read(aa_wpp_tls_socket *socket, uint8_t *out,
                                     size_t out_cap, size_t *out_len)
{
    if (socket == NULL || out == NULL || out_cap == 0u || out_len == NULL ||
        !socket->established || socket->tls.ssl == NULL)
        return AA_TLS_ERR_ARGUMENT;
    *out_len = 0u;
    const int cap = out_cap > (size_t)INT_MAX ? INT_MAX : (int)out_cap;
    const int count = SSL_read((SSL *)socket->tls.ssl, out, cap);
    if (count > 0) {
        *out_len = (size_t)count;
        return AA_TLS_OK;
    }
    const int error = SSL_get_error((SSL *)socket->tls.ssl, count);
    if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE)
        return AA_TLS_OK;
    return AA_TLS_ERR_PROVIDER;
}

aa_tls_status aa_wpp_tls_socket_write(aa_wpp_tls_socket *socket, const uint8_t *data,
                                      size_t len, size_t *written)
{
    if (socket == NULL || (data == NULL && len != 0u) || written == NULL ||
        !socket->established || socket->tls.ssl == NULL)
        return AA_TLS_ERR_ARGUMENT;
    *written = 0u;
    if (len == 0u)
        return AA_TLS_OK;
    if (len > (size_t)INT_MAX)
        return AA_TLS_ERR_OVERSIZE;
    const int count = SSL_write((SSL *)socket->tls.ssl, data, (int)len);
    if (count > 0) {
        *written = (size_t)count;
        return AA_TLS_OK;
    }
    const int error = SSL_get_error((SSL *)socket->tls.ssl, count);
    if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE)
        return AA_TLS_OK;
    return AA_TLS_ERR_PROVIDER;
}

void aa_wpp_tls_socket_destroy(aa_wpp_tls_socket *socket)
{
    if (socket == NULL)
        return;
    aa_tls_openssl_destroy(&socket->tls);
    socket->accepted_fd = -1; /* borrowed descriptor: caller closes it */
    socket->established = false;
}


