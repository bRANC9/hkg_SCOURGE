/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * aa_bootstrap — wireless Android Auto's Bluetooth bootstrap, inside vbtd.
 *
 * WHY THIS EXISTS
 * ---------------
 * Wireless AA starts on Bluetooth: the phone asks SDP for the record carrying
 * 4DE17A00-52CB-11E6-BDF4-0800200C9A66, reads the RFCOMM channel out of its
 * protocol descriptor list, dials that channel and then exchanges three tiny
 * WPP messages with us (start request / info response / connect status).  Only
 * after that does it join the 5 GHz AP and open TLS.
 *
 * This unit has no kernel Bluetooth stack: vbtd IS the stack, running in
 * userspace on /dev/ttyS0 (docs/22 section 5b).  So the record has to be
 * published inside the vendor stack's own SDP database and the RFCOMM server
 * has to live inside the vendor's own RFCOMM multiplexer, reachable through the
 * symbols vbtd exports.  That is what this file does, and it is the only reason
 * it is an LD_PRELOAD shim rather than a daemon of its own.
 *
 * SAFETY MODEL
 * ------------
 *   - Dormant unless AA_BOOTSTRAP_RUN=1 in the environment.  No marker, no
 *     constructor work at all: the shim can be installed and left alone.
 *   - If any required symbol is missing, it logs and refuses.  It never guesses.
 *   - It never logs or writes the AP key.  The key goes only into the WPP reply
 *     that the phone asked for.
 *   - The vendor stack keeps ownership: we register a record and a server, we
 *     never replace vbtd's own profiles.
 *
 * The protocol work is not re-implemented here: RFCOMM framing and the WPP
 * state machine are packages/aa/src/aa_rfcomm.c and aa_btboot.c, host-tested.
 * This file is the seam between those and the vendor API.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "vbtd_abi.h"

#include "../../packages/aa/src/aa_ap.h"
#include "../../packages/aa/src/aa_sdp.h"
#include "../../packages/aa/src/aa_btboot.h"
#include "../../packages/aa/src/aa_hfp_ag.h"
#include "../../packages/aa/src/aa_rfcomm.h"

#define AA_BOOTSTRAP_MARKER "AA_BOOTSTRAP_RUN"
#define AA_HFP_AG_PROBE_ENV "AA_BOOTSTRAP_HFP_AG_PROBE"
#define AA_BOOTSTRAP_LOG_ENV "AA_BOOTSTRAP_LOG"
#define AA_BOOTSTRAP_ENDPOINT_ENV "AA_BOOTSTRAP_ENDPOINT"
#define AA_BOOTSTRAP_ENDPOINT_DEFAULT "/rw_data/wifi/aa_endpoint.conf"
#define AA_BOOTSTRAP_WIFI_HTTP_PORT 8090u
#define AA_BOOTSTRAP_WIFI_HTTP_PORT_ENV "AA_BOOTSTRAP_WIFI_HTTP_PORT"
#ifndef AA_SESSIOND_BIN_PATH
#define AA_SESSIOND_BIN_PATH "/rw_data/aa/bin/aa_sessiond"
#endif
#ifndef AA_SESSIOND_CERT_PATH
#define AA_SESSIOND_CERT_PATH "/rw_data/aa/tls/headunit.crt"
#endif
#ifndef AA_SESSIOND_KEY_PATH
#define AA_SESSIOND_KEY_PATH "/rw_data/aa/tls/headunit.key"
#endif
#ifndef AA_SESSIOND_COMPAT_MARKER
#define AA_SESSIOND_COMPAT_MARKER "/rw_data/aa/AASDK_COMPAT"
#endif
#ifndef AA_SESSIOND_PID_PATH
#define AA_SESSIOND_PID_PATH "/rw_data/aa/sessiond.pid"
#endif
#ifndef AA_SESSIOND_LOG_PATH
#define AA_SESSIOND_LOG_PATH "/rw_data/aa/sessiond.log"
#endif
#ifndef AA_STATS_PATH
#define AA_STATS_PATH "/rw_data/aa/aa_stats.txt"
#endif
#define AA_STATS_PATH_ENV "AA_STATS_FILE"
#define AA_BOOTSTRAP_CHANNEL 8u
#define AA_BOOTSTRAP_SERVICE_UUID 0x1101u
#define AA_BOOTSTRAP_MTU 0x280u
#ifndef AA_BOOTSTRAP_VBTD_DIR
#define AA_BOOTSTRAP_VBTD_DIR "/app/bin/"
#endif
#ifndef AA_BOOTSTRAP_READY_POLLS
#define AA_BOOTSTRAP_READY_POLLS 200u
#endif
#define AA_BOOTSTRAP_READY_POLL_US 100000u
#define AA_RFCOMM_READ_CHUNK 0x80u

/* vbtd callback context is vendor-owned, not an AA context. This opt-in shim
 * owns one listener per vbtd process, so callbacks use this process-local state. */
typedef struct {
    aa_vbtd_api api;
    aa_vbtd_bd_addr local_addr;
    uint16_t port_handle;
    bool have_port;
    uint8_t rx_pending[AA_BTBOOT_MAX_PACKET * 4u];
    size_t rx_pending_len;
    aa_btboot boot;
    aa_hfp_ag hfp_ag;
    bool hfp_ag_probe_mode;
    bool hfp_ag_slc_logged;
    bool hfp_ag_connected;
    char ap_address[AA_AP_MAX_ADDRESS + 1u];
    uint16_t ap_port;
    pid_t sessiond_pid;
    bool sessiond_spawned;
    bool ap_start_requested;
    bool started;
    uint32_t data_in;
    uint32_t data_out;
    uint32_t events;
    /* Evidence a phone even tried: the counters go to AA_STATS_PATH after every
     * management/connection event, not for each small data chunk, so a failed
     * pairing leaves one file to read instead of a 17 kB log. */
    uint32_t sdp_attributes;
    uint32_t rfcomm_opens;
    uint32_t rfcomm_data;
    uint32_t rfcomm_closes;
    uint32_t rfcomm_last_event;
} aa_bootstrap_ctx;

static aa_bootstrap_ctx g_ctx;
static int g_log_fd = -1;
static pid_t g_owner_pid;

#include <errno.h>

/* Local decimal parser: atoi() compiled against a newer host glibc redirects to
 * __isoc23_strtol, which the unit's glibc 2.25 does not export.  The shim is
 * built with host headers and linked against the target libc, so it must not
 * depend on that redirect. */
static unsigned parse_uint(const char *text)
{
    unsigned value = 0u;
    if (text == NULL)
        return 0u;
    while (*text >= '0' && *text <= '9') {
        if (value > (UINT_MAX - (unsigned)(*text - '0')) / 10u)
            return value;
        value = value * 10u + (unsigned)(*text - '0');
        text++;
    }
    return value;
}

