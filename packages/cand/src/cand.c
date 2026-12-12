/*
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/*
 * cand — the CAN bus owner and single decode surface for every SCOURGE page.
 *
 * What it is for: today each package that wants a bus value opens its own
 * AF_CAN socket and re-derives a byte offset (battery: four frames, ambient:
 * one), and no page can see anything else.  cand opens the interface once,
 * decodes the whole known map (can_decode.c), and publishes one snapshot so
 * every QML page, the AA bridge and a Home Assistant poll read the same
 * numbers.
 *
 * Two paths, on purpose:
 *   - the readable path (decode + snapshot) is what pages use;
 *   - the raw path: /can/raw(.txt) streams every frame with a monotonic seq,
 *     so a consumer such as battery_daemon can drop its own AF_CAN socket, and
 *     POST /can/tx sends one frame back out - OFF unless --allow-tx, then
 *     whitelisted command ids only, and through the micom helper when one is
 *     configured, because that is the transport those commands were validated
 *     on (a raw AF_CAN write of a command id is not SetCANMicomRecv).
 *   - it never invents a value.  A signal is absent until its frame was seen
 *     and long enough; every value carries age_ms + stale so a page can show
 *     "unknown" instead of a stale number.
 *
 * Endpoints:
 *   /health          liveness
 *   /status          daemon + bus counters + TX state
 *   /can             the snapshot: named signals + per-frame raw data
 *   /can/schema      the decode table itself (offsets, scales, guesses)
 *   /can/ids[?unknown=1]  every id seen, named or UNKNOWN
 *   /can/trace[?ms=N]     recent frames, newest last
 *   /can/raw[?since=&limit=&ids=]      JSON frames after seq N
 *   /can/raw.txt[?since=&limit=&ids=]  the same as lines, for C consumers
 *   POST /can/tx?id=&data=             gated transmit (see TX gateway below)
 *
 * Host-testable without a car: --replay <frames.txt> feeds a captured dump
 * through the exact same decode + JSON path and prints the document to
 * stdout.  That is what packages/cand/tests/test_cand.py runs.
 */
#define _GNU_SOURCE
#include "can_decode.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <ctype.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* 8091 is the Tweaks daemon's port (tweaks_daemon --port 8091): a collision
 * here put cand into a bind loop and starved its own HTTP surface.  The block is
 * 8088 battery, 8090 wifi, 8091 tweaks, 8092 cand, 8093 wifi1b, 8094 ambient,
 * 8095 fake-engine - tests/test_cand.py refuses a duplicate of this value. */
#define PORT_DEFAULT 8092
#define IFACES_MAX 4
#define BODY_MAX 65536
#define TRACE_MAX CAN_DEC_TRACE

typedef struct {
    unsigned long long seq;
    uint32_t id;
    bool ext;
    uint8_t dlc;
    uint8_t data[8];
    long long ms;
} trace_ent;

/*
 * The gateway whitelist.  These four are the frames SCOURGE already sends on
 * this car: battery preheat (0x0C7 burst), the cluster countdown/icon
 * (0x4E8/0x4CC) and the charge-door arm frames (0x4A2).  Everything else is
 * refused unless the owner starts the daemon with --tx-any, which is logged
 * loudly because a raw frame on the wrong bus is how a car does something
 * nobody asked for.
 */
typedef struct {
    uint16_t id;
    const char *why;
} tx_allow_entry;

static const tx_allow_entry g_tx_allow[] = {
    { 0x0C7, "battery preheat burst (WiCAN sequence)" },
    { 0x4E8, "cluster countdown display" },
    { 0x4CC, "cluster icon request" },
    { 0x4A2, "charge door arm frames" },
};

static volatile sig_atomic_t g_stop;
static long long g_started_ms;
static int g_iface_fd[IFACES_MAX];
static char g_iface_name[IFACES_MAX][IFNAMSIZ];
static int g_iface_n;
static int g_port = PORT_DEFAULT;
static bool g_auto;
static const char *g_auto_names[] = { "can0", "can1" };
static int g_auto_idx;
static bool g_auto_locked;
static long long g_auto_since;
static unsigned long long g_auto_base;
static long long g_stale_ms = 2000;
static int g_bind_errno;
static const char *g_status_file;
/* Campaign recording: --record appends every frame to one dump file, and a
 * marker (from the Campaign page or tools/canmark.sh) is a timestamped
 * comment line in the same file, so a drive segment is labelled in place. */
static const char *g_record;
static char g_marker_file[512];
static bool g_replaying;
static FILE *g_record_fp;
static bool g_verbose;
static unsigned long long g_unknown_frames;

static trace_ent g_trace[TRACE_MAX];
static size_t g_trace_count;
static size_t g_trace_head;
static unsigned long long g_seq;

/* TX gateway state.  Off unless --allow-tx; the whitelist still applies. */
static bool g_tx_enabled;
static bool g_tx_any;
static const char *g_tx_helper;
static unsigned long g_tx_count;
static char g_tx_last[48] = "none";

static char g_body[BODY_MAX];

static const char *tx_backend(void);
static void tx_handle(int fd, const char *query);

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void logf_(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fflush(stderr);
}

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

/* ---------------- bus ---------------- */

/* A down interface yields no frames at all, which is indistinguishable from a
 * sleeping bus.  can_sniff already brings it up for the same reason. */
/* Why the last interface open failed, for /status and the log. */
static char g_iface_error[160] = "";
static bool g_iface_up;

/*
 * Bringing the interface up is OFF by default and that is deliberate: a CAN
 * device without bit-timing refuses IFF_UP and the kernel logs
 * "can0: bit-timing not yet defined" - a reader must not start configuring a
 * bus the vehicle stack owns, and it must not look like a fault in our log.
 * --iface-up is the explicit opt-in for a bench/vcan setup.
 */
static void iface_up(const char *name)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0 && !(ifr.ifr_flags & IFF_UP)) {
        if (!g_iface_up) {
            logf_("cand: %s is down; waiting for the vehicle stack "
                  "(--iface-up would set IFF_UP, which a device without "
                  "bit-timing refuses)\n", name);
            close(fd);
            return;
        }
        ifr.ifr_flags = (short)(ifr.ifr_flags | IFF_UP);
        if (ioctl(fd, SIOCSIFFLAGS, &ifr) == 0)
            logf_("cand: %s was down, brought it up\n", name);
        else
            logf_("cand: could not bring %s up: %s\n", name, strerror(errno));
    }
    close(fd);
}

