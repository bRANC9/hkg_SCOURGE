/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Opt-in raw WPP/TLS probe. The supplied FIFO tap is external; this program does
 * not register vendor ListenSPP or issue BSA/UIPC ioctls. TLS plaintext is kept
 * opaque and only its length is reported.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/socket.h>
#include <unistd.h>

#include "../src/aa_btboot.h"
#include "../transport/aa_tls_openssl.h"
#include "../transport/aa_wpp_fifo.h"

#define WPP_PROBE_CONFIG_LINE 256u
#define WPP_PROBE_PAYLOAD 8192u
#define WPP_PROBE_MAX_MESSAGES 32u
#define WPP_PROBE_DEFAULT_TIMEOUT_MS 30000

typedef struct {
    const char *rx_fifo;
    const char *tx_fifo;
    const char *ap_config;
    const char *bind_address;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    const char *peer_name;
    bool aasdk_compat;
    uint16_t port;
    int timeout_ms;
} probe_args;

typedef struct {
    aa_btboot_info info;
    char address[AA_BTBOOT_MAX_IP + 1u];
    uint32_t ap_type;
} ap_config;

typedef struct {
    int fd;
    uint16_t port;
} probe_tcp_listener;

static volatile sig_atomic_t stop_requested;

static void on_signal(int signum)
{
    (void)signum;
    stop_requested = 1;
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return -1;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static bool open_listener(probe_tcp_listener *listener, const char *bind_address, uint16_t port)
{
    if (listener == NULL || bind_address == NULL)
        return false;
    listener->fd = -1;
    listener->port = 0u;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, bind_address, &address.sin_addr) != 1 ||
        bind(fd, (struct sockaddr *)&address, sizeof address) != 0 || listen(fd, 1) != 0) {
        (void)close(fd);
        return false;
    }
    socklen_t address_len = sizeof address;
    if (getsockname(fd, (struct sockaddr *)&address, &address_len) != 0) {
        (void)close(fd);
        return false;
    }
    listener->fd = fd;
    listener->port = ntohs(address.sin_port);
    return true;
}

static void close_listener(probe_tcp_listener *listener)
{
    if (listener != NULL && listener->fd >= 0)
        (void)close(listener->fd);
    if (listener != NULL) {
        listener->fd = -1;
        listener->port = 0u;
    }
}

static int accept_peer(probe_tcp_listener *listener, int timeout_ms)
{
    if (listener == NULL || listener->fd < 0)
        return -1;
    struct pollfd pfd = { .fd = listener->fd, .events = POLLIN, .revents = 0 };
    int ready;
    do { ready = poll(&pfd, 1u, timeout_ms); } while (ready < 0 && errno == EINTR);
    if (ready <= 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        if (ready == 0)
            errno = ETIMEDOUT;
        return -1;
    }
    int peer;
    do { peer = accept(listener->fd, NULL, NULL); } while (peer < 0 && errno == EINTR);
    return peer;
}

static int remaining_ms(int timeout_ms, int64_t started)
{
    if (timeout_ms < 0 || started < 0)
        return timeout_ms;
    const int64_t now = monotonic_ms();
    if (now < 0)
        return timeout_ms;
    const int64_t elapsed = now - started;
    if (elapsed >= timeout_ms)
        return 0;
    return timeout_ms - (int)elapsed;
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        text++;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return text;
}

static bool copy_field(char *out, size_t cap, const char *value)
{
    const size_t len = strlen(value);
    if (len == 0u || len >= cap)
        return false;
    memcpy(out, value, len + 1u);
    return true;
}

static bool parse_u32(const char *text, uint32_t *out)
{
    if (text == NULL || text[0] == '\0' || out == NULL)
        return false;
    char *end = NULL;
    errno = 0;
    const unsigned long value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value > UINT32_MAX)
        return false;
    *out = (uint32_t)value;
    return true;
}