static void bs_log(const char *fmt, ...)
{
    if (g_log_fd < 0) {
        const char *path = getenv(AA_BOOTSTRAP_LOG_ENV);
        g_log_fd = path && *path ? open(path, O_WRONLY | O_CREAT | O_APPEND, 0600) : -2;
        if (g_log_fd < 0) return;
    }
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n >= sizeof line) n = (int)sizeof line - 1;
    (void)!write(g_log_fd, line, (size_t)n);
    (void)!write(g_log_fd, "\n", 1);
}

/* The endpoint (SSID / key / BSSID / address / port) comes from the WiFi daemon:
 * it owns the AP, so it is the only correct source.  The file is written by
 * wifi_daemon as shell-style key=value, one per line, mode 0600. */
static bool load_endpoint(aa_ap_endpoint *endpoint)
{
    const char *path = getenv(AA_BOOTSTRAP_ENDPOINT_ENV);
    if (!path || !*path)
        path = AA_BOOTSTRAP_ENDPOINT_DEFAULT;
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char ssid[AA_BTBOOT_MAX_SSID + 1u] = "", key[AA_BTBOOT_MAX_KEY + 1u] = "";
    char bssid[AA_BTBOOT_BSSID_LEN + 1u] = "", addr[AA_AP_MAX_ADDRESS + 1u] = "";
    unsigned port = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq++ = 0;
        char *value = eq;
        char *nl = strpbrk(value, "\r\n");
        if (nl) *nl = 0;
        if (!strcmp(line, "ssid")) {
            snprintf(ssid, sizeof ssid, "%s", value);
        } else if (!strcmp(line, "key")) {
            snprintf(key, sizeof key, "%s", value);
        } else if (!strcmp(line, "bssid")) {
            snprintf(bssid, sizeof bssid, "%s", value);
        } else if (!strcmp(line, "address")) {
            snprintf(addr, sizeof addr, "%s", value);
        } else if (!strcmp(line, "port")) {
            port = parse_uint(value);
        }
    }
    fclose(f);
    /* The key is never echoed, not even its length in clear text beyond what the
     * WPP encoder itself needs. */
    bs_log("endpoint: loaded ssid=%s bssid=%s address=%s port=%u",
           ssid[0] ? ssid : "(empty)", bssid[0] ? bssid : "(empty)",
           addr[0] ? addr : "(empty)", port);
    if (!ssid[0] || !key[0] || !bssid[0] || !addr[0] || port == 0) {
        bs_log("endpoint: present but incomplete; waiting for WiFi AP readiness");
        return false;
    }
    snprintf(endpoint->ssid, sizeof endpoint->ssid, "%s", ssid);
    snprintf(endpoint->key, sizeof endpoint->key, "%s", key);
    snprintf(endpoint->bssid, sizeof endpoint->bssid, "%s", bssid);
    snprintf(endpoint->address, sizeof endpoint->address, "%s", addr);
    endpoint->port = (uint16_t)port;
    /* Do not keep a second copy of the key inside this process longer than the
     * handshake needs it - the stack copy above is the one the encoder reads. */
    memset(key, 0, sizeof key);
    return true;
}

static bool load_and_set_credentials(aa_bootstrap_ctx *ctx)
{
    aa_ap_endpoint endpoint;
    aa_btboot_info info;
    memset(&endpoint, 0, sizeof endpoint);
    memset(&info, 0, sizeof info);
    if (ctx == NULL || !load_endpoint(&endpoint))
        return false;
    const aa_ap_status ap_status = aa_ap_btboot_info(&endpoint, &info);
    if (ap_status != AA_AP_OK) {
        bs_log("wpp: endpoint is not a valid AA AP readback (%s)",
               aa_ap_status_name(ap_status));
        memset(endpoint.key, 0, sizeof endpoint.key);
        memset(&info, 0, sizeof info);
        return false;
    }
    const aa_btboot_status boot_status = aa_btboot_set_credentials(&ctx->boot, &info);
    memset(endpoint.key, 0, sizeof endpoint.key);
    memset(&info, 0, sizeof info);
    if (boot_status != AA_BTBOOT_OK) {
        bs_log("wpp: endpoint credentials rejected (%s)", aa_btboot_status_name(boot_status));
        return false;
    }
    snprintf(ctx->ap_address, sizeof ctx->ap_address, "%s", endpoint.address);
    ctx->ap_port = endpoint.port;
    bs_log("wpp: current AA AP credentials loaded");
    return true;
}

/* The phone opens RFCOMM first. Ask the existing WiFi daemon to bring up the
 * neutral AA AP; never restart vbtd or touch the phone. */
static uint16_t wifi_http_port(void)
{
    const char *text = getenv(AA_BOOTSTRAP_WIFI_HTTP_PORT_ENV);
    if (text == NULL || text[0] == '\0')
        return (uint16_t)AA_BOOTSTRAP_WIFI_HTTP_PORT;
    const unsigned port = parse_uint(text);
    return port > 0u && port <= 65535u ? (uint16_t)port
                                       : (uint16_t)AA_BOOTSTRAP_WIFI_HTTP_PORT;
}

static bool request_wifi_aa_ap(aa_bootstrap_ctx *ctx)
{
    static const char request[] =
        "POST /ap/start?method=static&purpose=aa HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
    if (ctx == NULL)
        return false;
    if (ctx->ap_start_requested)
        return true;
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        bs_log("ap: local WiFi API socket failed (%d)", errno);
        return false;
    }
    struct timeval timeout = {.tv_sec = 0, .tv_usec = 500000};
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    struct sockaddr_in address;
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(wifi_http_port());
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0) {
        bs_log("ap: WiFi API is not ready (%d)", errno);
        close(fd);
        return false;
    }
    size_t sent = 0u;
    const size_t request_len = sizeof request - 1u;
    while (sent < request_len) {
        const ssize_t count = send(fd, request + sent, request_len - sent, MSG_NOSIGNAL);
        if (count <= 0) {
            bs_log("ap: WiFi API request write failed (%d)", errno);
            close(fd);
            return false;
        }
        sent += (size_t)count;
    }
    ctx->ap_start_requested = true;
    bs_log("ap: requested AA AP through WiFi daemon");
    close(fd);
    return true;
}

static bool wait_for_aa_ap_credentials(aa_bootstrap_ctx *ctx)
{
    /* The WiFi daemon applies the AP asynchronously; WPP starts over Bluetooth
     * first, so wait boundedly until its atomic endpoint readback is current. */
    for (unsigned attempt = 0u; attempt < 40u; attempt++) {
        if (load_and_set_credentials(ctx))
            return true;
        if ((attempt % 4u) == 0u && !ctx->ap_start_requested)
            (void)request_wifi_aa_ap(ctx);
        if (attempt + 1u < 40u)
            usleep(250000u);
    }
    bs_log("ap: endpoint did not become ready before the WPP info request timed out");
    return false;
}