static int can_open(const char *name)
{
    int fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0) {
        logf_("cand: socket(PF_CAN) for %s: %s\n", name, strerror(errno));
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);

    struct ifreq ifr;
    memset(&ifr, 0, sizeof ifr);
    snprintf(ifr.ifr_name, sizeof ifr.ifr_name, "%s", name);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
        snprintf(g_iface_error, sizeof g_iface_error, "%s: %s", name, strerror(errno));
        logf_("cand: no such interface %s: %s\n", name, strerror(errno));
        close(fd);
        return -1;
    }

    struct sockaddr_can addr;
    memset(&addr, 0, sizeof addr);
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
        /* ENETDOWN/ENODEV here is the normal state of a CAN device with no
         * bit-timing: the interface exists but cannot be bound yet.  Retrying is
         * auto_tick's job; this string is how the owner sees it in /status. */
        snprintf(g_iface_error, sizeof g_iface_error, "%s: bind %s", name,
                 strerror(errno));
        logf_("cand: bind(%s): %s\n", name, strerror(errno));
        close(fd);
        return -1;
    }

    /* No filter on purpose: the id map ("what else is on this bus") is one of
     * the things this daemon exists to answer. */
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

static void trace_push(uint32_t id, bool ext, const uint8_t *data, uint8_t dlc,
                       long long ms)
{
    trace_ent *t = &g_trace[g_trace_head];
    memset(t, 0, sizeof *t);
    t->seq = ++g_seq;
    t->id = id;
    t->ext = ext;
    t->dlc = dlc > 8 ? 8 : dlc;
    if (data && t->dlc) memcpy(t->data, data, t->dlc);
    t->ms = ms;
    g_trace_head = (g_trace_head + 1) % TRACE_MAX;
    if (g_trace_count < TRACE_MAX) g_trace_count++;
}

static void feed_frame(uint32_t id, bool ext, const uint8_t *data, uint8_t dlc,
                       long long ms)
{
    trace_push(id, ext, data, dlc, ms);
    if (g_record_fp && !g_replaying) {
        fprintf(g_record_fp, "@%lld %lX", ms, (unsigned long)id);
        for (uint8_t i = 0; i < dlc && i < 8; i++) fprintf(g_record_fp, " %02X", data[i]);
        fputc('\n', g_record_fp);
    }
    if (!can_id_touch(id, ext, data, dlc, ms)) return;
    if (!can_frame_lookup(id, ext)) g_unknown_frames++;
}

/*
 * --iface auto: the reference car enumerated I-CAN as can1 while the battery
 * SPEC says can0, and a daemon bound to the wrong one looks exactly like a
 * sleeping bus.  Probe for 10 s, lock onto the first interface that publishes,
 * and re-probe if that one goes quiet for a minute (the mapping can change
 * after a vehicle sleep).
 */
static void open_slot0(const char *name)
{
    if (g_iface_fd[0] >= 0) close(g_iface_fd[0]);
    snprintf(g_iface_name[0], IFNAMSIZ, "%s", name);
    g_iface_n = 1;
    iface_up(g_iface_name[0]);
    g_iface_fd[0] = can_open(g_iface_name[0]);
    g_auto_since = now_ms();
    g_auto_base = can_frames_total();
}

static void auto_tick(long long now)
{
    if (!g_auto) return;
    if (can_frames_total() != g_auto_base) {
        g_auto_base = can_frames_total();
        g_auto_since = now;
        if (!g_auto_locked) {
            g_auto_locked = true;
            logf_("cand: locked onto %s (%llu frames)\n", g_iface_name[0],
                  g_auto_base);
        }
        return;
    }
    long long limit = g_auto_locked ? 60000 : 10000;
    if (now - g_auto_since < limit) return;
    g_auto_idx = (g_auto_idx + 1) % (int)(sizeof g_auto_names / sizeof g_auto_names[0]);
    logf_("cand: %s silent for %lld s, probing %s\n", g_iface_name[0],
          (now - g_auto_since) / 1000, g_auto_names[g_auto_idx]);
    g_auto_locked = false;
    open_slot0(g_auto_names[g_auto_idx]);
}

/* Drain a non-blocking CAN socket.  Returns the number of frames read. */
static int drain_iface(int fd)
{
    int got = 0;
    for (int i = 0; i < 256; i++) {
        struct can_frame f;
        ssize_t n = read(fd, &f, sizeof f);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n < (ssize_t)sizeof(struct can_frame)) continue;
        if (f.can_id & CAN_ERR_FLAG) continue;
        bool ext = (f.can_id & CAN_EFF_FLAG) != 0;
        uint32_t id = ext ? (f.can_id & CAN_EFF_MASK) : (f.can_id & CAN_SFF_MASK);
        feed_frame(id, ext, f.data, f.can_dlc, now_ms());
        got++;
    }
    return got;
}

/* ---------------- HTTP ---------------- */

static void http_reply(int fd, int code, const char *body)
{
    char hdr[256];
    const char *reason = code == 200 ? "OK" : (code == 405 ? "Method Not Allowed"
                                                 : (code == 404 ? "Not Found" : "Error"));
    int n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s" "\r\n"
                     "Content-Type: application/json" "\r\n"
                     "Content-Length: %zu" "\r\n"
                     "Connection: close" "\r\n"
                     "Cache-Control: no-store" "\r\n\r\n",
                     code, reason, strlen(body));
    if (n > 0) (void)!write(fd, hdr, (size_t)n);
    (void)!write(fd, body, strlen(body));
}

