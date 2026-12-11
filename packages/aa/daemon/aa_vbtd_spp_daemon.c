/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Dormant AA-only runtime adapter for the VBTD SPP FIFO contract. It owns no
 * radio or D-Bus service; a separate VBTD ListenSPP patch must create the FIFOs.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "aa_event_log.h"
#include "../src/aa_ap.h"
#include "../transport/aa_vbtd_spp_bootstrap.h"

#define DEFAULT_ENDPOINT "/rw_data/wifi/aa_endpoint.conf"
#define DEFAULT_RX_FIFO "/run/iap2bt/rx"
#define DEFAULT_TX_FIFO "/run/iap2bt/tx"
#define NATIVE_RELAY_PORT 5277u
#define ENDPOINT_MAX 1024u
#define RX_CHUNK 4096u
#define FIFO_RETRY_COUNT 100u
#define FIFO_RETRY_MS 10
#define WPP_STATUS_PATH "/tmp/scourge-aa-wpp-status"
#define WPP_STATUS_TMP_PATH "/tmp/scourge-aa-wpp-status.tmp"

typedef struct {
    char endpoint_path[256];
    char rx_path[256];
    char tx_path[256];
    aa_ap_endpoint endpoint;
    uint32_t channel_mhz;
} daemon_config;

typedef struct {
    const char *path;
} tx_context;

static volatile sig_atomic_t g_stop;

static void on_signal(int signum)
{
    (void)signum;
    g_stop = 1;
}

static bool copy_path(char out[256], const char *value)
{
    const size_t len = value == NULL ? 0u : strlen(value);
    if (len == 0u || len >= 256u)
        return false;
    memcpy(out, value, len + 1u);
    return true;
}

static bool parse_uint(const char *text, uint32_t max_value, uint32_t *value)
{
    if (text == NULL || text[0] == '\0' || value == NULL)
        return false;
    char *end = NULL;
    errno = 0;
    const unsigned long parsed = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || parsed > max_value)
        return false;
    *value = (uint32_t)parsed;
    return true;
}

static bool parse_endpoint_text(char *text, aa_ap_endpoint *endpoint,
                                uint32_t *channel_mhz)
{
    char ssid[AA_BTBOOT_MAX_SSID + 1u] = "";
    char key[AA_BTBOOT_MAX_KEY + 1u] = "";
    char bssid[AA_BTBOOT_BSSID_LEN + 1u] = "";
    char address[AA_AP_MAX_ADDRESS + 1u] = "";
    uint32_t port = 0u, channel = 0u;
    unsigned seen = 0u;
    char *line = text;
    while (*line != '\0') {
        char *end = strchr(line, '\n');
        if (end != NULL)
            *end = '\0';
        size_t len = strlen(line);
        if (len != 0u && line[len - 1u] == '\r')
            return false;
        if (len != 0u) {
            char *eq = strchr(line, '=');
            if (eq == NULL || eq == line)
                return false;
            *eq++ = '\0';
            unsigned bit = 0u;
            if (strcmp(line, "ssid") == 0) {
                bit = 1u << 0;
                if (strlen(eq) > AA_BTBOOT_MAX_SSID) return false;
                strcpy(ssid, eq);
            } else if (strcmp(line, "key") == 0) {
                bit = 1u << 1;
                if (strlen(eq) > AA_BTBOOT_MAX_KEY) return false;
                strcpy(key, eq);
            } else if (strcmp(line, "bssid") == 0) {
                bit = 1u << 2;
                if (strlen(eq) > AA_BTBOOT_BSSID_LEN) return false;
                strcpy(bssid, eq);
            } else if (strcmp(line, "address") == 0) {
                bit = 1u << 3;
                if (strlen(eq) > AA_AP_MAX_ADDRESS) return false;
                strcpy(address, eq);
            } else if (strcmp(line, "port") == 0) {
                bit = 1u << 4;
                if (!parse_uint(eq, 65535u, &port) || port == 0u) return false;
            } else if (strcmp(line, "channel_mhz") == 0) {
                bit = 1u << 5;
                if (!parse_uint(eq, 7125u, &channel) || channel < 2412u) return false;
            } else {
                return false;
            }
            if ((seen & bit) != 0u)
                return false;
            seen |= bit;
        }
        if (end == NULL)
            break;
        line = end + 1;
    }
    if (seen != 0x3fu)
        return false;
    const aa_ap_readback readback = {
        .on_air = true,
        .ssid = ssid,
        .key = key,
        .bssid = bssid,
        .address = address,
        .port = (uint16_t)port
    };
    if (aa_ap_from_readback(&readback, endpoint) != AA_AP_OK)
        return false;
    endpoint->port = NATIVE_RELAY_PORT;
    *channel_mhz = channel;
    memset(ssid, 0, sizeof ssid);
    memset(key, 0, sizeof key);
    memset(text, 0, ENDPOINT_MAX + 1u);
    return true;
}