static bool sessiond_executable_matches(pid_t pid)
{
    if (pid <= 1)
        return false;
    char proc_path[64];
    char executable[512];
    (void)snprintf(proc_path, sizeof proc_path, "/proc/%ld/exe", (long)pid);
    const ssize_t len = readlink(proc_path, executable, sizeof executable - 1u);
    if (len <= 0 || (size_t)len >= sizeof executable)
        return false;
    executable[len] = '\0';
    return strcmp(executable, AA_SESSIOND_BIN_PATH) == 0;
}

static pid_t sessiond_pid_from_file(void)
{
    FILE *file = fopen(AA_SESSIOND_PID_PATH, "r");
    if (file == NULL)
        return 0;
    char line[32];
    const bool read_ok = fgets(line, sizeof line, file) != NULL;
    fclose(file);
    unsigned value = 0u;
    size_t at = 0u;
    bool parsed = read_ok;
    while (parsed && line[at] >= '0' && line[at] <= '9') {
        const unsigned digit = (unsigned)(line[at] - '0');
        if (value > (UINT_MAX - digit) / 10u) {
            parsed = false;
            break;
        }
        value = value * 10u + digit;
        at++;
    }
    if (!parsed || at == 0u ||
        (line[at] != '\0' && line[at] != '\n' && line[at] != '\r') ||
        value <= 1u || value > (unsigned)INT_MAX ||
        !sessiond_executable_matches((pid_t)value)) {
        (void)unlink(AA_SESSIOND_PID_PATH);
        return 0;
    }
    return (pid_t)value;
}

static bool sessiond_running(aa_bootstrap_ctx *ctx)
{
    if (ctx->sessiond_pid > 1) {
        int status = 0;
        const pid_t result = waitpid(ctx->sessiond_pid, &status, WNOHANG);
        if (result == 0 && ctx->sessiond_spawned)
            return true; /* Our child is alive, including the brief pre-exec window. */
        if (result < 0 && errno == ECHILD &&
            sessiond_executable_matches(ctx->sessiond_pid))
            return true;
        if (sessiond_executable_matches(ctx->sessiond_pid))
            return true;
        ctx->sessiond_pid = 0;
        ctx->sessiond_spawned = false;
    }
    const pid_t existing = sessiond_pid_from_file();
    if (existing > 1) {
        ctx->sessiond_pid = existing;
        ctx->sessiond_spawned = false;
        bs_log("sessiond: adopting existing listener pid=%ld", (long)existing);
        return true;
    }
    return false;
}

static bool write_sessiond_pid(pid_t pid)
{
    char temporary[320];
    (void)snprintf(temporary, sizeof temporary, "%s.tmp.%ld", AA_SESSIOND_PID_PATH,
                   (long)getpid());
    const int fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return false;
    char value[32];
    const int len = snprintf(value, sizeof value, "%ld\n", (long)pid);
    const bool written = len > 0 && (size_t)len < sizeof value &&
                         write(fd, value, (size_t)len) == len;
    close(fd);
    if (!written || rename(temporary, AA_SESSIOND_PID_PATH) != 0) {
        (void)unlink(temporary);
        return false;
    }
    return true;
}

static bool sessiond_files_available(void)
{
    if (access(AA_SESSIOND_COMPAT_MARKER, F_OK) != 0) {
        bs_log("sessiond: AASDK compatibility marker absent; strict TLS remains default");
        return false;
    }
    if (access(AA_SESSIOND_BIN_PATH, X_OK) != 0) {
        bs_log("sessiond: target binary is not installed");
        return false;
    }
    if (access(AA_SESSIOND_CERT_PATH, R_OK) != 0 ||
        access(AA_SESSIOND_KEY_PATH, R_OK) != 0) {
        bs_log("sessiond: external TLS identity is absent");
        return false;
    }
    return true;
}

static bool start_sessiond(aa_bootstrap_ctx *ctx)
{
    if (ctx == NULL || ctx->ap_address[0] == '\0' || ctx->ap_port == 0u)
        return false;
    if (!sessiond_files_available())
        return false;
    if (sessiond_running(ctx))
        return true;

    char port[16];
    (void)snprintf(port, sizeof port, "%u", (unsigned)ctx->ap_port);
    char *arguments[] = {
        (char *)AA_SESSIOND_BIN_PATH,
        "--aasdk-compat",
        "--cert", (char *)AA_SESSIOND_CERT_PATH,
        "--key", (char *)AA_SESSIOND_KEY_PATH,
        "--bind", ctx->ap_address,
        "--port", port,
        NULL
    };
    char *environment[] = {"PATH=/bin:/sbin:/usr/bin:/usr/sbin", "HOME=/", NULL};
    posix_spawn_file_actions_t actions;
    int result = posix_spawn_file_actions_init(&actions);
    if (result != 0) {
        bs_log("sessiond: cannot initialize process actions (%d)", result);
        return false;
    }
    result = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO,
                                              AA_SESSIOND_LOG_PATH,
                                              O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (result == 0)
        result = posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    if (result != 0) {
        (void)posix_spawn_file_actions_destroy(&actions);
        bs_log("sessiond: cannot prepare process actions (%d)", result);
        return false;
    }

    pid_t pid = 0;
    result = posix_spawn(&pid, AA_SESSIOND_BIN_PATH, &actions, NULL, arguments, environment);
    (void)posix_spawn_file_actions_destroy(&actions);
    if (result != 0 || pid <= 1) {
        bs_log("sessiond: posix_spawn failed (%d)", result);
        return false;
    }
    ctx->sessiond_pid = pid;
    ctx->sessiond_spawned = true;
    if (!write_sessiond_pid(pid)) {
        bs_log("sessiond: pidfile could not be written; refusing an unmanaged listener");
        (void)kill(pid, SIGKILL);
        (void)waitpid(pid, NULL, 0);
        ctx->sessiond_pid = 0;
        ctx->sessiond_spawned = false;
        return false;
    }
    bs_log("sessiond: started pid=%ld bind=%s port=%u AASDK-compat", (long)pid,
           ctx->ap_address, (unsigned)ctx->ap_port);
    return true;
}

static void stop_sessiond(aa_bootstrap_ctx *ctx)
{
    if (ctx == NULL || !ctx->sessiond_spawned || ctx->sessiond_pid <= 1)
        return;
    const pid_t pid = ctx->sessiond_pid;
    if (sessiond_executable_matches(pid))
        (void)kill(pid, SIGTERM);
    for (unsigned attempt = 0u; attempt < 30u; attempt++) {
        int status = 0;
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid || (result < 0 && errno == ECHILD))
            break;
        usleep(50000u);
    }
    if (sessiond_executable_matches(pid)) {
        (void)kill(pid, SIGKILL);
        (void)waitpid(pid, NULL, WNOHANG);
    }
    if (sessiond_pid_from_file() == pid)
        (void)unlink(AA_SESSIOND_PID_PATH);
    ctx->sessiond_pid = 0;
    ctx->sessiond_spawned = false;
}

/* One-file evidence trail (defined with the RFCOMM callback below). */
static void aa_stats_write(const aa_bootstrap_ctx *ctx);