static bool read_ap_config(const char *path, ap_config *config)
{
    if (path == NULL || config == NULL)
        return false;
    memset(config, 0, sizeof *config);
    config->info.security_mode = AA_BTBOOT_SECURITY_WPA2_PERSONAL;
    config->ap_type = AA_BTBOOT_AP_STATIC;
    FILE *file = fopen(path, "rb");
    if (file == NULL)
        return false;

    enum { SEEN_SSID = 1u, SEEN_KEY = 2u, SEEN_BSSID = 4u,
           SEEN_ADDRESS = 8u, SEEN_SECURITY = 16u, SEEN_AP_TYPE = 32u };
    unsigned seen = 0u;
    char line[WPP_PROBE_CONFIG_LINE];
    bool ok = true;
    while (fgets(line, sizeof line, file) != NULL) {
        if (strchr(line, '\n') == NULL && !feof(file)) {
            ok = false;
            break;
        }
        char *entry = trim(line);
        if (entry[0] == '\0' || entry[0] == '#')
            continue;
        char *equals = strchr(entry, '=');
        if (equals == NULL) {
            ok = false;
            break;
        }
        *equals++ = '\0';
        char *name = trim(entry);
        char *value = trim(equals);
        unsigned bit = 0u;
        bool field_ok = false;
        if (strcmp(name, "ssid") == 0) {
            bit = SEEN_SSID;
            field_ok = copy_field(config->info.ssid, sizeof config->info.ssid, value);
        } else if (strcmp(name, "key") == 0) {
            bit = SEEN_KEY;
            field_ok = copy_field(config->info.key, sizeof config->info.key, value);
        } else if (strcmp(name, "bssid") == 0) {
            bit = SEEN_BSSID;
            field_ok = copy_field(config->info.bssid, sizeof config->info.bssid, value);
        } else if (strcmp(name, "address") == 0) {
            bit = SEEN_ADDRESS;
            field_ok = copy_field(config->address, sizeof config->address, value);
        } else if (strcmp(name, "security_mode") == 0) {
            bit = SEEN_SECURITY;
            field_ok = parse_u32(value, &config->info.security_mode);
        } else if (strcmp(name, "ap_type") == 0) {
            bit = SEEN_AP_TYPE;
            field_ok = parse_u32(value, &config->ap_type);
        } else {
            ok = false;
            break;
        }
        if ((seen & bit) != 0u || !field_ok) {
            ok = false;
            break;
        }
        seen |= bit;
    }
    if (ferror(file))
        ok = false;
    (void)fclose(file);
    const unsigned required = SEEN_SSID | SEEN_KEY | SEEN_BSSID | SEEN_ADDRESS | SEEN_AP_TYPE;
    return ok && (seen & required) == required;
}

static void usage(FILE *stream, const char *program)
{
    (void)fprintf(stream,
        "usage: %s --rx-fifo PATH --tx-fifo PATH --ap-config FILE --cert FILE --key FILE "
        "[--ca FILE --peer-name DNS] [--aasdk-compat] [--bind IPv4] [--port N] [--timeout-ms N]\n"
        "WPP tap/provider and ListenSPP are external prerequisites; default bind is 127.0.0.1.\n",
        program);
}

static bool parse_port(const char *text, uint16_t *port)
{
    uint32_t value = 0u;
    if (!parse_u32(text, &value) || value > 65535u)
        return false;
    *port = (uint16_t)value;
    return true;
}

static bool parse_args(int argc, char **argv, probe_args *args)
{
    args->rx_fifo = NULL;
    args->tx_fifo = NULL;
    args->ap_config = NULL;
    args->bind_address = "127.0.0.1";
    args->ca_file = NULL;
    args->cert_file = NULL;
    args->key_file = NULL;
    args->peer_name = NULL;
    args->aasdk_compat = false;
    args->port = 5288u;
    args->timeout_ms = WPP_PROBE_DEFAULT_TIMEOUT_MS;
    for (int i = 1; i < argc; i++) {
        const char *option = argv[i];
        if (strcmp(option, "--aasdk-compat") == 0) {
            args->aasdk_compat = true;
            continue;
        }
        if (i + 1 >= argc)
            return false;
        const char *value = argv[++i];
        if (strcmp(option, "--rx-fifo") == 0)
            args->rx_fifo = value;
        else if (strcmp(option, "--tx-fifo") == 0)
            args->tx_fifo = value;
        else if (strcmp(option, "--ap-config") == 0)
            args->ap_config = value;
        else if (strcmp(option, "--bind") == 0)
            args->bind_address = value;
        else if (strcmp(option, "--port") == 0) {
            if (!parse_port(value, &args->port))
                return false;
        } else if (strcmp(option, "--timeout-ms") == 0) {
            uint32_t timeout = 0u;
            if (!parse_u32(value, &timeout) || timeout == 0u || timeout > 300000u)
                return false;
            args->timeout_ms = (int)timeout;
        } else if (strcmp(option, "--ca") == 0)
            args->ca_file = value;
        else if (strcmp(option, "--cert") == 0)
            args->cert_file = value;
        else if (strcmp(option, "--key") == 0)
            args->key_file = value;
        else if (strcmp(option, "--peer-name") == 0)
            args->peer_name = value;
        else
            return false;
    }
    if (args->rx_fifo == NULL || args->tx_fifo == NULL || args->ap_config == NULL ||
        args->cert_file == NULL || args->key_file == NULL)
        return false;
    return args->aasdk_compat || (args->ca_file != NULL && args->peer_name != NULL);
}