static void trace_json(char *buf, size_t sz, long long window_ms)
{
    can_json j;
    can_json_init(&j, buf, sz);
    long long now = now_ms();
    can_json_add(&j, "{\"ok\":true,\"ts_ms\":%lld,\"count\":%zu,\"frames\":[",
                 now, g_trace_count);
    bool first = true;
    size_t start = (g_trace_head + TRACE_MAX - g_trace_count) % TRACE_MAX;
    for (size_t i = 0; i < g_trace_count; i++) {
        const trace_ent *t = &g_trace[(start + i) % TRACE_MAX];
        if (window_ms > 0 && now - t->ms > window_ms) continue;
        char key[16];
        can_frame_key(key, sizeof key, t->id, t->ext);
        can_json_add(&j, "%s{\"seq\":%llu,\"t_ms\":%lld,\"id\":\"%s\","
                         "\"ext\":%s,\"dlc\":%u,\"data\":\"",
                     first ? "" : ",", t->seq, t->ms, key,
                     t->ext ? "true" : "false", (unsigned)t->dlc);
        for (uint8_t k = 0; k < t->dlc; k++)
            can_json_add(&j, k ? " %02x" : "%02x", t->data[k]);
        can_json_add(&j, "\"}");
        first = false;
    }
    can_json_add(&j, "]}\n");
    can_json_end(&j);
}

static bool query_num(const char *query, const char *name, long long *out);