static bool read_endpoint_file(const char *path, aa_ap_endpoint *endpoint,
                               uint32_t *channel_mhz)
{
    const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        (st.st_mode & 077u) != 0 || st.st_size <= 0 ||
        st.st_size > (off_t)ENDPOINT_MAX) {
        (void)close(fd);
        return false;
    }
    char text[ENDPOINT_MAX + 1u];
    size_t used = 0u;
    while (used < (size_t)st.st_size) {
        ssize_t got = read(fd, text + used, (size_t)st.st_size - used);
        if (got < 0 && errno == EINTR)
            continue;
        if (got <= 0) {
            (void)close(fd);
            memset(text, 0, sizeof text);
            return false;
        }
        used += (size_t)got;
    }
    (void)close(fd);
    text[used] = '\0';
    const bool ok = parse_endpoint_text(text, endpoint, channel_mhz);
    memset(text, 0, sizeof text);
    return ok;
}

static int write_tx_frame(void *context,
                          const uint8_t frame[AA_VBTD_SPP_BOOTSTRAP_TX_CAP])
{
    const tx_context *tx = context;
    if (tx == NULL || tx->path == NULL || frame == NULL)
        return -1;
    struct stat st;
    if (lstat(tx->path, &st) != 0 || !S_ISFIFO(st.st_mode))
        return -1;
    int fd = -1;
    for (unsigned attempt = 0u; attempt < FIFO_RETRY_COUNT; attempt++) {
        fd = open(tx->path, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
        if (fd >= 0)
            break;
        if (errno != ENXIO && errno != EAGAIN && errno != EINTR)
            return -1;
        const struct timespec delay = { .tv_sec = 0, .tv_nsec = FIFO_RETRY_MS * 1000000L };
        (void)nanosleep(&delay, NULL);
    }
    if (fd < 0)
        return -1;
    ssize_t written = -1;
    for (unsigned attempt = 0u; attempt < FIFO_RETRY_COUNT; attempt++) {
        written = write(fd, frame, AA_VBTD_SPP_TX_FRAME_SIZE);
        if (written == (ssize_t)AA_VBTD_SPP_TX_FRAME_SIZE)
            break;
        if (written < 0 && errno == EINTR)
            continue;
        if (written < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd = { .fd = fd, .events = POLLOUT, .revents = 0 };
            (void)poll(&pfd, 1u, FIFO_RETRY_MS);
            continue;
        }
        break;
    }
    (void)close(fd);
    return written == (ssize_t)AA_VBTD_SPP_TX_FRAME_SIZE ? 0 : -1;
}

static int open_rx_fifo(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISFIFO(st.st_mode))
        return -1;
    /* Linux FIFO: keep a writer reference so VBTD closing its per-record
     * writer does not signal HUP or terminate the Bluetooth session. */
    const int fd = open(path, O_RDWR | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd >= 0 && (fstat(fd, &st) != 0 || !S_ISFIFO(st.st_mode))) {
        (void)close(fd);
        return -1;
    }
    return fd;
}

static const char *wpp_state_name(aa_btboot_state state)
{
    switch (state) {
    case AA_BTBOOT_IDLE: return "idle";
    case AA_BTBOOT_START_SENT: return "start_sent";
    case AA_BTBOOT_AWAIT_INFO: return "await_info";
    case AA_BTBOOT_INFO_SENT: return "info_sent";
    case AA_BTBOOT_CONNECTED: return "connected";
    case AA_BTBOOT_FAILED: return "failed";
    case AA_BTBOOT_VERSION_SENT: return "version_sent";
    }
    return "unknown";
}

