/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * OpenSSL-backed provider for the AA TLS seam. This belongs to transport/, not
 * the allocation-free, crypto-free protocol engine.
 */
#ifndef AA_TLS_OPENSSL_H
#define AA_TLS_OPENSSL_H

#include <stdbool.h>

#include "../src/aa_tls.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    /* Verify the phone's chain and DNS identity; this is the safe default. */
    AA_TLS_PEER_VERIFY_STRICT = 0,
    /* Match AASDK/OpenAuto interoperability: present HU identity but do not
     * verify the phone server certificate or send SNI. Use only on the paired,
     * password-protected AA link. */
    AA_TLS_PEER_AASDK_COMPAT = 1
} aa_tls_peer_policy;

typedef struct {
    /* Trust anchor for strict phone-certificate verification. Required only in
     * AA_TLS_PEER_VERIFY_STRICT mode. */
    const char *ca_file;
    /* Head-unit client identity. Both are required; never generated here. */
    const char *client_cert_file;
    const char *client_key_file;
    /* DNS name expected in the phone certificate's SAN/CN. Required only in
     * strict mode; omitted in AASDK compatibility mode. */
    const char *peer_name;
    /* Zero-initialized configs retain strict verification. */
    aa_tls_peer_policy peer_policy;
} aa_tls_openssl_config;

typedef struct {
    /* Trust anchor for the head-unit TLS server certificate. Required. */
    const char *ca_file;
    /* Phone-role server identity. Both are required; never generated here. */
    const char *server_cert_file;
    const char *server_key_file;
    /* DNS name expected in the connecting HU certificate's SAN/CN. Required. */
    const char *peer_name;
} aa_tls_openssl_server_config;

typedef struct {
    void *ssl_context;
    void *ssl;
    void *incoming_bio;
    void *outgoing_bio;
    aa_tls_provider provider;
    char peer_name[256];
    bool peer_verified;
    bool verify_peer;
    bool server_mode;
    bool initialized;
    bool wpp_socket_mode;
} aa_tls_openssl;

typedef struct {
    aa_tls_openssl tls;
    int accepted_fd; /* borrowed; caller closes it after destroy */
    bool established;
} aa_wpp_tls_socket;

/* Configure a fresh state. The client certificate/key are always required and
 * caller-supplied. Strict policy also requires CA and peer name. AASDK_COMPAT
 * deliberately skips phone-server certificate verification and SNI. */
aa_tls_status aa_tls_openssl_init(aa_tls_openssl *state,
                                 const aa_tls_openssl_config *config);

/* Server mode is the phone role toward the vehicle HU. It requires a caller-
 * supplied cert/key, an explicit CA for the connecting HU, and peer-name check. */
aa_tls_status aa_tls_openssl_init_server(aa_tls_openssl *state,
                                        const aa_tls_openssl_server_config *config);

/* WPP TCP layer: after WPP setup, the HU is the TLS client and the phone is
 * the TLS server. The accepted fd is borrowed, not closed by destroy.
 * timeout_ms bounds blocking socket I/O. This is separate from the AAP
 * memory-BIO provider above. */
aa_tls_status aa_wpp_tls_socket_init(aa_wpp_tls_socket *socket,
                                     const aa_tls_openssl_config *config,
                                     int accepted_fd, int timeout_ms);
aa_tls_status aa_wpp_tls_socket_handshake(aa_wpp_tls_socket *socket);
aa_tls_status aa_wpp_tls_socket_read(aa_wpp_tls_socket *socket, uint8_t *out,
                                     size_t out_cap, size_t *out_len);
aa_tls_status aa_wpp_tls_socket_write(aa_wpp_tls_socket *socket, const uint8_t *data,
                                      size_t len, size_t *written);
void aa_wpp_tls_socket_destroy(aa_wpp_tls_socket *socket);

/* Release OpenSSL objects. Safe for NULL and for a zero-initialized state. */
void aa_tls_openssl_destroy(aa_tls_openssl *state);

/* NULL until init succeeds; otherwise returns the memory-BIO provider. */
const aa_tls_provider *aa_tls_openssl_provider(aa_tls_openssl *state);

#ifdef __cplusplus
}
#endif

#endif /* AA_TLS_OPENSSL_H */