static bool query_text(const char *query, const char *name, char *out, size_t n)
{
    if (out && n) out[0] = 0;
    if (!query) return false;
    size_t nlen = strlen(name);
    for (const char *p = query; p && *p; ) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > nlen && !strncmp(p, name, nlen) && p[nlen] == '=') {
            size_t vlen = len - nlen - 1;
            if (vlen >= n) vlen = n - 1;
            memcpy(out, p + nlen + 1, vlen);
            out[vlen] = '\0';
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

/* "2FC,326,036" -> ids.  An empty filter means "everything". */
static int parse_id_filter(const char *text, uint32_t *out, int max)
{
    int n = 0;
    if (!text || !text[0]) return 0;
    const char *p = text;
    while (*p && n < max) {
        char *end = NULL;
        unsigned long v = strtoul(p, &end, 16);
        if (end == p) break;
        if (v <= 0x1FFFFFFFu) out[n++] = (uint32_t)v;
        p = end;
        while (*p == ',' || *p == ' ') p++;
    }
    return n;
}

static bool id_allowed(uint32_t id, const uint32_t *ids, int n)
{
    if (!n) return true;
    for (int i = 0; i < n; i++) if (ids[i] == id) return true;
    return false;
}

#define RAW_MAX 256
static size_t g_raw_idx[RAW_MAX];

/*
 * The raw path exists for C consumers that must not re-open the socket: the
 * battery daemon drains "everything after seq N" instead of holding its own
 * AF_CAN fd.  Every frame carries a monotonic seq, so a consumer that falls
 * behind by more than the ring learns it lost frames (lost=true) instead of
 * silently skipping them.
 */
static size_t raw_collect(unsigned long long since, long long limit,
                          const uint32_t *ids, int idn, bool *lost,
                          unsigned long long *last_seq)
{
    *last_seq = g_seq;
    *lost = false;
    if (limit <= 0 || limit > RAW_MAX) limit = RAW_MAX;
    if (!g_trace_count) return 0;

    size_t oldest_idx = (g_trace_head + TRACE_MAX - g_trace_count) % TRACE_MAX;
    /* Two ways a consumer is out of sync: it fell behind the ring, or its
     * cursor is newer than our counter - which means we restarted and the
     * cursor belongs to a previous run.  Both must be reported, otherwise a
     * restarted gateway silently stops feeding its consumer forever. */
    if (since + 1 < g_trace[oldest_idx].seq) *lost = true;
    if (since > g_seq) *lost = true;

    size_t n = 0;
    for (size_t i = 0; i < g_trace_count && n < (size_t)limit; i++) {
        size_t idx = (oldest_idx + i) % TRACE_MAX;
        const trace_ent *t = &g_trace[idx];
        if (t->seq <= since) continue;
        if (!id_allowed(t->id, ids, idn)) continue;
        g_raw_idx[n++] = idx;
    }
    return n;
}

static void raw_json(char *buf, size_t sz, const char *query)
{
    long long since = 0, limit = RAW_MAX;
    char filter[512];
    uint32_t ids[16];
    (void)query_num(query, "since", &since);
    (void)query_num(query, "limit", &limit);
    bool have_filter = query_text(query, "ids", filter, sizeof filter);
    int idn = have_filter ? parse_id_filter(filter, ids, 16) : 0;

    bool lost = false;
    unsigned long long last = 0;
    size_t n = raw_collect(since < 0 ? 0 : (unsigned long long)since, limit,
                           ids, idn, &lost, &last);

    can_json j;
    can_json_init(&j, buf, sz);
    can_json_add(&j, "{\"ok\":true,\"seq\":%llu,\"since\":%lld,\"count\":%zu,"
                     "\"lost\":%s,\"frames\":[",
                 last, since, n, lost ? "true" : "false");
    for (size_t i = 0; i < n; i++) {
        const trace_ent *t = &g_trace[g_raw_idx[i]];
        char key[16];
        can_frame_key(key, sizeof key, t->id, t->ext);
        can_json_add(&j, "%s{\"seq\":%llu,\"t_ms\":%lld,\"id\":\"%s\","
                         "\"ext\":%s,\"dlc\":%u,\"data\":\"",
                     i ? "," : "", t->seq, t->ms, key, t->ext ? "true" : "false",
                     (unsigned)t->dlc);
        for (uint8_t k = 0; k < t->dlc; k++)
            can_json_add(&j, k ? " %02x" : "%02x", t->data[k]);
        can_json_add(&j, "\"}");
    }
    can_json_add(&j, "]}\n");
    can_json_end(&j);
}

/*
 * The same window as line-oriented text, because the battery daemon is C and
 * a text line is easier to parse correctly than a nested JSON array:
 *   @seq <next cursor>
 *   @lost 0|1
 *   <seq> <id> <dlc> <b0> .. <b7>
 */
static void raw_txt(char *buf, size_t sz, const char *query)
{
    long long since = 0, limit = RAW_MAX;
    char filter[512];
    uint32_t ids[16];
    (void)query_num(query, "since", &since);
    (void)query_num(query, "limit", &limit);
    bool have_filter = query_text(query, "ids", filter, sizeof filter);
    int idn = have_filter ? parse_id_filter(filter, ids, 16) : 0;

    bool lost = false;
    unsigned long long last = 0;
    size_t n = raw_collect(since < 0 ? 0 : (unsigned long long)since, limit,
                           ids, idn, &lost, &last);

    can_json j;
    can_json_init(&j, buf, sz);
    can_json_add(&j, "@seq %llu\n@lost %d\n", last, lost ? 1 : 0);
    for (size_t i = 0; i < n; i++) {
        const trace_ent *t = &g_trace[g_raw_idx[i]];
        char key[16];
        can_frame_key(key, sizeof key, t->id, t->ext);
        can_json_add(&j, "%llu %s %u", t->seq, key, (unsigned)t->dlc);
        for (uint8_t k = 0; k < t->dlc; k++)
            can_json_add(&j, " %02x", t->data[k]);
        can_json_add(&j, "\n");
    }
    can_json_end(&j);
}

static void http_reply_text(int fd, int code, const char *body)
{
    char hdr[256];
    int n = snprintf(hdr, sizeof hdr,
                     "HTTP/1.1 %d %s" "\r\n"
                     "Content-Type: text/plain; charset=utf-8" "\r\n"
                     "Content-Length: %zu" "\r\n"
                     "Connection: close" "\r\n"
                     "Cache-Control: no-store" "\r\n\r\n",
                     code, code == 200 ? "OK" : "Error", strlen(body));
    if (n > 0) (void)!write(fd, hdr, (size_t)n);
    (void)!write(fd, body, strlen(body));
}

static void status_json(char *buf, size_t sz)
{
    can_json j;
    can_json_init(&j, buf, sz);
    long long now = now_ms();
    can_json_add(&j, "{\"ok\":true,\"service\":\"cand\",\"rx_only\":%s,"
                     "\"pid\":%ld,\"uptime_ms\":%lld,\"port\":%d,\"stale_ms\":%lld,"
                     "\"frames_total\":%llu,\"unknown_frames\":%llu,\"ids\":%zu,"
                     "\"tx\":{\"enabled\":%s,\"backend\":\"%s\",\"any\":%s,"
                     "\"count\":%lu,\"last\":\"",
                 g_tx_enabled ? "false" : "true",
                 (long)getpid(), now - g_started_ms, g_port, g_stale_ms,
                 can_frames_total(), g_unknown_frames, can_id_count(),
                 g_tx_enabled ? "true" : "false", tx_backend(),
                 g_tx_any ? "true" : "false", g_tx_count);
    can_json_escape(&j, g_tx_last);
    can_json_add(&j, "\"},\"ifaces\":[");
    for (int i = 0; i < g_iface_n; i++)
        can_json_add(&j, "%s\"%s\"", i ? "," : "", g_iface_name[i]);
    can_json_add(&j, "],\"iface_error\":\"");
    can_json_escape(&j, g_iface_error);
    can_json_add(&j, "\",\"iface_open\":%s}\n", g_iface_fd[0] >= 0 ? "true" : "false");
    can_json_end(&j);
}

static void write_status_file(const char *snapshot)
{
    if (!g_status_file) return;
    FILE *f = fopen(g_status_file, "w");
    if (!f) return;
    fputs(snapshot, f);
    fputc('\n', f);
    fclose(f);
}

static bool query_num(const char *query, const char *name, long long *out)
{
    if (!query) return false;
    size_t nlen = strlen(name);
    for (const char *p = query; p && *p; ) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (len > nlen && !strncmp(p, name, nlen) && p[nlen] == '=') {
            *out = strtoll(p + nlen + 1, NULL, 10);
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}


/* ---- campaign markers --------------------------------------------------- */
/* A marker is one line "@<ms> # <label>" in the recording (or the marker
 * file when nothing is recorded).  The Campaign page sends them as the user
 * walks through the checklist, so a later "cand --replay <dump> --mode
 * campaign" can cut the drive into labelled segments. */

static int url_decode(const char *src, char *dst, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; src[i] && o + 1 < cap; i++) {
        char c = src[i];
        if (c == '+') {
            dst[o++] = ' ';
        } else if (c == '%' && isxdigit((unsigned char)src[i + 1]) &&
                   isxdigit((unsigned char)src[i + 2])) {
            char hex[3] = { src[i + 1], src[i + 2], 0 };
            dst[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            dst[o++] = c;
        }
    }
    dst[o] = 0;
    return (int)o;
}

static void marker_append(const char *label)
{
    const char *path = g_marker_file[0] ? g_marker_file : "/rw_data/cand/markers.txt";
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "@%lld # %s\n", now_ms(), label ? label : "");
    fclose(f);
    if (g_record_fp) fflush(g_record_fp);
}

/* The tail of the marker file, newest last, as JSON (for the page). */
static void markers_json(char *buf, size_t sz)
{
    const char *path = g_marker_file[0] ? g_marker_file : "/rw_data/cand/markers.txt";
    static char ring[24][200];
    int n = 0;
    FILE *f = fopen(path, "r");
    if (f) {
        char line[200];
        while (fgets(line, sizeof line, f)) {
            if (line[0] != '@' || !strchr(line, '#')) continue;
            snprintf(ring[n % 24], sizeof ring[0], "%s", line);
            n++;
        }
        fclose(f);
    }
    size_t o = (size_t)snprintf(buf, sz, "{\"file\":\"%s\",\"markers\":[", path);
    int shown = n < 24 ? n : 24;
    for (int i = 0; i < shown; i++) {
        char *entry = ring[(n - shown + i) % 24];
        long long ms = atoll(entry + 1);
        char *hash = strchr(entry, '#');
        char *lbl = hash ? hash + 1 : entry + strlen(entry);
        while (*lbl == ' ') lbl++;
        char *nl = strchr(lbl, '\n');
        if (nl) *nl = 0;
        if (i) o += (size_t)snprintf(buf + o, sz - o, ",");
        o += (size_t)snprintf(buf + o, sz - o, "{\"ms\":%lld,\"label\":\"", ms);
        for (const char *q = lbl; *q; q++) {
            if (*q == '"' || *q == '\\') { if (o + 2 < sz) { buf[o++] = '\\'; buf[o++] = *q; } }
            else if (o + 1 < sz) buf[o++] = *q;
        }
        o += (size_t)snprintf(buf + o, sz - o, "\"}");
    }
    snprintf(buf + o, sz - o, "]}\n");
}

static void http_handle(int fd, const char *iface_label)
{
    char req[2048];
    ssize_t n = read(fd, req, sizeof req - 1);
    if (n <= 0) { close(fd); return; }
    req[n] = '\0';

    char method[8] = {0};
    char path[160] = {0};
    if (sscanf(req, "%7s %159s", method, path) != 2) {
        http_reply(fd, 400, "{\"ok\":false,\"error\":\"bad request\"}\n");
        close(fd);
        return;
    }

    char *query = strchr(path, '?');
    if (query) { *query = '\0'; query++; }

    long long now = now_ms();

    if (!strcmp(method, "POST") && !strcmp(path, "/can/tx")) {
        tx_handle(fd, query);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/can/marker")) {
        /* A labelled campaign step: a note in the recording, never a car write. */
        char label[160] = "";
        if (query && !strncmp(query, "label=", 6)) url_decode(query + 6, label, sizeof label);
        marker_append(label);
        http_reply(fd, 200, "{\"ok\":true}\n");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/can/markers")) {
        markers_json(g_body, sizeof g_body);
        http_reply(fd, 200, g_body);
    } else if (strcmp(method, "GET") != 0) {
        http_reply(fd, 405,
                   "{\"ok\":false,\"error\":\"only GET is served; the one write path "
                   "is POST /can/tx with --allow-tx, whitelisted ids only\"}\n");
    } else if (!strcmp(path, "/health")) {
        snprintf(g_body, sizeof g_body, "{\"ok\":true,\"service\":\"cand\","
                                        "\"uptime_ms\":%lld}\n", now - g_started_ms);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/status")) {
        status_json(g_body, sizeof g_body);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/can")) {
        can_dec_snapshot(g_body, sizeof g_body, now, g_stale_ms, iface_label);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/can/schema")) {
        can_dec_schema(g_body, sizeof g_body);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/can/ids")) {
        long long unknown = 0;
        bool only = query_num(query, "unknown", &unknown) && unknown != 0;
        can_dec_idmap(g_body, sizeof g_body, now, only);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/can/trace")) {
        long long window = 0;
        (void)query_num(query, "ms", &window);
        trace_json(g_body, sizeof g_body, window);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/can/raw")) {
        raw_json(g_body, sizeof g_body, query);
        http_reply(fd, 200, g_body);
    } else if (!strcmp(path, "/can/raw.txt")) {
        raw_txt(g_body, sizeof g_body, query);
        http_reply_text(fd, 200, g_body);
    } else {
        http_reply(fd, 404, "{\"ok\":false,\"error\":\"unknown endpoint\"}\n");
    }
    close(fd);
}

static int http_listen(int port)
{
    g_bind_errno = 0;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        g_bind_errno = errno;
        logf_("cand: socket(AF_INET): %s\n", strerror(errno));
        return -1;
    }
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
        g_bind_errno = errno;
        logf_("cand: bind(127.0.0.1:%d): %s%s\n", port, strerror(errno),
              errno == EACCES ? " (permission denied: check the process's SMACK label "
                                "against a daemon that binds fine, e.g. battery_daemon)" : "");
        close(fd);
        return -1;
    }
    if (listen(fd, 8) < 0) {
        g_bind_errno = errno;
        logf_("cand: listen: %s\n", strerror(errno));
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    return fd;
}