/* Publish the AA record.  The phone finds us by the UUID alone, so that attribute
 * is the one that must be right; the protocol list is what tells it channel 8. */
static bool register_sdp(aa_bootstrap_ctx *ctx)
{
    static const uint8_t aa_uuid[16] = {
        0x4Du, 0xE1u, 0x7Au, 0x00u, 0x52u, 0xCBu, 0x11u, 0xE6u,
        0xBDu, 0xF4u, 0x08u, 0x00u, 0x20u, 0x0Cu, 0x9Au, 0x66u
    };
    bs_log("sdp: creating record");
    uint32_t handle = ctx->api.sdp_create_record ? ctx->api.sdp_create_record() : 0u;
    bs_log("sdp: record handle %u", handle);
    if (handle == 0u) {
        bs_log("sdp: CreateRecord returned 0; no record published");
        return false;
    }
    /* vbtd adds the outer SEQ header in sdpu_build_attrib_entry; the
     * AddAttribute value contains only its child data elements. The vendor
     * SDP_AddServiceClassIdList takes 16-bit UUIDs, so encode our UUID-128 here. */
    uint8_t class_list[17] = {0x1Cu}; /* UUID-128 data element header */
    memcpy(class_list + 1u, aa_uuid, sizeof aa_uuid);
    bs_log("sdp: adding service class list");
    if (!ctx->api.sdp_add_attribute ||
        !ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST,
                                     AA_VBTD_SDP_TYPE_SEQ,
                                     (uint16_t)sizeof class_list, class_list)) {
        bs_log("sdp: AddAttribute(service class list) failed for handle %u", handle);
        return false;
    }
    /* HSP2 registers BrowseGroupList (attribute 0x0005) through this exact
     * vendor helper. Without Public Browse Root, generic SDP browse clients do
     * not enumerate our otherwise-created AA record. */
    static const uint16_t browse_group[] = {AA_SDP_UUID_PUBLIC_BROWSE_ROOT};
    bool browse_ok = ctx->api.sdp_add_uuid_sequence &&
                     ctx->api.sdp_add_uuid_sequence(handle, AA_VBTD_ATTR_BROWSE_GROUP_LIST,
                                                   1u, browse_group);
    if (!browse_ok && ctx->api.sdp_add_attribute) {
        static const uint8_t browse_body[] = {0x19u, 0x10u, 0x02u};
        browse_ok = ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_BROWSE_GROUP_LIST,
                                               AA_VBTD_SDP_TYPE_SEQ,
                                               (uint16_t)sizeof browse_body, browse_body);
    }
    if (!browse_ok) {
        bs_log("sdp: BrowseGroupList (Public Browse Root) could not be published");
        return false;
    }
    ctx->sdp_attributes++;
    bs_log("sdp: BrowseGroupList published (Public Browse Root 0x1002)");

    /* ProtocolDescriptorList body: L2CAP UUID + uint16 PSM, then RFCOMM UUID
     * + uint8 channel. Match the body emitted by the vendor encoder. */
    static const uint8_t proto[] = {
        0x35u, 0x06u, 0x19u, 0x01u, 0x00u, 0x09u, 0x00u, (uint8_t)AA_SDP_L2CAP_PSM_RFCOMM,
        0x35u, 0x05u, 0x19u, 0x00u, 0x03u, 0x08u, (uint8_t)AA_BOOTSTRAP_CHANNEL,
    };
    bs_log("sdp: adding protocol list");
    if (!ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_PROTOCOL_DESCRIPTOR_LIST,
                                     AA_VBTD_SDP_TYPE_SEQ, (uint16_t)sizeof proto, proto)) {
        bs_log("sdp: protocol list could not be published");
        return false;
    }
    bs_log("sdp: protocol list published (L2CAP psm 3, RFCOMM %u)", AA_BOOTSTRAP_CHANNEL);
    /* The record is usable with the UUID and the protocol list, but phone stacks
     * that decide "is this car wireless-capable" from a complete SPP service want
     * two more attributes: the Bluetooth profile descriptor list (Serial Port
     * 0x1101, version 1.2) and a human readable service name.  The 2026-12-02 live
     * trace showed the phone asking for A2DP/AVRCP/HFP/MAP and never for the AA
     * UUID, so the record has to look like a normal SPP service as well.
     *
     * Both are optional: a vendor stack that refuses an attribute must not cost us
     * the service, so a failure is logged and the record stays published. */
    bool profile_ok = false;
    if (ctx->api.sdp_add_profile_descriptor_list) {
        /* The vendor's own encoder: prefer it whenever it is exported. */
        profile_ok = ctx->api.sdp_add_profile_descriptor_list(handle, AA_BOOTSTRAP_SERVICE_UUID,
                                                              0x0102u);
    }
    static const uint8_t spp_profile[] = {
        0x35u, 0x06u,           /* SEQ, 6 bytes: the one profile entry */
        0x19u, 0x11u, 0x01u,    /* UUID-16 Serial Port */
        0x09u, 0x01u, 0x02u     /* uint16 version 1.2 */
    };
    if (!profile_ok && ctx->api.sdp_add_attribute) {
        profile_ok = ctx->api.sdp_add_attribute(handle,
                                                AA_VBTD_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST,
                                                AA_VBTD_SDP_TYPE_SEQ,
                                                (uint16_t)sizeof spp_profile, spp_profile);
    }
    if (profile_ok) {
        ctx->sdp_attributes++;
        bs_log("sdp: profile descriptor list published (Serial Port 0x1101 v1.2)");
    } else {
        bs_log("sdp: profile descriptor list not published (optional)");
    }
    static const char aa_service_name[] = "Android Auto";
    if (ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_SERVICE_NAME, AA_VBTD_SDP_TYPE_TEXT,
                                    (uint16_t)(sizeof aa_service_name - 1u),
                                    (const uint8_t *)aa_service_name)) {
        ctx->sdp_attributes++;
        bs_log("sdp: service name published (Android Auto)");
    } else {
        bs_log("sdp: service name not published (optional)");
    }
    ctx->sdp_attributes += 2u;   /* class list + protocol list already published */
    bs_log("sdp: record complete (attributes=%u, channel=%u)",
           (unsigned)ctx->sdp_attributes, AA_BOOTSTRAP_CHANNEL);
    aa_stats_write(ctx);
    return true;
}

/* Publish the HFP-AG record used only by the explicit SLC probe mode. The service
 * class is Audio Gateway 0x111F, while the HFP profile descriptor is Hands-Free
 * 0x111E/version 1.8 (the UUID assigned to the profile itself). */
