/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * In-process fake-phone integration test for the production OpenSSL provider.
 * All test credentials are generated into a temporary directory by the Python
 * runner and are not shipped or used as an AA identity.
 */
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#define OPENSSL_SUPPRESS_DEPRECATED
#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>

#include "../transport/aa_tls_openssl.h"

#define TEST_IO_CAP 8192u

typedef struct {
    SSL_CTX *context;
    SSL *ssl;
    BIO *incoming;
    BIO *outgoing;
    bool established;
} fake_phone;

static unsigned g_failures;

static void check(const char *name, bool condition)
{
    if (!condition) {
        g_failures++;
        (void)fprintf(stderr, "FAIL %s\n", name);
    }
}

static const SSL_METHOD *server_method(void)
{
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    return TLS_server_method();
#else
    return SSLv23_server_method();
#endif
}

static bool fake_phone_init(fake_phone *phone, const char *cert_file,
                            const char *key_file, const char *ca_file)
{
    memset(phone, 0, sizeof *phone);
    phone->context = SSL_CTX_new(server_method());
    if (phone->context == NULL)
        return false;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (SSL_CTX_set_min_proto_version(phone->context, TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(phone->context, TLS1_2_VERSION) != 1)
        return false;
#else
    (void)SSL_CTX_set_options(phone->context,
                              SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 |
                                  SSL_OP_NO_TLSv1_1);
#endif
    if (SSL_CTX_use_certificate_chain_file(phone->context, cert_file) != 1 ||
        SSL_CTX_use_PrivateKey_file(phone->context, key_file, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(phone->context) != 1 ||
        SSL_CTX_load_verify_locations(phone->context, ca_file, NULL) != 1)
        return false;
    SSL_CTX_set_verify(phone->context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT,
                       NULL);
    phone->ssl = SSL_new(phone->context);
    if (phone->ssl == NULL)
        return false;
    phone->incoming = BIO_new(BIO_s_mem());
    phone->outgoing = BIO_new(BIO_s_mem());
    if (phone->incoming == NULL || phone->outgoing == NULL)
        return false;
    (void)BIO_set_mem_eof_return(phone->incoming, -1);
    (void)BIO_set_mem_eof_return(phone->outgoing, -1);
    SSL_set_bio(phone->ssl, phone->incoming, phone->outgoing);
    SSL_set_accept_state(phone->ssl);
    return true;
}

static void fake_phone_destroy(fake_phone *phone)
{
    if (phone == NULL)
        return;
    if (phone->ssl != NULL)
        SSL_free(phone->ssl);
    if (phone->context != NULL)
        SSL_CTX_free(phone->context);
    memset(phone, 0, sizeof *phone);
}

static bool drain_bio(BIO *bio, uint8_t *out, size_t out_cap, size_t *out_len)
{
    const long pending = BIO_ctrl_pending(bio);
    if (pending < 0L || (unsigned long)pending > out_cap || pending > INT_MAX)
        return false;
    *out_len = 0u;
    if (pending == 0L)
        return true;
    const int count = BIO_read(bio, out, (int)pending);
    if (count < 0 || count != pending)
        return false;
    *out_len = (size_t)count;
    return true;
}

static bool fake_phone_handshake_step(fake_phone *phone, const uint8_t *client_data,
                                      size_t client_len, uint8_t *out, size_t out_cap,
                                      size_t *out_len)
{
    if (client_len != 0u) {
        if (client_len > (size_t)INT_MAX ||
            BIO_write(phone->incoming, client_data, (int)client_len) != (int)client_len)
            return false;
    }
    if (!phone->established) {
        const int result = SSL_do_handshake(phone->ssl);
        if (result == 1) {
            phone->established = true;
        } else {
            const int error = SSL_get_error(phone->ssl, result);
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE)
                return false;
        }
    }
    return drain_bio(phone->outgoing, out, out_cap, out_len);
}

static void test_required_identity_config(const char *ca_file,
                                         const char *cert_file,
                                         const char *key_file)
{
    aa_tls_openssl state;
    memset(&state, 0, sizeof state);
    const aa_tls_openssl_config config = {
        .ca_file = ca_file,
        .client_cert_file = cert_file,
        .client_key_file = key_file,
        .peer_name = NULL,
    };
    check("peer name required", aa_tls_openssl_init(&state, &config) == AA_TLS_ERR_ARGUMENT);
    check("failed init exposes no provider", aa_tls_openssl_provider(&state) == NULL);
    aa_tls_openssl_destroy(&state);
}

static bool test_success(const char *cert_file, const char *key_file,
                         const char *phone_ca_file, aa_tls_peer_policy policy,
                         const char *peer_name, const char *label)
{
    aa_tls_openssl state;
    memset(&state, 0, sizeof state);
    const aa_tls_openssl_config config = {
        .ca_file = policy == AA_TLS_PEER_VERIFY_STRICT ? phone_ca_file : NULL,
        .client_cert_file = cert_file,
        .client_key_file = key_file,
        .peer_name = peer_name,
        .peer_policy = policy,
    };
    check(label, aa_tls_openssl_init(&state, &config) == AA_TLS_OK);
    if (aa_tls_openssl_provider(&state) == NULL) {
        aa_tls_openssl_destroy(&state);
        return false;
    }

    fake_phone phone;
    const bool phone_ok = fake_phone_init(&phone, cert_file, key_file, phone_ca_file);
    check("fake phone init", phone_ok);
    if (!phone_ok) {
        fake_phone_destroy(&phone);
        aa_tls_openssl_destroy(&state);
        return false;
    }

    aa_tls tls;
    aa_tls_init(&tls);
    uint8_t client_wire[TEST_IO_CAP];
    uint8_t phone_wire[TEST_IO_CAP];
    size_t client_len = 0u;
    size_t phone_len = 0u;
    const aa_tls_status begin = aa_tls_begin(&tls, aa_tls_openssl_provider(&state),
                                             client_wire, sizeof client_wire, &client_len);
    check("client hello queued", begin == AA_TLS_OK && client_len != 0u);

    bool handshake_ok = begin == AA_TLS_OK;
    for (unsigned round = 0u; handshake_ok && round < 12u; round++) {
        if (!fake_phone_handshake_step(&phone, client_wire, client_len, phone_wire,
                                       sizeof phone_wire, &phone_len)) {
            handshake_ok = false;
            break;
        }
        client_len = 0u;
        const aa_tls_status status = aa_tls_on_handshake(&tls, phone_wire, phone_len,
                                                         client_wire, sizeof client_wire,
                                                         &client_len);
        if (status != AA_TLS_OK) {
            handshake_ok = false;
            break;
        }
        if (aa_tls_is_established(&tls) && phone.established)
            break;
    }
    check(label, handshake_ok && aa_tls_is_established(&tls) &&
                 phone.established &&
                 SSL_get_verify_result(phone.ssl) == X509_V_OK &&
                 (policy == AA_TLS_PEER_AASDK_COMPAT
                      ? SSL_get_servername(phone.ssl, TLSEXT_NAMETYPE_host_name) == NULL
                      : SSL_get_servername(phone.ssl, TLSEXT_NAMETYPE_host_name) != NULL));

    static const uint8_t request[] = "AAP request";
    static const uint8_t response[] = "AAP response";
    uint8_t encrypted[TEST_IO_CAP];
    uint8_t plain[TEST_IO_CAP];
    size_t encrypted_len = 0u;
    size_t plain_len = 0u;
    bool data_ok = handshake_ok && aa_tls_is_established(&tls);
    if (data_ok) {
        data_ok = aa_tls_encrypt(&tls, request, sizeof request - 1u, encrypted,
                                sizeof encrypted, &encrypted_len) == AA_TLS_OK &&
                  encrypted_len != 0u;
    }
    if (data_ok) {
        data_ok = BIO_write(phone.incoming, encrypted, (int)encrypted_len) ==
                  (int)encrypted_len;
    }
    if (data_ok) {
        const int count = SSL_read(phone.ssl, plain, (int)sizeof plain);
        data_ok = count == (int)(sizeof request - 1u) &&
                  memcmp(plain, request, sizeof request - 1u) == 0;
    }
    if (data_ok) {
        const int count = SSL_write(phone.ssl, response, (int)(sizeof response - 1u));
        data_ok = count == (int)(sizeof response - 1u) &&
                  drain_bio(phone.outgoing, encrypted, sizeof encrypted, &encrypted_len);
    }
    if (data_ok) {
        data_ok = aa_tls_decrypt(&tls, encrypted, encrypted_len, plain, sizeof plain,
                                 &plain_len) == AA_TLS_OK &&
                  plain_len == sizeof response - 1u &&
                  memcmp(plain, response, sizeof response - 1u) == 0;
    }
    check(policy == AA_TLS_PEER_AASDK_COMPAT
              ? "AASDK compatibility encrypted request/reply"
              : "encrypted request/reply", data_ok);
    fake_phone_destroy(&phone);
    aa_tls_openssl_destroy(&state);
    return handshake_ok && data_ok;
}

static bool test_wrong_ca(const char *cert_file, const char *key_file,
                          const char *wrong_ca_file)
{
    aa_tls_openssl state;
    memset(&state, 0, sizeof state);
    const aa_tls_openssl_config config = {
        .ca_file = wrong_ca_file,
        .client_cert_file = cert_file,
        .client_key_file = key_file,
        .peer_name = "aa-phone",
    };
    const aa_tls_status init = aa_tls_openssl_init(&state, &config);
    check("wrong-CA provider init", init == AA_TLS_OK);
    if (init != AA_TLS_OK)
        return false;
    fake_phone phone;
    const bool phone_ok = fake_phone_init(&phone, cert_file, key_file, cert_file);
    check("wrong-CA fake phone init", phone_ok);
    if (!phone_ok) {
        fake_phone_destroy(&phone);
        aa_tls_openssl_destroy(&state);
        return false;
    }

    aa_tls tls;
    aa_tls_init(&tls);
    uint8_t client_wire[TEST_IO_CAP];
    uint8_t phone_wire[TEST_IO_CAP];
    size_t client_len = 0u;
    size_t phone_len = 0u;
    aa_tls_status status = aa_tls_begin(&tls, aa_tls_openssl_provider(&state),
                                        client_wire, sizeof client_wire, &client_len);
    bool rejected = status == AA_TLS_OK;
    if (rejected && fake_phone_handshake_step(&phone, client_wire, client_len,
                                             phone_wire, sizeof phone_wire, &phone_len)) {
        status = aa_tls_on_handshake(&tls, phone_wire, phone_len, client_wire,
                                     sizeof client_wire, &client_len);
        rejected = status == AA_TLS_ERR_PROVIDER && tls.state == AA_TLS_FAILED;
    } else {
        rejected = false;
    }
    check("untrusted phone certificate rejected", rejected);
    fake_phone_destroy(&phone);
    aa_tls_openssl_destroy(&state);
    return rejected;
}


static bool test_wrong_peer_name(const char *cert_file, const char *key_file,
                                 const char *ca_file)
{
    aa_tls_openssl state;
    memset(&state, 0, sizeof state);
    const aa_tls_openssl_config config = {
        .ca_file = ca_file,
        .client_cert_file = cert_file,
        .client_key_file = key_file,
        .peer_name = "not-aa-phone",
    };
    const aa_tls_status init = aa_tls_openssl_init(&state, &config);
    check("wrong-name provider init", init == AA_TLS_OK);
    if (init != AA_TLS_OK)
        return false;
    fake_phone phone;
    const bool phone_ok = fake_phone_init(&phone, cert_file, key_file, ca_file);
    check("wrong-name fake phone init", phone_ok);
    if (!phone_ok) {
        fake_phone_destroy(&phone);
        aa_tls_openssl_destroy(&state);
        return false;
    }

    aa_tls tls;
    aa_tls_init(&tls);
    uint8_t client_wire[TEST_IO_CAP];
    uint8_t phone_wire[TEST_IO_CAP];
    size_t client_len = 0u;
    size_t phone_len = 0u;
    aa_tls_status status = aa_tls_begin(&tls, aa_tls_openssl_provider(&state),
                                        client_wire, sizeof client_wire, &client_len);
    bool rejected = status == AA_TLS_OK;
    if (rejected && fake_phone_handshake_step(&phone, client_wire, client_len,
                                             phone_wire, sizeof phone_wire, &phone_len)) {
        status = aa_tls_on_handshake(&tls, phone_wire, phone_len, client_wire,
                                     sizeof client_wire, &client_len);
        rejected = status == AA_TLS_ERR_PROVIDER && tls.state == AA_TLS_FAILED;
    } else {
        rejected = false;
    }
    check("wrong phone hostname rejected", rejected);
    fake_phone_destroy(&phone);
    aa_tls_openssl_destroy(&state);
    return rejected;
}


typedef struct {
    SSL_CTX *context;
    SSL *ssl;
    BIO *incoming;
    BIO *outgoing;
    bool established;
} fake_hu_client;

static bool fake_hu_init(fake_hu_client *hu, const char *cert_file,
                         const char *key_file, const char *ca_file)
{
    memset(hu, 0, sizeof *hu);
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    hu->context = SSL_CTX_new(TLS_client_method());
#else
    hu->context = SSL_CTX_new(SSLv23_client_method());
#endif
    if (hu->context == NULL)
        return false;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (SSL_CTX_set_min_proto_version(hu->context, TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(hu->context, TLS1_2_VERSION) != 1)
        return false;
#else
    (void)SSL_CTX_set_options(hu->context,
                              SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 |
                                  SSL_OP_NO_TLSv1_1);
#endif
    if (SSL_CTX_load_verify_locations(hu->context, ca_file, NULL) != 1 ||
        SSL_CTX_use_certificate_chain_file(hu->context, cert_file) != 1 ||
        SSL_CTX_use_PrivateKey_file(hu->context, key_file, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(hu->context) != 1)
        return false;
    SSL_CTX_set_verify(hu->context, SSL_VERIFY_PEER, NULL);
    hu->ssl = SSL_new(hu->context);
    if (hu->ssl == NULL)
        return false;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (SSL_set1_host(hu->ssl, "aa-phone") != 1)
        return false;
#endif
    if (SSL_set_tlsext_host_name(hu->ssl, "aa-phone") != 1)
        return false;
    hu->incoming = BIO_new(BIO_s_mem());
    hu->outgoing = BIO_new(BIO_s_mem());
    if (hu->incoming == NULL || hu->outgoing == NULL)
        return false;
    (void)BIO_set_mem_eof_return(hu->incoming, -1);
    (void)BIO_set_mem_eof_return(hu->outgoing, -1);
    SSL_set_bio(hu->ssl, hu->incoming, hu->outgoing);
    SSL_set_connect_state(hu->ssl);
    return true;
}

static void fake_hu_destroy(fake_hu_client *hu)
{
    if (hu == NULL)
        return;
    if (hu->ssl != NULL)
        SSL_free(hu->ssl);
    if (hu->context != NULL)
        SSL_CTX_free(hu->context);
    memset(hu, 0, sizeof *hu);
}

static bool fake_hu_handshake_step(fake_hu_client *hu, const uint8_t *incoming,
                                   size_t incoming_len, uint8_t *out, size_t out_cap,
                                   size_t *out_len)
{
    if (incoming_len != 0u) {
        if (incoming_len > (size_t)INT_MAX ||
            BIO_write(hu->incoming, incoming, (int)incoming_len) != (int)incoming_len)
            return false;
    }
    if (!hu->established) {
        const int result = SSL_do_handshake(hu->ssl);
        if (result == 1) {
            hu->established = true;
        } else {
            const int error = SSL_get_error(hu->ssl, result);
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE)
                return false;
        }
    }
    return drain_bio(hu->outgoing, out, out_cap, out_len);
}

static bool drive_server_handshake(aa_tls *tls, fake_hu_client *hu)
{
    uint8_t hu_wire[TEST_IO_CAP];
    uint8_t server_wire[TEST_IO_CAP];
    size_t hu_len = 0u;
    size_t server_len = 0u;
    if (!fake_hu_handshake_step(hu, NULL, 0u, hu_wire, sizeof hu_wire, &hu_len) ||
        hu_len == 0u)
        return false;

    for (unsigned round = 0u; round < 12u; round++) {
        const aa_tls_status status = aa_tls_on_handshake(tls, hu_wire, hu_len,
                                                         server_wire, sizeof server_wire,
                                                         &server_len);
        if (status != AA_TLS_OK)
            return false;
        hu_len = 0u;
        if (server_len != 0u &&
            !fake_hu_handshake_step(hu, server_wire, server_len, hu_wire,
                                    sizeof hu_wire, &hu_len))
            return false;
        if (aa_tls_is_established(tls) && hu->established)
            return true;
    }
    return false;
}

static bool test_server_provider(const char *cert_file, const char *key_file,
                                 const char *ca_file)
{
    aa_tls_openssl state;
    memset(&state, 0, sizeof state);
    const aa_tls_openssl_server_config config = {
        .ca_file = ca_file,
        .server_cert_file = cert_file,
        .server_key_file = key_file,
        .peer_name = "aa-phone",
    };
    const aa_tls_status init = aa_tls_openssl_init_server(&state, &config);
    check("server provider init", init == AA_TLS_OK);
    if (init != AA_TLS_OK)
        return false;
    fake_hu_client hu;
    const bool hu_ok = fake_hu_init(&hu, cert_file, key_file, ca_file);
    check("fake HU TLS client init", hu_ok);
    if (!hu_ok) {
        fake_hu_destroy(&hu);
        aa_tls_openssl_destroy(&state);
        return false;
    }

    aa_tls tls;
    aa_tls_init(&tls);
    uint8_t first_flight[TEST_IO_CAP];
    size_t first_len = 0u;
    const aa_tls_status begin = aa_tls_begin(&tls, aa_tls_openssl_provider(&state),
                                             first_flight, sizeof first_flight, &first_len);
    check("server waits for client hello", begin == AA_TLS_OK && first_len == 0u &&
                                               tls.state == AA_TLS_HANDSHAKING);
    const bool handshake_ok = begin == AA_TLS_OK && drive_server_handshake(&tls, &hu);
    check("server mutual TLS handshake", handshake_ok && aa_tls_is_established(&tls) &&
                                            hu.established &&
                                            SSL_get_verify_result(hu.ssl) == X509_V_OK);

    static const uint8_t request[] = "vehicle request";
    static const uint8_t response[] = "vehicle reply";
    uint8_t wire[TEST_IO_CAP];
    uint8_t plain[TEST_IO_CAP];
    size_t wire_len = 0u;
    size_t plain_len = 0u;
    bool data_ok = handshake_ok;
    if (data_ok) {
        const int written = SSL_write(hu.ssl, request, (int)(sizeof request - 1u));
        data_ok = written == (int)(sizeof request - 1u) &&
                  drain_bio(hu.outgoing, wire, sizeof wire, &wire_len);
    }
    if (data_ok) {
        data_ok = aa_tls_decrypt(&tls, wire, wire_len, plain, sizeof plain, &plain_len) ==
                      AA_TLS_OK &&
                  plain_len == sizeof request - 1u &&
                  memcmp(plain, request, sizeof request - 1u) == 0;
    }
    if (data_ok) {
        data_ok = aa_tls_encrypt(&tls, response, sizeof response - 1u, wire,
                                 sizeof wire, &wire_len) == AA_TLS_OK &&
                  wire_len != 0u &&
                  BIO_write(hu.incoming, wire, (int)wire_len) == (int)wire_len;
    }
    if (data_ok) {
        const int count = SSL_read(hu.ssl, plain, (int)sizeof plain);
        data_ok = count == (int)(sizeof response - 1u) &&
                  memcmp(plain, response, sizeof response - 1u) == 0;
    }
    check("server encrypted request/reply", data_ok);
    fake_hu_destroy(&hu);
    aa_tls_openssl_destroy(&state);
    return handshake_ok && data_ok;
}

static bool test_server_wrong_peer_name(const char *cert_file, const char *key_file,
                                        const char *ca_file)
{
    aa_tls_openssl state;
    memset(&state, 0, sizeof state);
    const aa_tls_openssl_server_config config = {
        .ca_file = ca_file,
        .server_cert_file = cert_file,
        .server_key_file = key_file,
        .peer_name = "not-aa-phone",
    };
    if (aa_tls_openssl_init_server(&state, &config) != AA_TLS_OK)
        return false;
    fake_hu_client hu;
    const bool hu_ok = fake_hu_init(&hu, cert_file, key_file, ca_file);
    if (!hu_ok) {
        fake_hu_destroy(&hu);
        aa_tls_openssl_destroy(&state);
        return false;
    }
    aa_tls tls;
    aa_tls_init(&tls);
    uint8_t out[TEST_IO_CAP];
    size_t out_len = 0u;
    bool rejected = aa_tls_begin(&tls, aa_tls_openssl_provider(&state), out,
                                 sizeof out, &out_len) == AA_TLS_OK && out_len == 0u;
    uint8_t hu_wire[TEST_IO_CAP];
    uint8_t server_wire[TEST_IO_CAP];
    size_t hu_len = 0u;
    size_t server_len = 0u;
    if (rejected)
        rejected = fake_hu_handshake_step(&hu, NULL, 0u, hu_wire, sizeof hu_wire,
                                          &hu_len) && hu_len != 0u;
    for (unsigned round = 0u; rejected && round < 8u; round++) {
        const aa_tls_status status = aa_tls_on_handshake(&tls, hu_wire, hu_len,
                                                         server_wire, sizeof server_wire,
                                                         &server_len);
        if (status == AA_TLS_ERR_PROVIDER) {
            rejected = tls.state == AA_TLS_FAILED;
            break;
        }
        if (status != AA_TLS_OK || server_len == 0u ||
            !fake_hu_handshake_step(&hu, server_wire, server_len, hu_wire,
                                    sizeof hu_wire, &hu_len)) {
            rejected = false;
            break;
        }
    }
    check("server rejects wrong client name", rejected && tls.state == AA_TLS_FAILED);
    fake_hu_destroy(&hu);
    aa_tls_openssl_destroy(&state);
    return rejected && tls.state == AA_TLS_FAILED;
}


static int fake_phone_raw_tls_server(int fd, const char *cert_file, const char *key_file,
                                     const char *ca_file)
{
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    SSL_CTX *context = SSL_CTX_new(TLS_server_method());
#else
    SSL_CTX *context = SSL_CTX_new(SSLv23_server_method());
#endif
    if (context == NULL)
        return 1;
#if OPENSSL_VERSION_NUMBER >= 0x10100000L
    if (SSL_CTX_set_min_proto_version(context, TLS1_2_VERSION) != 1 ||
        SSL_CTX_set_max_proto_version(context, TLS1_2_VERSION) != 1) {
        SSL_CTX_free(context);
        return 2;
    }
#else
    (void)SSL_CTX_set_options(context,
                              SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_TLSv1 |
                                  SSL_OP_NO_TLSv1_1);
#endif
    if (SSL_CTX_use_certificate_chain_file(context, cert_file) != 1 ||
        SSL_CTX_use_PrivateKey_file(context, key_file, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(context) != 1 ||
        SSL_CTX_load_verify_locations(context, ca_file, NULL) != 1) {
        SSL_CTX_free(context);
        return 3;
    }
    SSL_CTX_set_verify(context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, NULL);
    SSL *ssl = SSL_new(context);
    if (ssl == NULL || SSL_set_fd(ssl, fd) != 1) {
        SSL_free(ssl);
        SSL_CTX_free(context);
        return 4;
    }
    SSL_set_accept_state(ssl);
    int result = 5;
    if (SSL_accept(ssl) == 1 && SSL_get_verify_result(ssl) == X509_V_OK) {
        X509 *peer = SSL_get_peer_certificate(ssl);
        if (peer != NULL) {
            static const uint8_t expected[] = {0u, 0u, 0u, 2u, 0u, 1u};
            uint8_t input[16];
            const int count = SSL_read(ssl, input, (int)sizeof input);
            if (count == (int)sizeof expected && memcmp(input, expected, sizeof expected) == 0) {
                static const uint8_t reply[] = {0u, 0u, 0u, 2u, 0u, 2u};
                result = SSL_write(ssl, reply, (int)sizeof reply) == (int)sizeof reply ? 0 : 6;
            }
            X509_free(peer);
        }
    }
    SSL_free(ssl);
    SSL_CTX_free(context);
    return result;
}

static void test_wpp_socket_tls(const char *cert_file, const char *key_file,
                                const char *ca_file)
{
    int sockets[2] = {-1, -1};
    check("WPP TLS socketpair", socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) == 0);
    if (sockets[0] < 0 || sockets[1] < 0)
        return;
    const pid_t phone = fork();
    check("WPP TLS fake phone fork", phone >= 0);
    if (phone < 0) {
        close(sockets[0]);
        close(sockets[1]);
        return;
    }
    if (phone == 0) {
        close(sockets[0]);
        const int result = fake_phone_raw_tls_server(sockets[1], cert_file, key_file, ca_file);
        close(sockets[1]);
        _exit(result);
    }
    close(sockets[1]);

    aa_wpp_tls_socket connection;
    memset(&connection, 0, sizeof connection);
    const aa_tls_openssl_config config = {
        .ca_file = ca_file,
        .client_cert_file = cert_file,
        .client_key_file = key_file,
        .peer_name = "aa-phone",
        .peer_policy = AA_TLS_PEER_VERIFY_STRICT,
    };
    const aa_tls_status initialized = aa_wpp_tls_socket_init(&connection, &config,
                                                              sockets[0], 5000);
    check("WPP direct TLS socket init", initialized == AA_TLS_OK);
    check("WPP direct TLS does not expose AAP memory provider",
          aa_tls_openssl_provider(&connection.tls) == NULL);
    const aa_tls_status handshake = initialized == AA_TLS_OK
                                        ? aa_wpp_tls_socket_handshake(&connection)
                                        : AA_TLS_ERR_STATE;
    check("WPP direct TLS phone-server handshake", handshake == AA_TLS_ESTABLISHED &&
                                                       connection.established);
    static const uint8_t request[] = {0u, 0u, 0u, 2u, 0u, 1u};
    static const uint8_t expected_reply[] = {0u, 0u, 0u, 2u, 0u, 2u};
    size_t written = 0u;
    check("WPP direct TLS raw AA-frame write",
          handshake == AA_TLS_ESTABLISHED &&
              aa_wpp_tls_socket_write(&connection, request, sizeof request, &written) ==
                  AA_TLS_OK && written == sizeof request);
    uint8_t reply[16];
    size_t reply_len = 0u;
    const aa_tls_status read_status = aa_wpp_tls_socket_read(
        &connection, reply, sizeof reply, &reply_len);
    check("WPP direct TLS raw AA-frame read",
          read_status == AA_TLS_OK && reply_len == sizeof expected_reply &&
              memcmp(reply, expected_reply, sizeof expected_reply) == 0);
    aa_wpp_tls_socket_destroy(&connection);
    close(sockets[0]);
    int phone_status = 0;
    check("WPP TLS fake phone exits", waitpid(phone, &phone_status, 0) == phone &&
                                             WIFEXITED(phone_status) &&
                                             WEXITSTATUS(phone_status) == 0);
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        (void)fprintf(stderr, "usage: %s <cert.pem> <key.pem> <ca.pem> <wrong-ca.pem>\n",
                      argv[0]);
        return 2;
    }
    test_required_identity_config(argv[3], argv[1], argv[2]);
    (void)test_success(argv[1], argv[2], argv[3], AA_TLS_PEER_VERIFY_STRICT,
                       "aa-phone", "strict TLS handshake");
    (void)test_success(argv[1], argv[2], argv[3], AA_TLS_PEER_AASDK_COMPAT,
                       NULL, "AASDK compatibility TLS handshake");
    (void)test_wrong_ca(argv[1], argv[2], argv[4]);
    (void)test_wrong_peer_name(argv[1], argv[2], argv[3]);
    (void)test_server_provider(argv[1], argv[2], argv[3]);
    (void)test_server_wrong_peer_name(argv[1], argv[2], argv[3]);
    test_wpp_socket_tls(argv[1], argv[2], argv[3]);
    if (g_failures != 0u)
        return 1;
    (void)puts("aa_tls_openssl: all checks passed");
    return 0;
}