/* ---------------- TX gateway ---------------- */

static const tx_allow_entry *tx_lookup(uint16_t id)
{
    for (size_t i = 0; i < sizeof g_tx_allow / sizeof g_tx_allow[0]; i++)
        if (g_tx_allow[i].id == id) return &g_tx_allow[i];
    return NULL;
}

static const char *tx_backend(void)
{
    if (!g_tx_enabled) return "disabled";
    return g_tx_helper ? "micom" : "raw";
}

/* The validated transport for these ids is the micom (a raw AF_CAN write of a
 * command id is not the same thing as SetCANMicomRecv).  Same argv shape the
 * battery daemon uses: array:byte:0xIDhi,0xIDlo,0xDLC,d0..d7. */
static int tx_send_micom(uint16_t id, const uint8_t *d, uint8_t dlc)
{
    char arg[220];
    int n = snprintf(arg, sizeof arg,
                     "array:byte:0x%02x,0x%02x,0x%02x,0x%02x,0x%02x,0x%02x,"
                     "0x%02x,0x%02x,0x%02x,0x%02x,0x%02x",
                     (id >> 8) & 0xFF, id & 0xFF, dlc,
                     d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
    if (n < 0 || (size_t)n >= sizeof arg) return -1;

    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        execl(g_tx_helper, "CANService", arg, (char *)NULL);
        _exit(127);
    }
    /* Bounded wait: a helper that hangs must not wedge the HTTP loop. */
    for (int i = 0; i < 100; i++) {
        int st = 0;
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
        if (r < 0) return -1;
        struct timespec ts = { 0, 20 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
    kill(pid, SIGKILL);
    (void)waitpid(pid, NULL, 0);
    return -1;
}

static int tx_send_raw(uint16_t id, const uint8_t *d, uint8_t dlc)
{
    if (g_iface_fd[0] < 0) return -1;
    struct can_frame fr;
    memset(&fr, 0, sizeof fr);
    fr.can_id = id & CAN_SFF_MASK;
    fr.can_dlc = dlc;
    memcpy(fr.data, d, dlc);
    ssize_t w = write(g_iface_fd[0], &fr, sizeof fr);
    return w == (ssize_t)sizeof fr ? 0 : -1;
}

static int tx_send(uint16_t id, const uint8_t *d, uint8_t dlc)
{
    int rc = g_tx_helper ? tx_send_micom(id, d, dlc) : tx_send_raw(id, d, dlc);
    g_tx_count++;
    snprintf(g_tx_last, sizeof g_tx_last, "%03X %02X %02X %02X %02X %02X %02X %02X %02X",
             id, d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]);
    logf_("cand: tx %s via %s rc=%d\n", g_tx_last, tx_backend(), rc);
    return rc;
}

/*
 * POST /can/tx?id=0C7&data=00,00,00,40,03,00,00,00
 *
 * The readable path stays the readable path: pages never need this.  It exists
 * so a page/test/one-off can drive a whitelisted frame through the gateway
 * instead of exec'ing the micom helper itself, and it stays off unless the
 * owner asked for it.
 */
static void tx_handle(int fd, const char *query)
{
    char idtext[16] = "", datatext[128] = "";
    (void)query_text(query, "id", idtext, sizeof idtext);
    if (!idtext[0]) (void)query_text(query, "can_id", idtext, sizeof idtext);
    (void)query_text(query, "data", datatext, sizeof datatext);
    if (!datatext[0]) (void)query_text(query, "d", datatext, sizeof datatext);

    if (!g_tx_enabled) {
        http_reply(fd, 403, "{\"ok\":false,\"error\":\"transmit disabled; start cand "
                            "with --allow-tx (whitelisted ids only)\"}\n");
        return;
    }
    if (!idtext[0]) {
        http_reply(fd, 400, "{\"ok\":false,\"error\":\"missing id\"}\n");
        return;
    }
    char *end = NULL;
    unsigned long id = strtoul(idtext, &end, 16);
    if (end == idtext || id > 0x7FF) {
        http_reply(fd, 400, "{\"ok\":false,\"error\":\"id must be a hex 11-bit id\"}\n");
        return;
    }

    uint8_t data[8];
    uint8_t dlc = 0;
    const char *p = datatext;
    while (*p && dlc < 8) {
        while (*p == ',' || *p == ' ' || *p == ':') p++;
        if (!*p) break;
        char *e2 = NULL;
        unsigned long v = strtoul(p, &e2, 16);
        if (e2 == p || v > 0xFF) {
            http_reply(fd, 400, "{\"ok\":false,\"error\":\"data must be hex bytes\"}\n");
            return;
        }
        data[dlc++] = (uint8_t)v;
        p = e2;
    }
    if (dlc == 0) {
        http_reply(fd, 400, "{\"ok\":false,\"error\":\"missing data\"}\n");
        return;
    }
    for (uint8_t i = dlc; i < 8; i++) data[i] = 0;

    const tx_allow_entry *allow = tx_lookup((uint16_t)id);
    if (!allow && !g_tx_any) {
        snprintf(g_body, sizeof g_body,
                 "{\"ok\":false,\"error\":\"%03lX is not in the TX whitelist\","
                 "\"hint\":\"--tx-any overrides, deliberately\"}\n", id);
        http_reply(fd, 403, g_body);
        return;
    }

    int rc = tx_send((uint16_t)id, data, dlc);
    if (rc != 0) {
        snprintf(g_body, sizeof g_body,
                 "{\"ok\":false,\"error\":\"send failed\",\"backend\":\"%s\","
                 "\"rc\":%d}\n", tx_backend(), rc);
        http_reply(fd, 502, g_body);
        return;
    }

    can_json j;
    can_json_init(&j, g_body, sizeof g_body);
    can_json_add(&j, "{\"ok\":true,\"tx\":{\"id\":\"%03lX\",\"dlc\":%u,"
                     "\"data\":\"", id, (unsigned)dlc);
    for (uint8_t i = 0; i < dlc; i++)
        can_json_add(&j, i ? " %02x" : "%02x", data[i]);
    can_json_add(&j, "\",\"backend\":\"%s\",\"why\":\"", tx_backend());
    can_json_escape(&j, allow ? allow->why : "raw (--tx-any)");
    can_json_add(&j, "\",\"count\":%lu}}\n", g_tx_count);
    can_json_end(&j);
    http_reply(fd, 200, g_body);
}

/* ---------------- replay ---------------- */

/*
 * frames.txt: one frame per line, an optional "@<ms>" timestamp token first,
 * then the id (hex, 0x optional; >0x7FF means extended) and up to 8 data
 * bytes.  '#' starts a comment.  Missing timestamps advance 10 ms per frame,
 * so a dump without timing still produces a deterministic snapshot.
 */
static long long g_replay_offset;

/* Highest timestamp in a dump, so --serve can rebase it onto "now" and the
 * snapshot ages look real while a page is developed without a car. */
static long long replay_max_stamp(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[512];
    long long max = 0, clock = 0;
    while (fgets(line, sizeof line, f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *save = NULL;
        char *tok = strtok_r(line, " \t\r\n", &save);
        if (!tok) continue;
        if (tok[0] == '@') {
            max = strtoll(tok + 1, NULL, 10);
            clock = max;
            tok = strtok_r(NULL, " \t\r\n", &save);
            if (!tok) continue;
        } else {
            clock += 10;
            if (clock > max) max = clock;
        }
    }
    fclose(f);
    return max;
}

static int replay_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        logf_("cand: %s: %s\n", path, strerror(errno));
        return 2;
    }
    char line[512];
    long long clock = 0;
    while (fgets(line, sizeof line, f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *save = NULL;
        char *tok = strtok_r(line, " \t\r\n", &save);
        if (!tok) continue;

        long long stamp = clock;
        if (tok[0] == '@') {
            stamp = strtoll(tok + 1, NULL, 10);
            tok = strtok_r(NULL, " \t\r\n", &save);
            if (!tok) continue;
        }
        unsigned long raw = strtoul(tok, NULL, 16);
        if (raw > 0x1FFFFFFFu) continue;
        uint8_t data[8];
        uint8_t dlc = 0;
        while ((tok = strtok_r(NULL, " \t\r\n", &save)) && dlc < 8)
            data[dlc++] = (uint8_t)strtoul(tok, NULL, 16);
        clock = stamp;
        feed_frame((uint32_t)raw, raw > 0x7FFu, data, dlc, stamp + g_replay_offset);
        clock += 10;
    }
    fclose(f);
    return 0;
}


/* ---------------- campaign report ---------------- */

/*
 * "cand --replay <dump> --mode campaign" cuts a recorded drive into the
 * segments the Campaign page labelled (marker lines "@<ms> # <label>") and
 * prints, per segment, the ids seen with their frame count and last payload -
 * the decode backlog, already grouped by what the user did.
 */
typedef struct { uint32_t id; unsigned count; uint8_t dlc; uint8_t data[8]; } camp_id;
static camp_id g_camp_ids[256];
static int g_camp_nids;
static long long g_camp_clock, g_camp_seg_start;
static char g_camp_label[160];
static bool g_camp_any;

static void campaign_flush(void)
{
    if (!g_camp_any) return;
    printf("## %s  (%lld ms)\n", g_camp_label, g_camp_clock - g_camp_seg_start);
    /* most frequent first: that is what a segment is about */
    for (int a = 0; a < g_camp_nids; a++)
        for (int b = a + 1; b < g_camp_nids; b++)
            if (g_camp_ids[b].count > g_camp_ids[a].count) {
                camp_id tmp = g_camp_ids[a]; g_camp_ids[a] = g_camp_ids[b]; g_camp_ids[b] = tmp;
            }
    for (int i = 0; i < g_camp_nids; i++) {
        printf("   %03X  %5u frames  last", g_camp_ids[i].id, g_camp_ids[i].count);
        for (int k = 0; k < g_camp_ids[i].dlc && k < 8; k++) printf(" %02X", g_camp_ids[i].data[k]);
        printf("\n");
    }
    printf("\n");
    g_camp_nids = 0;
    g_camp_any = false;
}

static int campaign_report(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        logf_("cand: %s: %s\n", path, strerror(errno));
        return 2;
    }
    char line[512];
    g_camp_clock = g_camp_seg_start = 0;
    snprintf(g_camp_label, sizeof g_camp_label, "(before the first marker)");
    g_camp_nids = 0;
    g_camp_any = false;
    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        if (line[0] == '@') {
            char *sp = strchr(line, ' ');
            long long stamp = strtoll(line + 1, NULL, 10);
            g_camp_clock = stamp;
            if (sp && sp[1] == '#') {
                campaign_flush();
                char *lbl = sp + 2;
                while (*lbl == ' ') lbl++;
                snprintf(g_camp_label, sizeof g_camp_label, "%s", lbl);
                g_camp_seg_start = stamp;
                g_camp_any = true;
                continue;
            }
        }
        char *save = NULL;
        char *tok = strtok_r(line, " \t", &save);
        if (!tok) continue;
        if (tok[0] == '@') {
            tok = strtok_r(NULL, " \t", &save);
            if (!tok) continue;
        }
        if (tok[0] == '#') continue;
        unsigned long raw = strtoul(tok, NULL, 16);
        uint8_t data[8], dlc = 0;
        while ((tok = strtok_r(NULL, " \t", &save)) && dlc < 8)
            data[dlc++] = (uint8_t)strtoul(tok, NULL, 16);
        int slot = -1;
        for (int i = 0; i < g_camp_nids; i++)
            if (g_camp_ids[i].id == raw) { slot = i; break; }
        if (slot < 0 && g_camp_nids < 256) {
            slot = g_camp_nids++;
            g_camp_ids[slot].id = (uint32_t)raw;
            g_camp_ids[slot].count = 0;
        }
        if (slot >= 0) {
            g_camp_ids[slot].count++;
            g_camp_ids[slot].dlc = dlc;
            memcpy(g_camp_ids[slot].data, data, dlc);
        }
        g_camp_any = true;
    }
    g_camp_clock += 1;
    campaign_flush();
    fclose(f);
    return 0;
}