static bool send_packed_wpp(aa_wpp_fifo *fifo, const uint8_t *packet, size_t packet_len,
                            int timeout_ms, uint16_t *message_id)
{
    uint16_t id = 0u;
    const uint8_t *body = NULL;
    size_t body_len = 0u;
    size_t consumed = 0u;
    if (aa_btboot_unpack(packet, packet_len, false, &id, &body, &body_len, &consumed) != AA_BTBOOT_OK ||
        consumed != packet_len)
        return false;
    if (aa_wpp_fifo_write_packet(fifo, id, body, body_len, timeout_ms) != AA_WPP_FIFO_OK)
        return false;
    if (message_id != NULL)
        *message_id = id;
    return true;
}

static bool wait_tls_handshake(aa_wpp_tls_socket *socket, int timeout_ms)
{
    const int64_t start = monotonic_ms();
    for (;;) {
        const aa_tls_status status = aa_wpp_tls_socket_handshake(socket);
        if (status == AA_TLS_ESTABLISHED)
            return true;
        if (status != AA_TLS_OK)
            return false;
        if (remaining_ms(timeout_ms, start) == 0)
            return false;
        const struct timespec pause = { .tv_sec = 0, .tv_nsec = 10000000L };
        (void)nanosleep(&pause, NULL);
    }
}

static bool read_tls_payload(aa_wpp_tls_socket *socket, int fd, int timeout_ms,
                             size_t *payload_len)
{
    uint8_t payload[WPP_PROBE_PAYLOAD];
    const int64_t start = monotonic_ms();
    *payload_len = 0u;
    for (;;) {
        const aa_tls_status status = aa_wpp_tls_socket_read(socket, payload, sizeof payload,
                                                             payload_len);
        if (status != AA_TLS_OK)
            return false;
        if (*payload_len != 0u)
            return true;
        const int remaining = remaining_ms(timeout_ms, start);
        if (remaining == 0)
            return false;
        struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
        int rc;
        do { rc = poll(&pfd, 1u, remaining); } while (rc < 0 && errno == EINTR);
        if (rc <= 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0)
            return false;
    }
}