static int log_wpp_record(void *context, uint16_t event, uint16_t arg,
                          uint16_t channel, const uint8_t *payload, size_t len)
{
    aa_vbtd_spp_bootstrap *bootstrap = context;
    const aa_btboot_state previous = bootstrap->boot.state;
    const unsigned previous_rx = bootstrap->wpp_packets_received;
    const bool version_known = bootstrap->boot.version_status_known;
    const unsigned previous_tx = bootstrap->tx_frames_sent;
    const int result = aa_vbtd_spp_bootstrap_on_record(
        context, event, arg, channel, payload, len);
    if (!version_known && bootstrap->boot.version_status_known)
        aa_event_log("event=wpp_version_response version_status=%d\n",
                     (int)bootstrap->boot.version_status);
    if (previous != bootstrap->boot.state || event == AA_VBTD_SPP_EVENT_OPEN ||
        result != AA_VBTD_SPP_BOOTSTRAP_OK) {
        aa_event_log("event=wpp_record record=%u spp_event=%u channel=%u"
                " previous_state=%s state=%s result=%s rx_id=%u tx_id=%u\n",
                bootstrap->records_received, (unsigned)event, (unsigned)channel,
                wpp_state_name(previous), wpp_state_name(bootstrap->boot.state),
                aa_vbtd_spp_bootstrap_status_name((aa_vbtd_spp_bootstrap_status)result),
                bootstrap->wpp_packets_received != previous_rx ? bootstrap->last_rx_message_id : 0u,
                bootstrap->tx_frames_sent != previous_tx ? bootstrap->last_tx_message_id : 0u);
    }
    return result;
}

static void write_wpp_status(const aa_vbtd_spp_bootstrap *bootstrap,
                             uint64_t fifo_rx_bytes, uint32_t fifo_errors,
                             size_t last_records_read)
{
    if (bootstrap == NULL)
        return;
    char data[768];
    const int length = snprintf(
        data, sizeof data,
        "version=1\n"
        "fifo_rx_bytes=%llu\n"
        "fifo_errors=%u\n"
        "last_records_read=%zu\n"
        "records_received=%u\n"
        "last_event=%u\n"
        "last_arg=%u\n"
        "last_channel=%u\n"
        "last_payload_len=%zu\n"
        "last_result=%d\n"
        "last_result_name=%s\n"
        "wpp_packets_received=%u\n"
        "last_wpp_rx_id=%u\n"
        "tx_frames_sent=%u\n"
        "last_wpp_tx_id=%u\n"
        "session_open=%d\n"
        "rfcomm_channel=%u\n"
        "wpp_v41=%d\n"
        "wpp_state=%s\n",
        (unsigned long long)fifo_rx_bytes, fifo_errors, last_records_read,
        bootstrap->records_received, bootstrap->last_event,
        bootstrap->last_arg, bootstrap->last_channel,
        bootstrap->last_payload_len, bootstrap->last_result,
        aa_vbtd_spp_bootstrap_status_name(
            (aa_vbtd_spp_bootstrap_status)bootstrap->last_result),
        bootstrap->wpp_packets_received, bootstrap->last_rx_message_id,
        bootstrap->tx_frames_sent, bootstrap->last_tx_message_id,
        bootstrap->opened, bootstrap->rfcomm_channel,
        bootstrap->boot.wpp_v41 ? 1 : 0,
        wpp_state_name(bootstrap->boot.state));
    if (length <= 0 || (size_t)length >= sizeof data)
        return;

    const int fd = open(WPP_STATUS_TMP_PATH,
                        O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW,
                        0600);
    if (fd < 0)
        return;
    (void)fchmod(fd, 0600);
    size_t written = 0u;
    while (written < (size_t)length) {
        const ssize_t count = write(fd, data + written, (size_t)length - written);
        if (count < 0 && errno == EINTR)
            continue;
        if (count <= 0)
            break;
        written += (size_t)count;
    }
    const int close_result = close(fd);
    if (written != (size_t)length || close_result != 0 ||
        rename(WPP_STATUS_TMP_PATH, WPP_STATUS_PATH) != 0)
        (void)unlink(WPP_STATUS_TMP_PATH);
}