static bool register_hfp_ag_sdp(aa_bootstrap_ctx *ctx)
{
    static const uint16_t class_uuid[] = {AA_VBTD_UUID_HFP_AG};
    static const uint16_t browse_group[] = {AA_SDP_UUID_PUBLIC_BROWSE_ROOT};
    static const uint8_t class_body[] = {0x19u, 0x11u, 0x1Fu};
    /* Attribute value body: L2CAP descriptor followed by RFCOMM + channel. */
    const uint8_t proto[] = {
        0x35u, 0x03u, 0x19u, 0x01u, 0x00u,
        0x35u, 0x05u, 0x19u, 0x00u, 0x03u, 0x08u,
        (uint8_t)AA_VBTD_HFP_AG_PROBE_CHANNEL,
    };
    static const uint8_t language[] = {
        0x09u, 0x65u, 0x6Eu, 0x09u, 0x00u, 0x6Au, 0x09u, 0x01u, 0x00u,
    };
    static const uint8_t profile[] = {
        0x35u, 0x06u, 0x19u, 0x11u, 0x1Eu, 0x09u, 0x01u, 0x08u,
    };
    static const char service_name[] = "Android Auto Hands-Free";
    uint32_t handle;

    if (ctx == NULL || ctx->api.sdp_create_record == NULL ||
        ctx->api.sdp_add_attribute == NULL)
        return false;
    handle = ctx->api.sdp_create_record();
    bs_log("hfp-ag sdp: record handle %u", handle);
    if (handle == 0u)
        return false;

    bool class_ok = ctx->api.sdp_add_uuid_sequence &&
                    ctx->api.sdp_add_uuid_sequence(handle, AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST,
                                                   1u, class_uuid);
    if (!class_ok)
        class_ok = ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_SERVICE_CLASS_ID_LIST,
                                              AA_VBTD_SDP_TYPE_SEQ,
                                              (uint16_t)sizeof class_body, class_body);
    if (!class_ok) {
        bs_log("hfp-ag sdp: service class 0x111F failed");
        return false;
    }

    if (!ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_PROTOCOL_DESCRIPTOR_LIST,
                                    AA_VBTD_SDP_TYPE_SEQ, (uint16_t)sizeof proto, proto)) {
        bs_log("hfp-ag sdp: protocol descriptor list failed");
        return false;
    }

    bool browse_ok = ctx->api.sdp_add_uuid_sequence &&
                     ctx->api.sdp_add_uuid_sequence(handle, AA_VBTD_ATTR_BROWSE_GROUP_LIST,
                                                    1u, browse_group);
    if (!browse_ok) {
        static const uint8_t browse_body[] = {0x19u, 0x10u, 0x02u};
        browse_ok = ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_BROWSE_GROUP_LIST,
                                               AA_VBTD_SDP_TYPE_SEQ,
                                               (uint16_t)sizeof browse_body, browse_body);
    }
    if (!browse_ok) {
        bs_log("hfp-ag sdp: BrowseGroupList failed");
        return false;
    }

    if (!ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_LANGUAGE_BASE,
                                    AA_VBTD_SDP_TYPE_SEQ, (uint16_t)sizeof language,
                                    language)) {
        bs_log("hfp-ag sdp: LanguageBase failed");
        return false;
    }

    bool profile_ok = ctx->api.sdp_add_profile_descriptor_list &&
                      ctx->api.sdp_add_profile_descriptor_list(
                          handle, AA_VBTD_UUID_HFP_PROFILE, AA_VBTD_HFP_VERSION_1_8);
    if (!profile_ok)
        profile_ok = ctx->api.sdp_add_attribute(
            handle, AA_VBTD_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST,
            AA_VBTD_SDP_TYPE_SEQ, (uint16_t)sizeof profile, profile);
    if (!profile_ok) {
        bs_log("hfp-ag sdp: profile descriptor 0x111E/v1.8 failed");
        return false;
    }

    if (!ctx->api.sdp_add_attribute(handle, AA_VBTD_ATTR_SERVICE_NAME,
                                    AA_VBTD_SDP_TYPE_TEXT,
                                    (uint16_t)(sizeof service_name - 1u),
                                    (const uint8_t *)service_name)) {
        bs_log("hfp-ag sdp: ServiceName failed");
        return false;
    }

    ctx->sdp_attributes = 6u;
    bs_log("hfp-ag sdp: record complete (class=0x111F profile=0x111E/v1.8 channel=%u)",
           AA_VBTD_HFP_AG_PROBE_CHANNEL);
    aa_stats_write(ctx);
    return true;
}

/* Send one WPP payload to the phone.
 *
 * The vendor stack owns RFCOMM: it runs the multiplexer, negotiates the DLCI and
 * reports management event 0 when a peer is connected.  What travels through
 * PORT_WriteData is the WPP payload itself, not a GSM 07.10 frame - aa_rfcomm
 * exists for the case where we have to be the multiplexer ourselves. */
static void send_to_phone(aa_bootstrap_ctx *ctx, const uint8_t *payload, size_t len)
{
    if (!ctx->have_port || !payload || len == 0u) return;
    if (!ctx->api.port_write_data || len > UINT16_MAX) {
        bs_log("wpp: no usable PORT_WriteData; cannot answer the phone");
        return;
    }
    uint16_t written = 0u;
    const uint16_t status = ctx->api.port_write_data(ctx->port_handle, payload,
                                                       (uint16_t)len, &written);
    if (status == 0u && written == len) {
        ctx->data_out++;
        bs_log("wpp: wrote %u bytes to the phone", (unsigned)written);
    } else {
        bs_log("wpp: PORT_WriteData status=%u wrote=%u/%zu", (unsigned)status,
               (unsigned)written, len);
    }
}

/* Reassemble the WPP byte stream from PORT_ReadData chunks, then pass complete
 * packets to the state machine. Replies go out through send_to_phone(). */