static int run_probe(const probe_args *args)
{
    ap_config ap;
    if (!read_ap_config(args->ap_config, &ap)) {
        (void)fprintf(stderr, "aa_wpp_tls_probe: AP config rejected\n");
        return 2;
    }
    aa_wpp_fifo fifo;
    memset(&fifo, 0, sizeof fifo);
    fifo.rx_fd = -1; fifo.tx_fd = -1;
    if (aa_wpp_fifo_open_paths(&fifo, args->rx_fifo, args->tx_fifo, false) != AA_WPP_FIFO_OK) {
        (void)fprintf(stderr, "aa_wpp_tls_probe: tap FIFO open failed\n");
        return 1;
    }
    probe_tcp_listener listener;
    if (!open_listener(&listener, args->bind_address, args->port)) {
        aa_wpp_fifo_close(&fifo);
        (void)fprintf(stderr, "aa_wpp_tls_probe: TCP listener open failed\n");
        return 1;
    }
    (void)setvbuf(stdout, NULL, _IONBF, 0);
    (void)printf("tcp_port=%u\n", (unsigned)listener.port);

    aa_btboot boot;
    aa_btboot_reset(&boot);
    aa_btboot_start start;
    memset(&start, 0, sizeof start);
    memcpy(start.ip, ap.address, strlen(ap.address) + 1u);
    start.port = listener.port;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    if (aa_btboot_set_credentials(&boot, &ap.info) != AA_BTBOOT_OK ||
        aa_btboot_begin(&boot, &start, packet, sizeof packet, &packet_len) != AA_BTBOOT_OK ||
        !send_packed_wpp(&fifo, packet, packet_len, args->timeout_ms, NULL)) {
        close_listener(&listener);
        aa_wpp_fifo_close(&fifo);
        (void)fprintf(stderr, "aa_wpp_tls_probe: WPP start send failed\n");
        return 1;
    }
    (void)printf("wpp_tx_id=%u\n", (unsigned)AA_BTBOOT_MSG_START_REQUEST);

    unsigned messages = 0u;
    while (!stop_requested && boot.state != AA_BTBOOT_CONNECTED &&
           messages < WPP_PROBE_MAX_MESSAGES) {
        uint16_t id = 0u;
        uint8_t body[AA_BTBOOT_MAX_BODY];
        size_t body_len = 0u;
        const aa_wpp_fifo_status read_status = aa_wpp_fifo_read_packet(
            &fifo, args->timeout_ms, &id, body, sizeof body, &body_len);
        if (read_status != AA_WPP_FIFO_OK) {
            (void)fprintf(stderr, "aa_wpp_tls_probe: WPP read failed (%s)\n",
                          aa_wpp_fifo_status_name(read_status));
            close_listener(&listener); aa_wpp_fifo_close(&fifo);
            return 1;
        }
        messages++;
        (void)printf("wpp_rx_id=%u\n", (unsigned)id);
        uint8_t reply[AA_BTBOOT_MAX_PACKET];
        size_t reply_len = 0u;
        const aa_btboot_status boot_status = aa_btboot_on_packet(
            &boot, id, body, body_len, reply, sizeof reply, &reply_len);
        if (boot_status != AA_BTBOOT_OK) {
            (void)printf("wpp_rejected=1 id=%u result=%s\n", (unsigned)id,
                         aa_btboot_status_name(boot_status));
            close_listener(&listener); aa_wpp_fifo_close(&fifo);
            return 1;
        }
        if (reply_len != 0u) {
            uint16_t reply_id = 0u;
            if (!send_packed_wpp(&fifo, reply, reply_len, args->timeout_ms, &reply_id)) {
                close_listener(&listener); aa_wpp_fifo_close(&fifo);
                (void)fprintf(stderr, "aa_wpp_tls_probe: WPP reply send failed\n");
                return 1;
            }
            (void)printf("wpp_tx_id=%u\n", (unsigned)reply_id);
        }
    }
    if (stop_requested || boot.state != AA_BTBOOT_CONNECTED) {
        close_listener(&listener); aa_wpp_fifo_close(&fifo);
        (void)fprintf(stderr, "aa_wpp_tls_probe: WPP bootstrap incomplete\n");
        return 1;
    }
    (void)printf("wpp_connected=1\n");

    const int peer_fd = accept_peer(&listener, args->timeout_ms);
    if (peer_fd < 0) {
        close_listener(&listener); aa_wpp_fifo_close(&fifo);
        (void)fprintf(stderr, "aa_wpp_tls_probe: TCP accept failed\n");
        return 1;
    }
    const aa_tls_openssl_config tls_config = {
        .ca_file = args->ca_file,
        .client_cert_file = args->cert_file,
        .client_key_file = args->key_file,
        .peer_name = args->peer_name,
        .peer_policy = args->aasdk_compat ? AA_TLS_PEER_AASDK_COMPAT : AA_TLS_PEER_VERIFY_STRICT,
    };
    aa_wpp_tls_socket tls_socket;
    memset(&tls_socket, 0, sizeof tls_socket);
    aa_tls_status tls_status = aa_wpp_tls_socket_init(&tls_socket, &tls_config, peer_fd,
                                                      args->timeout_ms);
    if (tls_status != AA_TLS_OK || !wait_tls_handshake(&tls_socket, args->timeout_ms)) {
        aa_wpp_tls_socket_destroy(&tls_socket);
        (void)close(peer_fd);
        close_listener(&listener); aa_wpp_fifo_close(&fifo);
        (void)fprintf(stderr, "aa_wpp_tls_probe: raw WPP TLS handshake failed\n");
        return 1;
    }
    (void)printf("tls=established\n");
    size_t payload_len = 0u;
    if (!read_tls_payload(&tls_socket, peer_fd, args->timeout_ms, &payload_len)) {
        aa_wpp_tls_socket_destroy(&tls_socket);
        (void)close(peer_fd);
        close_listener(&listener); aa_wpp_fifo_close(&fifo);
        (void)fprintf(stderr, "aa_wpp_tls_probe: no TLS application payload\n");
        return 1;
    }
    (void)printf("tls_payload_bytes=%zu\n", payload_len);
    aa_wpp_tls_socket_destroy(&tls_socket);
    (void)close(peer_fd);
    close_listener(&listener);
    aa_wpp_fifo_close(&fifo);
    return 0;
}

int main(int argc, char **argv)
{
    probe_args args;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) { usage(stdout, argv[0]); return 0; }
    }
    if (!parse_args(argc, argv, &args)) { usage(stderr, argv[0]); return 2; }
    (void)signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal); signal(SIGTERM, on_signal);
    (void)setvbuf(stdout, NULL, _IONBF, 0);
    return run_probe(&args);
}