static void emit_mode(const char *mode, long long at_ms, const char *iface_label)
{
    long long at = at_ms >= 0 ? at_ms : now_ms();
    if (!strcmp(mode, "schema")) can_dec_schema(g_body, sizeof g_body);
    else if (!strcmp(mode, "ids")) can_dec_idmap(g_body, sizeof g_body, at, false);
    else if (!strcmp(mode, "trace")) trace_json(g_body, sizeof g_body, 0);
    else can_dec_snapshot(g_body, sizeof g_body, at, g_stale_ms, iface_label);
    fputs(g_body, stdout);
}

/* ---------------- main ---------------- */

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--iface can0[,can1]|auto|none] [--port %d] [--status-file path]\n"
            "          [--stale-ms N] [--allow-tx [--tx-any] [--tx-helper /path/CANService]]\n"
            "          [--iface-up] [--verbose]\n"
            "          [--record <dump-file>] [--marker-file <file>]\n"
            "       %s --replay <frames.txt> [--at <ms>] [--mode snapshot|ids|schema|trace|campaign]\n"
            "       %s --replay <frames.txt> --serve [--port %d]   (no-car simulator)\n"
            "\n"
            "Reads are unfiltered.  Transmit is OFF unless --allow-tx: then only the\n"
            "whitelisted command ids are accepted (0x0C7 preheat, 0x4E8/0x4CC cluster,\n"
            "0x4A2 charge door) unless --tx-any, and --tx-helper routes them through the\n"
            "micom, which is the path those commands were validated on.\n",
            argv0, PORT_DEFAULT, argv0, argv0, PORT_DEFAULT);
}