static void handle_phone_bytes(aa_bootstrap_ctx *ctx, const uint8_t *data, size_t len)
{
    if (!ctx || !data || len == 0u) return;
    ctx->data_in++;
    if (len > sizeof ctx->rx_pending - ctx->rx_pending_len) {
        bs_log("wpp: receive buffer overflow; dropping partial stream");
        ctx->rx_pending_len = 0u;
        return;
    }
    memcpy(ctx->rx_pending + ctx->rx_pending_len, data, len);
    ctx->rx_pending_len += len;

    size_t at = 0u;
    while (ctx->rx_pending_len - at >= AA_BTBOOT_HEADER_LEN) {
        const uint8_t *frame = ctx->rx_pending + at;
        const size_t remaining = ctx->rx_pending_len - at;
        const size_t declared = ((size_t)frame[0] << 8) | frame[1];
        const bool includes_id = ctx->boot.length_includes_message_id;
        if (includes_id && declared < 2u) {
            bs_log("wpp: invalid short frame length %zu", declared);
            ctx->rx_pending_len = 0u;
            return;
        }
        const size_t frame_len = includes_id ? declared + 2u : declared + AA_BTBOOT_HEADER_LEN;
        if (frame_len > AA_BTBOOT_MAX_PACKET) {
            bs_log("wpp: frame length %zu exceeds limit", frame_len);
            ctx->rx_pending_len = 0u;
            return;
        }
        if (remaining < frame_len) break;  /* RFCOMM may split a WPP frame. */

        uint16_t message_id = 0u;
        const uint8_t *body = NULL;
        size_t body_len = 0u;
        size_t consumed = 0u;
        const aa_btboot_status unpack_status =
            aa_btboot_unpack(frame, frame_len, includes_id, &message_id, &body, &body_len,
                             &consumed);
        if (unpack_status != AA_BTBOOT_OK || consumed != frame_len) {
            bs_log("wpp: unpack failed (%s)", aa_btboot_status_name(unpack_status));
            ctx->rx_pending_len = 0u;
            return;
        }
        if (message_id == AA_BTBOOT_MSG_INFO_REQUEST &&
            ctx->boot.state == AA_BTBOOT_AWAIT_INFO && !ctx->boot.credentials_set &&
            !wait_for_aa_ap_credentials(ctx)) {
            ctx->rx_pending_len = 0u;
            return;
        }
        if (message_id == AA_BTBOOT_MSG_INFO_REQUEST && ctx->boot.credentials_set &&
            !start_sessiond(ctx)) {
            bs_log("sessiond: unavailable; withholding WifiInfoResponse");
            ctx->rx_pending_len = 0u;
            return;
        }

        uint8_t out[AA_BTBOOT_MAX_PACKET];
        size_t out_len = 0u;
        const aa_btboot_status status =
            aa_btboot_on_packet(&ctx->boot, message_id, body, body_len, out, sizeof out,
                                &out_len);
        bs_log("wpp: message %u -> %s, state %s", (unsigned)message_id,
               aa_btboot_status_name(status), aa_btboot_state_name(ctx->boot.state));
        if (status != AA_BTBOOT_OK && status != AA_BTBOOT_ERR_STATE) {
            ctx->rx_pending_len = 0u;
            return;
        }
        if (out_len != 0u) send_to_phone(ctx, out, out_len);
        at += consumed;
    }
    if (at != 0u) {
        ctx->rx_pending_len -= at;
        memmove(ctx->rx_pending, ctx->rx_pending + at, ctx->rx_pending_len);
    }
}

/* Write the one-file evidence trail: what the record carries and whether a phone
 * ever reached us.  Called after the record is published and on every RFCOMM
 * open/close/error (not on data, which flows continuously).  AA_STATS_FILE
 * overrides the path for the host harness. */
static void aa_stats_write(const aa_bootstrap_ctx *ctx)
{
    const char *path = getenv(AA_STATS_PATH_ENV);
    if (path == NULL || *path == '\0') path = AA_STATS_PATH;
    char buf[512];
    const int len = snprintf(buf, sizeof buf,
                             "sdp_attributes=%u\n"
                             "rfcomm_opens=%u\n"
                             "rfcomm_data=%u\n"
                             "rfcomm_closes=%u\n"
                             "rfcomm_last_event=%u\n"
                             "port_handle=%u\n"
                             "ap_address=%s\n"
                             "ap_port=%u\n"
                             "ap_start_requested=%d\n"
                             "sessiond_pid=%ld\n"
                             "data_in=%u\n"
                             "data_out=%u\n"
                             "events=%u\n",
                             (unsigned)ctx->sdp_attributes, (unsigned)ctx->rfcomm_opens,
                             (unsigned)ctx->rfcomm_data, (unsigned)ctx->rfcomm_closes,
                             (unsigned)ctx->rfcomm_last_event, (unsigned)ctx->port_handle,
                             ctx->ap_address, (unsigned)ctx->ap_port,
                             ctx->ap_start_requested ? 1 : 0, (long)ctx->sessiond_pid,
                             (unsigned)ctx->data_in, (unsigned)ctx->data_out,
                             (unsigned)ctx->events);
    if (len <= 0) return;
    const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    ssize_t written = write(fd, buf, (size_t)len);
    (void)written;
    close(fd);
}

static void handle_hfp_ag_phone_bytes(aa_bootstrap_ctx *ctx, const uint8_t *data,
                                      size_t len)
{
    size_t offset = 0u;

    if (ctx == NULL || data == NULL || len == 0u || !ctx->have_port)
        return;
    ctx->data_in++;
    while (offset < len) {
        uint8_t response[AA_HFP_AG_RESPONSE_CAP];
        size_t consumed = 0u;
        size_t response_len = 0u;
        const aa_hfp_ag_status status = aa_hfp_ag_feed(
            &ctx->hfp_ag, data + offset, len - offset, &consumed, response,
            sizeof response, &response_len);
        offset += consumed;

        if (response_len != 0u) {
            size_t sent = 0u;
            while (sent < response_len) {
                uint16_t written = 0u;
                const size_t remaining = response_len - sent;
                const uint16_t request = remaining > UINT16_MAX ? UINT16_MAX :
                                                                      (uint16_t)remaining;
                const uint16_t write_status = ctx->api.port_write_data(
                    ctx->port_handle, response + sent, request, &written);
                if (write_status != 0u || written == 0u) {
                    bs_log("hfp-ag: PORT_WriteData status=%u wrote=%u/%zu",
                           (unsigned)write_status, (unsigned)written, remaining);
                    return;
                }
                sent += written;
            }
            ctx->data_out++;
            bs_log("hfp-ag: sent AT response (%zu bytes)", response_len);
        }

        if (status < AA_HFP_AG_OK) {
            bs_log("hfp-ag: AT parser status=%d", (int)status);
            return;
        }
        if (aa_hfp_ag_slc_ready(&ctx->hfp_ag) && !ctx->hfp_ag_slc_logged) {
            ctx->hfp_ag_slc_logged = true;
            bs_log("hfp-ag: SLC_READY (feature mask=%u)",
                   (unsigned)ctx->hfp_ag.hf_features);
            aa_stats_write(ctx);
        }
        if (status == AA_HFP_AG_NEED_MORE)
            return;
        if (status == AA_HFP_AG_OUTPUT_FULL) {
            if (consumed == 0u && response_len == 0u) {
                bs_log("hfp-ag: output buffer made no progress");
                return;
            }
            continue;
        }
        if (offset >= len)
            return;
        if (consumed == 0u && response_len == 0u) {
            bs_log("hfp-ag: AT parser made no progress");
            return;
        }
    }
}

/* HSP2 uses this PORT callback for readable data (event bit 0), then drains
 * the port with PORT_ReadData. The second/third callback arguments are vendor
 * state, not our aa_bootstrap_ctx. */