#ifndef AA_VBTD_SPP_DAEMON_NO_MAIN
int main(int argc, char **argv)
{
    daemon_config config;
    memset(&config, 0, sizeof config);
    if (!copy_path(config.endpoint_path, DEFAULT_ENDPOINT) ||
        !copy_path(config.rx_path, DEFAULT_RX_FIFO) ||
        !copy_path(config.tx_path, DEFAULT_TX_FIFO))
        return 2;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--endpoint") == 0 && i + 1 < argc) {
            if (!copy_path(config.endpoint_path, argv[++i])) return 2;
        } else if (strcmp(argv[i], "--rx") == 0 && i + 1 < argc) {
            if (!copy_path(config.rx_path, argv[++i])) return 2;
        } else if (strcmp(argv[i], "--tx") == 0 && i + 1 < argc) {
            if (!copy_path(config.tx_path, argv[++i])) return 2;
        } else if (strcmp(argv[i], "--event-log") == 0 && i + 1 < argc) {
            aa_event_log_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0) {
            puts("usage: aa_vbtd_spp_daemon [--endpoint FILE] [--rx FIFO] [--tx FIFO] [--event-log FILE]");
            return 0;
        } else {
            return 2;
        }
    }
    if (!read_endpoint_file(config.endpoint_path, &config.endpoint,
                            &config.channel_mhz)) {
        aa_event_log("event=spp_error detail=invalid_or_unavailable_AA_endpoint\n");
        return 1;
    }
    aa_btboot_info info;
    aa_btboot_start start;
    if (aa_ap_btboot_info(&config.endpoint, &info) != AA_AP_OK ||
        aa_ap_btboot_start(&config.endpoint, &start) != AA_AP_OK) {
        aa_event_log("event=spp_error detail=endpoint_validation_failed\n");
        return 1;
    }
    start.port = NATIVE_RELAY_PORT;
    info.ap_type = AA_BTBOOT_AP_STATIC;
    aa_vbtd_spp_bootstrap bootstrap;
    tx_context tx = { .path = config.tx_path };
    if (aa_vbtd_spp_bootstrap_init(&bootstrap, &start, &info,
                                   config.channel_mhz, 0, write_tx_frame,
                                   &tx) != AA_VBTD_SPP_BOOTSTRAP_OK) {
        aa_event_log("event=spp_error detail=bootstrap_init_failed\n");
        return 1;
    }
    const int rx = open_rx_fifo(config.rx_path);
    if (rx < 0) {
        aa_event_log("event=spp_error detail=cannot_open_SPP_RX_FIFO\n");
        return 1;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    (void)signal(SIGTERM, on_signal);
    (void)signal(SIGINT, on_signal);
    aa_vbtd_spp_fifo records;
    aa_vbtd_spp_fifo_reset(&records);
    uint64_t fifo_rx_bytes = 0u;
    uint32_t fifo_errors = 0u;
    size_t last_records_read = 0u;
    write_wpp_status(&bootstrap, fifo_rx_bytes, fifo_errors, last_records_read);
    aa_event_log("event=spp_ready state=idle\n");
    uint8_t chunk[RX_CHUNK];
    int exit_status = 0;
    while (!g_stop) {
        struct pollfd pfd = { .fd = rx, .events = POLLIN, .revents = 0 };
        const int ready = poll(&pfd, 1u, 500);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
            aa_event_log("event=spp_error detail=SPP_RX_poll_failed\n");
            exit_status = 1;
            break;
        }
        if ((pfd.revents & POLLIN) == 0) continue;
        const ssize_t got = read(rx, chunk, sizeof chunk);
        if (got < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (got <= 0) {
            aa_event_log("event=spp_error detail=SPP_RX_read_failed\n");
            exit_status = 1;
            break;
        }
        fifo_rx_bytes += (uint64_t)got;
        last_records_read = 0u;
        const aa_vbtd_spp_status fifo_status = aa_vbtd_spp_fifo_feed(
            &records, chunk, (size_t)got, log_wpp_record,
            &bootstrap, &last_records_read);
        if (fifo_status != AA_VBTD_SPP_OK) {
            fifo_errors++;
            if (fifo_status != AA_VBTD_SPP_ERR_CALLBACK) {
                aa_event_log("event=spp_fifo_error status=%d\n", (int)fifo_status);
                aa_vbtd_spp_fifo_reset(&records);
            }
        }
        write_wpp_status(&bootstrap, fifo_rx_bytes, fifo_errors,
                         last_records_read);
    }
    write_wpp_status(&bootstrap, fifo_rx_bytes, fifo_errors,
                     last_records_read);
    aa_event_log("event=spp_stopped exit_status=%d state=%s\n",
            exit_status, wpp_state_name(bootstrap.boot.state));
    (void)close(rx);
    memset(&info, 0, sizeof info);
    memset(&config.endpoint, 0, sizeof config.endpoint);
    return exit_status;
}
#endif
