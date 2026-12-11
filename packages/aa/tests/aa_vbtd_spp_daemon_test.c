/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#define main aa_vbtd_spp_daemon_main
#include "../daemon/aa_vbtd_spp_daemon.c"
#undef main

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static unsigned failures;

static void check(const char *name, bool condition)
{
    if (!condition) {
        failures++;
        fprintf(stderr, "FAIL %s\n", name);
    }
}

static void test_endpoint_file(void)
{
    char path[] = "/tmp/aa-vbtd-endpoint.XXXXXX";
    int fd = mkstemp(path);
    check("create endpoint temp", fd >= 0);
    if (fd < 0) return;
    static const char content[] =
        "ssid=SCOURGE-AA\nkey=testpass123\nbssid=DC:A6:32:E7:5A:FE\n"
        "address=10.42.0.1\nport=5288\nchannel_mhz=5745\n";
    check("secure endpoint mode", fchmod(fd, 0600) == 0);
    check("write endpoint", write(fd, content, sizeof content - 1u) ==
                              (ssize_t)(sizeof content - 1u));
    close(fd);

    aa_ap_endpoint endpoint;
    uint32_t channel = 0u;
    check("parse endpoint", read_endpoint_file(path, &endpoint, &channel) &&
                             strcmp(endpoint.ssid, "SCOURGE-AA") == 0 &&
                             strcmp(endpoint.address, "10.42.0.1") == 0 &&
                             endpoint.port == NATIVE_RELAY_PORT && channel == 5745u);
    check("endpoint preserves secret in memory only", strlen(endpoint.key) == 11u);
    check("reject permissive endpoint", chmod(path, 0644) == 0 &&
                                        !read_endpoint_file(path, &endpoint, &channel));
    unlink(path);
}

static void test_tx_fifo_write(void)
{
    char dir[] = "/tmp/aa-vbtd-tx.XXXXXX";
    if (mkdtemp(dir) == NULL) { check("mkdtemp", false); return; }
    char path[256];
    (void)snprintf(path, sizeof path, "%s/tx", dir);
    check("mkfifo tx", mkfifo(path, 0600) == 0);
    const int reader = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    check("open tx reader", reader >= 0);
    const uint8_t payload[] = {0x00u, 0x04u, 0x00u, 0x04u, 0x08u, 0x04u};
    uint8_t frame[AA_VBTD_SPP_TX_FRAME_SIZE];
    check("build tx frame", aa_vbtd_spp_fifo_encode_tx(3u, payload,
              sizeof payload, frame) == AA_VBTD_SPP_OK);
    tx_context tx = { .path = path };
    check("write fixed TX record", write_tx_frame(&tx, frame) == 0);
    uint8_t received[AA_VBTD_SPP_TX_FRAME_SIZE];
    check("read exact TX record", read(reader, received, sizeof received) ==
              (ssize_t)sizeof received && memcmp(received, frame, sizeof frame) == 0);
    close(reader);
    unlink(path);
    rmdir(dir);
}

static void test_rx_fifo_writer_reconnect(void)
{
    char dir[] = "/tmp/aa-vbtd-rx.XXXXXX";
    if (mkdtemp(dir) == NULL) { check("mkdtemp", false); return; }
    char path[256];
    (void)snprintf(path, sizeof path, "%s/rx", dir);
    check("mkfifo rx", mkfifo(path, 0600) == 0);
    const int reader = open_rx_fifo(path);
    check("open rx FIFO", reader >= 0);
    if (reader >= 0) {
        struct pollfd pfd = { .fd = reader, .events = POLLIN };
        for (char sent = 'A'; sent <= 'B'; sent++) {
            const int writer = open(path, O_WRONLY | O_NONBLOCK | O_CLOEXEC);
            check("external writer connects", writer >= 0);
            if (writer < 0) break;
            check("external writer sends", write(writer, &sent, 1u) == 1);
            close(writer);
            char received = 0;
            check("read after external writer closes", read(reader, &received, 1u) == 1 &&
                  received == sent);
            check("no busy HUP between writes", poll(&pfd, 1u, 0) == 0);
        }
        close(reader);
    }
    unlink(path);
    rmdir(dir);
}

static int accept_tx(void *context, const uint8_t frame[AA_VBTD_SPP_TX_FRAME_SIZE])
{
    (void)context;
    (void)frame;
    return 0;
}

static void test_wpp_record_log(void)
{
    const aa_btboot_start start = { .ip = "10.42.0.1", .port = 5277u };
    const aa_btboot_info info = {
        .ssid = "test-ssid", .key = "testpass123", .bssid = "DC:A6:32:E7:5A:FE",
        .security_mode = AA_BTBOOT_SECURITY_WPA2_PERSONAL, .ap_type = AA_BTBOOT_AP_STATIC,
    };
    aa_vbtd_spp_bootstrap bootstrap;
    if (aa_vbtd_spp_bootstrap_init(&bootstrap, &start, &info, 5180u, 0,
                                  accept_tx, NULL) != AA_VBTD_SPP_BOOTSTRAP_OK) {
        check("init bootstrap", false);
        return;
    }
    FILE *log = tmpfile();
    const int saved = dup(STDERR_FILENO);
    if (log == NULL || saved < 0 || dup2(fileno(log), STDERR_FILENO) < 0) {
        check("capture stderr", false);
        if (saved >= 0) close(saved);
        if (log != NULL) fclose(log);
        return;
    }
    char event_path[] = "/tmp/aa-wpp-events.XXXXXX";
    const int events = mkstemp(event_path);
    if (events >= 0) aa_event_log_path = event_path;
    const int opened = log_wpp_record(&bootstrap, AA_VBTD_SPP_EVENT_OPEN, 0u, 3u, NULL, 0u);
    const uint8_t payload[] = "private-payload";
    const int rejected = log_wpp_record(&bootstrap, AA_VBTD_SPP_EVENT_DATA, 0u, 4u,
                                       payload, sizeof payload);
    fflush(stderr);
    const int restored = dup2(saved, STDERR_FILENO);
    close(saved);
    rewind(log);
    char text[1024] = {0};
    (void)fread(text, 1u, sizeof text - 1u, log);
    fclose(log);
    aa_event_log_path = NULL;
    check("create event file", events >= 0);
    if (events >= 0) {
        char copy[1024] = {0};
        check("read timestamped WPP events", read(events, copy, sizeof copy - 1u) > 0);
        check("persist state and error", strstr(copy, "Z event=wpp_record") &&
              strstr(copy, "state=version_sent result=ok") && strstr(copy, "result=channel"));
        check("no private data in WPP events", !strstr(copy, "private-payload") &&
              !strstr(copy, info.key) && !strstr(copy, info.ssid));
        close(events);
        unlink(event_path);
    }
    check("restore stderr", restored >= 0);
    check("log state transition", opened == 0 &&
          strstr(text, "previous_state=idle state=version_sent result=ok") != NULL);
    check("log channel error", rejected == AA_VBTD_SPP_BOOTSTRAP_ERR_CHANNEL &&
          strstr(text, "channel=4 previous_state=version_sent state=version_sent result=channel") != NULL);
    check("no secrets in log", strstr(text, "private-payload") == NULL &&
          strstr(text, info.key) == NULL && strstr(text, info.ssid) == NULL);
}

int main(void)
{
    test_endpoint_file();
    test_tx_fifo_write();
    test_rx_fifo_writer_reconnect();
    test_wpp_record_log();
    if (failures != 0u) {
        fprintf(stderr, "%u failure(s)\n", failures);
        return 1;
    }
    puts("aa_vbtd_spp_daemon: all checks passed");
    return 0;
}