static void on_port_event(uint32_t events, void *port_state, void *context)
{
    (void)port_state;
    (void)context;
    aa_bootstrap_ctx *ctx = &g_ctx;
    ctx->events++;
    ctx->rfcomm_last_event = events;
    if (ctx->hfp_ag_probe_mode) {
        if ((events & AA_VBTD_PORT_EVENT_DATA) != 0u) {
            ctx->rfcomm_data++;
            for (unsigned attempt = 0u; attempt < 16u; attempt++) {
                uint8_t buf[AA_RFCOMM_READ_CHUNK];
                uint16_t got = 0u;
                const uint16_t status = ctx->api.port_read_data(
                    ctx->port_handle, buf, (uint16_t)sizeof buf, &got);
                if (status != 0u) {
                    bs_log("hfp-ag: PORT_ReadData status=%u", (unsigned)status);
                    break;
                }
                if (got == 0u) break;
                handle_hfp_ag_phone_bytes(ctx, buf, got);
            }
        } else {
            aa_stats_write(ctx);
        }
        return;
    }
    if ((events & AA_VBTD_PORT_EVENT_DATA) != 0u) {
        ctx->rfcomm_data++;
        for (unsigned attempt = 0u; attempt < 16u; attempt++) {
            uint8_t buf[AA_RFCOMM_READ_CHUNK];
            uint16_t got = 0u;
            if (!ctx->api.port_read_data) {
                bs_log("port: PORT_ReadData is unavailable");
                break;
            }
            const uint16_t status = ctx->api.port_read_data(
                ctx->port_handle, buf, (uint16_t)sizeof buf, &got);
            if (status != 0u) {
                bs_log("port: PORT_ReadData status=%u", (unsigned)status);
                break;
            }
            if (got == 0u) break;
            handle_phone_bytes(ctx, buf, got);
        }
    }
    if ((events & AA_VBTD_PORT_EVENT_DATA) == 0u) aa_stats_write(ctx);
}

/* RFCOMM_CreateConnection reports management events (not PORT data events). */
static void on_rfcomm_mgmt_event(uint32_t event, uint16_t port_handle, void *context)
{
    (void)context;
    aa_bootstrap_ctx *ctx = &g_ctx;
    ctx->events++;
    ctx->rfcomm_last_event = event;
    bs_log("rfcomm: management event %u (%s) port=%u", (unsigned)event,
           aa_vbtd_event_name(event), (unsigned)port_handle);
    if (event == AA_VBTD_RFCOMM_CONNECTED_EVT) {
        if (port_handle != 0u) ctx->port_handle = port_handle;
        ctx->have_port = true;
        ctx->rfcomm_opens++;
        if (ctx->hfp_ag_probe_mode) {
            aa_hfp_ag_reset(&ctx->hfp_ag);
            ctx->hfp_ag_slc_logged = false;
            ctx->hfp_ag_connected = true;
            bs_log("hfp-ag: RFCOMM connected; waiting for phone SLC");
            aa_stats_write(ctx);
            return;
        }
        if (!ctx->started) {
            if (!sessiond_files_available()) {
                bs_log("wpp: refusing to start without session daemon and TLS identity");
            } else {
                aa_btboot_reset(&ctx->boot);
                ctx->ap_start_requested = false;
                const bool endpoint_ready = load_and_set_credentials(ctx);
                aa_btboot_start start;
                memset(&start, 0, sizeof start);
                snprintf(start.ip, sizeof start.ip, "%s", AA_AP_DEFAULT_ADDRESS);
                start.port = (uint16_t)AA_AP_DEFAULT_PORT;
                uint8_t packet[AA_BTBOOT_MAX_PACKET];
                size_t packet_len = 0u;
                if (aa_btboot_begin(&ctx->boot, &start, packet, sizeof packet,
                                    &packet_len) == AA_BTBOOT_OK) {
                    uint16_t written = 0u;
                    const uint16_t status = ctx->api.port_write_data(
                        ctx->port_handle, packet, (uint16_t)packet_len, &written);
                    if (status == 0u && written == packet_len) {
                        ctx->started = true;
                        ctx->data_out++;
                        bs_log("wpp: sent start request (%zu bytes)", packet_len);
                        if (!endpoint_ready) (void)request_wifi_aa_ap(ctx);
                    } else {
                        bs_log("wpp: start write status=%u wrote=%u/%zu",
                               (unsigned)status, (unsigned)written, packet_len);
                    }
                } else {
                    bs_log("wpp: begin failed; endpoint/framing refused");
                }
            }
        }
    } else if (event == AA_VBTD_RFCOMM_DISCONNECTED_EVT ||
               event == AA_VBTD_RFCOMM_RETRY_EVT) {
        ctx->rfcomm_closes++;
        ctx->have_port = false;
        ctx->started = false;
        ctx->ap_start_requested = false;
        ctx->rx_pending_len = 0u;
        ctx->hfp_ag_connected = false;
        ctx->hfp_ag_slc_logged = false;
        aa_hfp_ag_reset(&ctx->hfp_ag);
      aa_btboot_reset(&ctx->boot);
    }
    aa_stats_write(ctx);
}

/* Resolve one symbol, logging its absence by name. */
static void *need(const char *name)
{
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p) bs_log("symbol missing: %s", name);
    return p;
}

bool aa_vbtd_resolve(aa_vbtd_api *api)
{
    if (!api) return false;
    memset(api, 0, sizeof *api);
    api->sdp_create_record = need("SDP_CreateRecord");
    api->sdp_add_service_class_id_list = need("SDP_AddServiceClassIdList");
    api->sdp_add_attribute = need("SDP_AddAttribute");
    api->sdp_add_protocol_list = need("SDP_AddProtocolList");
    api->sdp_add_uuid_sequence = need("SDP_AddUuidSequence");
    api->sdp_add_profile_descriptor_list = need("SDP_AddProfileDescriptorList");
    api->btm_get_local_device_addr = need("BTM_GetLocalDeviceAddr");
    api->rfcomm_create_connection = need("RFCOMM_CreateConnection");
    api->rfcomm_remove_connection = need("RFCOMM_RemoveConnection");
    api->rfcomm_remove_server = need("RFCOMM_RemoveServer");
    api->port_set_event_callback = need("PORT_SetEventCallback");
    api->port_set_event_mask = need("PORT_SetEventMask");
    api->port_read_data = need("PORT_ReadData");
    api->port_write_data = need("PORT_WriteData");
    /* Fail closed: without the local address and both port I/O directions,
     * advertising a record would leave an unusable RFCOMM server behind. */
    return api->sdp_create_record && api->rfcomm_create_connection &&
           api->btm_get_local_device_addr && api->port_set_event_callback &&
           api->port_set_event_mask && api->port_read_data && api->port_write_data;
}

const char *aa_vbtd_event_name(uint32_t event)
{
    switch (event) {
    case AA_VBTD_RFCOMM_CONNECTED_EVT: return "connected";
    case AA_VBTD_RFCOMM_DISCONNECTED_EVT: return "disconnected";
    case AA_VBTD_RFCOMM_RETRY_EVT: return "retry";
    default: return "unknown";
    }
}