static int parse_ifaces(const char *list)
{
    char work[128];
    snprintf(work, sizeof work, "%s", list);
    if (!strcmp(work, "none")) return 0;
    char *save = NULL;
    for (char *tok = strtok_r(work, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
        if (g_iface_n >= IFACES_MAX) break;
        snprintf(g_iface_name[g_iface_n], IFNAMSIZ, "%s", tok);
        g_iface_n++;
    }
    return g_iface_n;
}

int main(int argc, char **argv)
{
    const char *iface_arg = "can0";
    const char *replay = NULL;
    const char *mode = "snapshot";
    long long at_ms = -1;
    bool serve = false;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--iface") && i + 1 < argc) {
            iface_arg = argv[++i];
        } else if (!strcmp(argv[i], "--port") && i + 1 < argc) {
            g_port = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "--status-file") && i + 1 < argc) {
            g_status_file = argv[++i];
        } else if (!strcmp(argv[i], "--stale-ms") && i + 1 < argc) {
            g_stale_ms = atoll(argv[++i]);
        } else if (!strcmp(argv[i], "--replay") && i + 1 < argc) {
            replay = argv[++i];
        } else if (!strcmp(argv[i], "--at") && i + 1 < argc) {
            at_ms = atoll(argv[++i]);
        } else if (!strcmp(argv[i], "--mode") && i + 1 < argc) {
            mode = argv[++i];
        } else if (!strcmp(argv[i], "--serve")) {
            serve = true;
        } else if (!strcmp(argv[i], "--allow-tx")) {
            g_tx_enabled = true;
        } else if (!strcmp(argv[i], "--tx-any")) {
            g_tx_enabled = true;
            g_tx_any = true;
        } else if (!strcmp(argv[i], "--tx-helper") && i + 1 < argc) {
            g_tx_helper = argv[++i];
            g_tx_enabled = true;
        } else if (!strcmp(argv[i], "--iface-up")) {
            g_iface_up = true;
        } else if (!strcmp(argv[i], "--record") && i + 1 < argc) {
            g_record = argv[++i];
        } else if (!strcmp(argv[i], "--marker-file") && i + 1 < argc) {
            snprintf(g_marker_file, sizeof g_marker_file, "%s", argv[++i]);
        } else if (!strcmp(argv[i], "--verbose")) {
            g_verbose = true;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (g_port <= 0 || g_port > 65535) {
        fprintf(stderr, "cand: port out of range\n");
        return 2;
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);
    g_started_ms = now_ms();

    if (g_record) {
        g_record_fp = fopen(g_record, "a");
        if (!g_record_fp) {
            fprintf(stderr, "cand: --record %s: %s\n", g_record, strerror(errno));
            return 2;
        }
        setvbuf(g_record_fp, NULL, _IOLBF, 0);
        if (!g_marker_file[0]) snprintf(g_marker_file, sizeof g_marker_file, "%s", g_record);
        logf_("cand: recording frames and markers to %s\n", g_record);
    }

    if (replay) {
        if (serve) {
            /* Simulator mode: a captured dump served on the normal endpoints.
             * Pages and the QML client can be developed without a car, and the
             * raw/TX paths get an end-to-end test with real frame timing. */
            long long span = replay_max_stamp(replay);
            g_replay_offset = now_ms() > span ? now_ms() - span : 0;
            iface_arg = "none";
            logf_("cand: serving replay %s on 127.0.0.1:%d\n", replay, g_port);
        }
        if (!strcmp(mode, "campaign") && !serve) return campaign_report(replay);
        g_replaying = true;
        int rc = replay_file(replay);
        g_replaying = false;
        if (rc) return rc;
        if (!serve) {
            emit_mode(mode, at_ms, "replay");
            return 0;
        }
    }

    for (int i = 0; i < IFACES_MAX; i++) g_iface_fd[i] = -1;

    if (!strcmp(iface_arg, "auto")) {
        g_auto = true;
        open_slot0(g_auto_names[0]);
    } else {
        if (!parse_ifaces(iface_arg)) {
            logf_("cand: no interface requested, serving an empty bus map\n");
        }
        for (int i = 0; i < g_iface_n; i++) {
            iface_up(g_iface_name[i]);
            g_iface_fd[i] = can_open(g_iface_name[i]);
            if (g_iface_fd[i] < 0) {
                /* Keep serving: a dead bus must still answer /health so the
                 * page can say "no CAN" instead of hanging. */
                logf_("cand: continuing without %s\n", g_iface_name[i]);
            }
        }
    }

    /*
     * A 3-second systemd restart loop is never the right answer: a port that is
     * briefly busy (a previous copy still shutting down) is worth a few tries,
     * and a port that is *already served* by another cand means this process has
     * nothing to do - exiting 0 keeps Restart=on-failure from hammering it.  Only
     * a real, permanent error (EACCES after a SMACK mismatch) should fail.
     */
    int srv = -1;
    for (int attempt = 1; attempt <= 10; attempt++) {
        srv = http_listen(g_port);
        if (srv >= 0) break;
        if (g_bind_errno == EADDRINUSE) {
            if (attempt >= 3) {
                logf_("cand: 127.0.0.1:%d is already served by another cand; "
                      "exiting 0 (nothing to do)\n", g_port);
                return 0;
            }
        } else if (g_bind_errno != EMFILE && g_bind_errno != ENOMEM &&
                   g_bind_errno != EAGAIN) {
            logf_("cand: cannot listen on 127.0.0.1:%d: %s\n", g_port,
                  strerror(g_bind_errno));
            return 1;
        }
        struct timespec ts = { 1, 0 };
        nanosleep(&ts, NULL);
    }
    if (srv < 0) {
        logf_("cand: cannot listen on 127.0.0.1:%d after 10 attempts: %s\n",
              g_port, strerror(g_bind_errno));
        return 1;
    }

    char label[64];
    if (g_iface_n == 0) snprintf(label, sizeof label, "none");
    else snprintf(label, sizeof label, "%s", g_iface_name[0]);
    logf_("cand: listening on 127.0.0.1:%d, ifaces=%s, stale=%lld ms\n",
          g_port, label, g_stale_ms);
    if (g_tx_enabled) {
        logf_("cand: TX enabled via %s%s%s\n", tx_backend(),
              g_tx_any ? " (--tx-any: ANY id is accepted)" : " (whitelisted ids only)",
              g_tx_helper ? " (micom helper)" : " (raw AF_CAN write; bypasses the micom)");
    } else {
        logf_("cand: TX disabled (no --allow-tx)\n");
    }

    long long last_status = 0;
    while (!g_stop) {
        struct pollfd pfd[1 + IFACES_MAX];
        int nfds = 0;
        for (int i = 0; i < g_iface_n; i++) {
            if (g_iface_fd[i] < 0) continue;
            pfd[nfds].fd = g_iface_fd[i];
            pfd[nfds].events = POLLIN;
            pfd[nfds].revents = 0;
            nfds++;
        }
        pfd[nfds].fd = srv;
        pfd[nfds].events = POLLIN;
        pfd[nfds].revents = 0;
        nfds++;

        int ready = poll(pfd, (nfds_t)nfds, 200);
        if (ready < 0 && errno != EINTR) {
            logf_("cand: poll: %s\n", strerror(errno));
            break;
        }
        if (ready > 0) {
            for (int i = 0; i < nfds - 1; i++) {
                if (pfd[i].revents & POLLIN) {
                    int got = drain_iface(pfd[i].fd);
                    if (g_verbose && got) logf_("cand: %d frames\n", got);
                }
            }
            if (pfd[nfds - 1].revents & POLLIN) {
                int c = accept(srv, NULL, NULL);
                if (c >= 0) http_handle(c, label);
            }
        }

        long long now = now_ms();
        auto_tick(now);
        if (g_status_file && now - last_status >= 1000) {
            can_dec_snapshot(g_body, sizeof g_body, now, g_stale_ms, label);
            write_status_file(g_body);
            last_status = now;
        }
    }

    logf_("cand: stopping\n");
    if (g_record_fp) { fflush(g_record_fp); fclose(g_record_fp); g_record_fp = NULL; }
    for (int i = 0; i < g_iface_n; i++)
        if (g_iface_fd[i] >= 0) close(g_iface_fd[i]);
    close(srv);
    return 0;
}