/* Register only from the Bluetooth task when running under vbtd. */
bool aa_bootstrap_start(aa_vbtd_api *provided)
{
    aa_bootstrap_ctx *ctx = &g_ctx;
    uint16_t handle = 0u;
    uint16_t service_uuid;
    uint8_t channel;
    const char *hfp_probe = getenv(AA_HFP_AG_PROBE_ENV);

    memset(ctx, 0, sizeof *ctx);
    ctx->hfp_ag_probe_mode = hfp_probe != NULL && strcmp(hfp_probe, "1") == 0;
    aa_hfp_ag_reset(&ctx->hfp_ag);
    if (provided) {
        ctx->api = *provided;
    } else if (!aa_vbtd_resolve(&ctx->api)) {
        bs_log("refusing: required vendor SDP/RFCOMM/PORT APIs are missing");
        return false;
    }
    if (!ctx->api.btm_get_local_device_addr || !ctx->api.port_set_event_callback ||
        !ctx->api.port_set_event_mask || !ctx->api.port_read_data ||
        !ctx->api.port_write_data) {
        bs_log("refusing: required local-address or PORT APIs are missing");
        return false;
    }
    /* RFCOMM_CreateConnection dereferences/copies bd_addr even for a server. */
    ctx->api.btm_get_local_device_addr(&ctx->local_addr);
    bool have_local_addr = false;
    for (size_t i = 0u; i < sizeof ctx->local_addr.b; i++)
        have_local_addr = have_local_addr || ctx->local_addr.b[i] != 0u;
    if (!have_local_addr) {
        bs_log("refusing: BTM_GetLocalDeviceAddr returned an empty address");
        return false;
    }
    aa_btboot_reset(&ctx->boot);
    if (ctx->hfp_ag_probe_mode) {
        bs_log("hfp-ag probe: registering SLC-only profile; AA/WPP/AP remain disabled");
          if (!register_hfp_ag_sdp(ctx)) return false;
          service_uuid = AA_VBTD_UUID_HFP_AG;
          channel = AA_VBTD_HFP_AG_PROBE_CHANNEL;
      } else {
        if (!register_sdp(ctx)) return false;
          service_uuid = AA_BOOTSTRAP_SERVICE_UUID;
          channel = AA_BOOTSTRAP_CHANNEL;
      }

      bs_log("rfcomm: creating service uuid=0x%04x channel %u",
           (unsigned)service_uuid, (unsigned)channel);
      const uint16_t rc = ctx->api.rfcomm_create_connection(
          service_uuid, channel, 1u, (uint16_t)AA_BOOTSTRAP_MTU, &ctx->local_addr,
          &handle, on_rfcomm_mgmt_event);
      bs_log("rfcomm: create service uuid=0x%04x channel %u -> rc=%u handle=%u",
           (unsigned)service_uuid, (unsigned)channel, (unsigned)rc, (unsigned)handle);
    if (rc != 0u || handle == 0u) return false;

    ctx->port_handle = handle;
    uint16_t status = ctx->api.port_set_event_callback(handle, on_port_event);
    if (status != 0u) {
        bs_log("port: PORT_SetEventCallback failed status=%u", (unsigned)status);
        if (ctx->api.rfcomm_remove_server)
            (void)ctx->api.rfcomm_remove_server(handle);
        ctx->port_handle = 0u;
        return false;
    }
    status = ctx->api.port_set_event_mask(handle, AA_VBTD_PORT_EVENT_MASK);
    if (status != 0u) {
        bs_log("port: PORT_SetEventMask failed status=%u", (unsigned)status);
        if (ctx->api.rfcomm_remove_server)
            (void)ctx->api.rfcomm_remove_server(handle);
        ctx->port_handle = 0u;
        return false;
    }
    bs_log("port: event callback armed mask=0x%08x handle=%u",
           AA_VBTD_PORT_EVENT_MASK, (unsigned)handle);
    return true;
}

__attribute__((destructor)) static void aa_bootstrap_dtor(void)
{
    /* The AA listener belongs to this opt-in vbtd lifetime; do not orphan it. */
    if (g_owner_pid == getpid()) {
        if (g_ctx.port_handle != 0u && g_ctx.api.rfcomm_remove_server)
            (void)g_ctx.api.rfcomm_remove_server(g_ctx.port_handle);
        g_ctx.have_port = false;
        stop_sessiond(&g_ctx);
    }
}

/* The loader runs before vbtd's main. Sleeping here would only delay the
 * initialization that wipes the SDP/RFCOMM tables. Wait off-thread, then use
 * the vendor Device Manager mailbox to perform registration on the BT task. */
static aa_vbtd_startup g_startup;

static bool stack_ready(const aa_vbtd_startup *startup)
{
    return startup->is_device_up() && startup->is_registered(AA_VBTD_DM_SUBSYSTEM);
}

static void start_on_bt_task(void *opaque)
{
    const aa_vbtd_startup *startup = opaque;
    if (!stack_ready(startup)) {
        bs_log("aa_bootstrap: vendor stack went down before registration");
        return;
    }
    bs_log("aa_bootstrap: registering on vendor Bluetooth task");
    if (!aa_bootstrap_start(NULL))
        bs_log("aa_bootstrap: registration failed");
}

static void *wait_for_vendor_stack(void *opaque)
{
    aa_vbtd_startup *startup = opaque;
    for (unsigned attempt = 0u; attempt < AA_BOOTSTRAP_READY_POLLS; attempt++) {
        if (stack_ready(startup)) {
            bs_log("aa_bootstrap: vendor Bluetooth ready; queueing registration");
            startup->post(start_on_bt_task, startup);
            return NULL;
        }
        (void)usleep(AA_BOOTSTRAP_READY_POLL_US);
    }
    bs_log("aa_bootstrap: vendor readiness timed out; AA not registered");
    return NULL;
}

static bool is_vendor_process(void)
{
    char path[PATH_MAX];
    const ssize_t len = readlink("/proc/self/exe", path, sizeof path - 1u);
    if (len <= 0 || (size_t)len >= sizeof path - 1u) return false;
    path[len] = '\0';
    return strcmp(path, AA_BOOTSTRAP_VBTD_DIR "vbtd-51") == 0 ||
           strcmp(path, AA_BOOTSTRAP_VBTD_DIR "vbtd-63") == 0;
}

__attribute__((constructor)) static void aa_bootstrap_ctor(void)
{
    const char *armed = getenv(AA_BOOTSTRAP_MARKER);
    if (!armed || strcmp(armed, "1") != 0 || !is_vendor_process()) return;
    g_owner_pid = getpid();
    bs_log("aa_bootstrap: armed by %s=1", AA_BOOTSTRAP_MARKER);
    g_startup.is_device_up = need("BTM_IsDeviceUp");
    g_startup.is_registered = need("bta_sys_is_register");
    g_startup.post = need("bta_dmexecutecallback");
    if (!g_startup.is_device_up || !g_startup.is_registered || !g_startup.post) {
        bs_log("aa_bootstrap: vendor startup API unavailable; AA not registered");
        return;
    }

    pthread_attr_t attr;
    int rc = pthread_attr_init(&attr);
    if (rc == 0) {
        rc = pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (rc == 0) {
            pthread_t worker;
            rc = pthread_create(&worker, &attr, wait_for_vendor_stack, &g_startup);
        }
        (void)pthread_attr_destroy(&attr);
    }
    if (rc != 0) bs_log("aa_bootstrap: cannot start readiness worker (%d)", rc);
}
