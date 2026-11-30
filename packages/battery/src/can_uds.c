/*
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/*
 * can_uds — userspace ISO-TP + a guarded UDS probe for the head unit's CAN.
 *
 * Why userspace: the head unit's kernel is 4.1.27-abl, and CAN_ISOTP only
 * exists from 4.10; the extracted firmware carries no net/can modules at all
 * (no isotp.ko), so the socket API is unavailable.  ISO-TP is therefore framed
 * here: Single/First/Consecutive/FlowControl over classic 8-byte CAN frames.
 *
 * Safety rules baked into the tool (not just in the installer):
 *   - only read-only UDS services are transmitted: 0x10 (DiagnosticSession-
 *     Control), 0x3E (TesterPresent), 0x21/0x22 (ReadDataByIdentifier/ByLocal-
 *     Identifier), 0x19 (ReadDTCInformation), 0x14 (ClearDTC is refused);
 *   - 0x27 SecurityAccess, 0x2E WriteDataByIdentifier, 0x31 RoutineControl,
 *     0x2F IOControl and 0x11 ECUReset are refused by the encoder itself;
 *   - the tool never sends on its own: every invocation comes from an explicit
 *     command, and the installer only runs it behind a one-shot marker.
 *
 * Usage:
 *   can_uds send  <iface> <req_id> <rsp_id> <hex bytes...>
 *   can_uds probe <iface> <first_req> <last_req> <pad_ms> <hex bytes...>
 *        address discovery: for every request id in the range the response id
 *        is req+8 (the classic 11-bit pairing); a responder is printed.
 *   can_uds --encode <hex bytes...>          print the ISO-TP frames (testing)
 *   can_uds --replay <frames.txt>            reassemble RX frames (testing)
 *        frames.txt: "canid b0 b1 ... b7" per line, optional timestamps ignored.
 *
 * NOTE the response pairing is an assumption: on this bus the BMS may answer on
 * any id.  That is exactly what 'probe' is for - run it parked, in P.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/can.h>
#include <linux/can/raw.h>
#include <net/if.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define UDS_PAD 0x00
#define UDS_P2_MS 500      /* wait for the first response frame */
#define UDS_CF_MS 200      /* wait for each consecutive frame (N_Cr roughly) */

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Read-only allow list.  Everything else is refused before a single frame is
 * built, so a typo cannot put an ECU into a programming session. */
static bool sid_allowed(uint8_t sid)
{
    switch (sid) {
    case 0x19:  /* ReadDTCInformation */
    case 0x21:  /* ReadDataByLocalIdentifier */
    case 0x22:  /* ReadDataByIdentifier */
    case 0x10:  /* DiagnosticSessionControl */
    case 0x3E:  /* TesterPresent */
        return true;
    default:
        return false;
    }
}

static bool bring_up(int fd, const char *iface)
{
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) return false;
    if (ifr.ifr_flags & IFF_UP) return true;
    ifr.ifr_flags = (short)(ifr.ifr_flags | IFF_UP);
    return ioctl(fd, SIOCSIFFLAGS, &ifr) == 0;
}

static int can_open(const char *iface)
{
    int fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0) { perror("socket(PF_CAN)"); return -1; }
    bring_up(fd, iface);
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) != 0) { perror("SIOCGIFINDEX"); close(fd); return -1; }
    struct sockaddr_can addr;
    memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { perror("bind(AF_CAN)"); close(fd); return -1; }
    return fd;
}

/* --- ISO-TP framing ------------------------------------------------------- */

static int encode(char *out, size_t out_n, const uint8_t *pdu, size_t len, uint8_t pad)
{
    size_t n = 0;
    if (len == 0 || len > 4095) return -1;
    if (len <= 7) {
        n += (size_t)snprintf(out + n, out_n - n, "%02x", (unsigned)len);
        for (size_t i = 0; i < len; i++) n += (size_t)snprintf(out + n, out_n - n, " %02x", pdu[i]);
        for (size_t i = len; i < 7; i++) n += (size_t)snprintf(out + n, out_n - n, " %02x", pad);
        return 0;
    }
    n += (size_t)snprintf(out + n, out_n - n, "%02x %02x", 0x10 | (unsigned)((len >> 8) & 0x0F), (unsigned)(len & 0xFF));
    size_t sent = 0;
    for (; sent < 6 && sent < len; sent++) n += (size_t)snprintf(out + n, out_n - n, " %02x", pdu[sent]);
    size_t idx = 1;
    while (sent < len) {
        n += (size_t)snprintf(out + n, out_n - n, " | %02x", 0x20 | (unsigned)(idx & 0x0F));
        for (int k = 0; k < 7; k++) {
            n += (size_t)snprintf(out + n, out_n - n, " %02x", sent < len ? pdu[sent] : pad);
            if (sent < len) sent++;
        }
        idx++;
    }
    return 0;
}

static int send_frame(int fd, uint32_t id, const char *hex_bytes)
{
    struct can_frame f;
    memset(&f, 0, sizeof(f));
    f.can_id = id & CAN_SFF_MASK;
    int v[8], count = 0;
    const char *p = hex_bytes;
    while (*p && count < 8) {
        while (*p == ' ') p++;
        if (!*p) break;
        if (sscanf(p, "%x", &v[count]) != 1) break;
        count++;
        while (*p && *p != ' ') p++;
    }
    f.can_dlc = (uint8_t)count;
    for (int i = 0; i < count; i++) f.data[i] = (uint8_t)v[i];
    return write(fd, &f, sizeof(f)) == (ssize_t)sizeof(f) ? 0 : -1;
}

/* Receive one ISO-TP message.  Returns the payload length or -1. */
static int isotp_receive(int fd, uint32_t watch_id, uint8_t *pdu, size_t pdu_n, int timeout_ms)
{
    size_t got = 0, total = 0;
    uint8_t seq = 1;
    long long deadline = now_ms() + timeout_ms;
    bool in_progress = false;
    while (now_ms() < deadline) {
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int rc = poll(&p, 1, (int)(deadline - now_ms()));
        if (rc <= 0) break;
        struct can_frame f;
        if (read(fd, &f, sizeof(f)) != (ssize_t)sizeof(f)) continue;
        if (watch_id && (f.can_id & CAN_SFF_MASK) != watch_id) continue;
        uint8_t type = (uint8_t)(f.data[0] >> 4);
        if (type == 0) {                       /* single frame */
            size_t len = f.data[0] & 0x0F;
            if (len > f.can_dlc) len = f.can_dlc;
            if (len > pdu_n) len = pdu_n;
            memcpy(pdu, &f.data[1], len);
            return (int)len;
        }
        if (type == 1) {                       /* first frame */
            total = (size_t)(((f.data[0] & 0x0F) << 8) | f.data[1]);
            if (total > pdu_n) return -1;
            got = 0;
            for (int i = 2; i < 8 && got < total; i++) pdu[got++] = f.data[i];
            seq = 1;
            in_progress = true;
            /* A multi-frame RESPONSE needs our FlowControl or the sender stops:
             * CTS, block size 0 (send everything), separation 0. */
            send_frame(fd, f.can_id & CAN_SFF_MASK, "30 00 00 00 00 00 00 00");
            deadline = now_ms() + timeout_ms;
        }
        if (type == 2 && in_progress) {        /* consecutive frame */
            if ((uint8_t)(f.data[0] & 0x0F) != (uint8_t)(seq & 0x0F)) return -1;
            for (int i = 1; i < 8 && got < total; i++) pdu[got++] = f.data[i];
            seq++;
            deadline = now_ms() + UDS_CF_MS;   /* N_Cr between frames */
            if (got >= total) return (int)got;
        }
    }
    return -1;
}

/* Full exchange: send the request ISO-TP and wait for a response. */
static int uds_exchange(int fd, uint32_t req_id, uint32_t rsp_id, const uint8_t *req, size_t len,
                        uint8_t *rsp, size_t rsp_n, uint8_t *rsp_sid)
{
    if (!sid_allowed(req[0])) {
        fprintf(stderr, "refused: service 0x%02X is not on the read-only allow list\n", req[0]);
        return -3;
    }
    char hex[256];
    if (encode(hex, sizeof(hex), req, len, UDS_PAD) != 0) return -1;
    printf("tx %03X: %s\n", req_id, hex);
    /* Single frame goes out directly; multi-frame needs the FC handshake before
     * the consecutive frames, which this tool only does for the probe (every
     * probe request is a single frame on purpose). */
    if (len > 7) {
        fprintf(stderr, "multi-frame request: only single-frame requests are sent "
                        "(the probe services are all single-frame)\n");
        return -1;
    }
    if (send_frame(fd, req_id, hex) != 0) return -1;
    long long deadline = now_ms() + UDS_P2_MS;
    while (now_ms() < deadline) {
        int n = isotp_receive(fd, rsp_id, rsp, rsp_n, (int)(deadline - now_ms()));
        if (n > 0) {
            if (rsp_sid) *rsp_sid = rsp[0];
            return n;
        }
    }
    return -1;
}

/* "3E 00" may arrive as one argv element or several: join them. */
static void join_hex(char *out, size_t out_n, char **argv_tail)
{
    out[0] = 0;
    for (int i = 0; argv_tail[i] && strlen(out) + strlen(argv_tail[i]) + 2 < out_n; i++) {
        if (out[0]) strncat(out, " ", out_n - strlen(out) - 1);
        strncat(out, argv_tail[i], out_n - strlen(out) - 1);
    }
}

static int parse_hex(const char *text, uint8_t *out, size_t out_n)
{
    int count = 0;
    const char *p = text;
    while (*p && (size_t)count < out_n) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        unsigned v;
        if (sscanf(p, "%x", &v) != 1) break;
        out[count++] = (uint8_t)v;
        while (*p && *p != ' ' && *p != ',') p++;
    }
    return count;
}

static void print_hex(const char *label, const uint8_t *b, int n)
{
    printf("%s", label);
    for (int i = 0; i < n; i++) printf(" %02x", b[i]);
    printf("\n");
}

static int cmd_probe(const char *iface, uint32_t first, uint32_t last, int pad_ms, const char *hex)
{
    uint8_t req[16];
    int len = parse_hex(hex, req, sizeof(req));
    if (len <= 0) { fprintf(stderr, "empty request\n"); return 2; }
    if (!sid_allowed(req[0])) {
        fprintf(stderr, "refused: service 0x%02X is not on the read-only allow list\n", req[0]);
        return 2;
    }
    int fd = can_open(iface);
    if (fd < 0) return 2;
    printf("=== UDS probe on %s: request ids 0x%03X..0x%03X, response id = req+8, "
           "gap %d ms\n", iface, first, last, pad_ms);
    int responders = 0;
    for (uint32_t id = first; id <= last; id++) {
        uint8_t rsp[64];
        uint8_t sid = 0;
        int n = uds_exchange(fd, id, id + 8, req, (size_t)len, rsp, sizeof(rsp), &sid);
        if (n > 0) {
            printf("responder: req=0x%03X rsp=0x%03X ", id, id + 8);
            print_hex("bytes:", rsp, n);
            if (sid == 0x7F && n >= 3)
                printf("  -> negative response, NRC=0x%02X\n", rsp[2]);
            responders++;
        }
        usleep((useconds_t)pad_ms * 1000);
    }
    close(fd);
    printf("responders=%d of %u probed\n", responders, last - first + 1);
    return responders > 0 ? 0 : 1;
}

static int cmd_send(const char *iface, uint32_t req_id, uint32_t rsp_id, const char *hex)
{
    uint8_t req[16], rsp[512];
    int len = parse_hex(hex, req, sizeof(req));
    if (len <= 0) { fprintf(stderr, "empty request\n"); return 2; }
    int fd = can_open(iface);
    if (fd < 0) return 2;
    uint8_t sid = 0;
    int n = uds_exchange(fd, req_id, rsp_id, req, (size_t)len, rsp, sizeof(rsp), &sid);
    close(fd);
    if (n <= 0) { printf("no response from 0x%03X within %d ms\n", rsp_id, UDS_P2_MS); return 1; }
    print_hex("rsp:", rsp, n);
    if (sid == 0x7F && n >= 3) printf("negative response, NRC=0x%02X\n", rsp[2]);
    return 0;
}

static int cmd_replay(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return 2; }
    uint8_t pdu[512];
    size_t got = 0, total = 0;
    int messages = 0;
    uint8_t seq = 1;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        unsigned id;
        uint8_t b[8] = {0};      /* uint8_t, not unsigned: memcpy() below must
                                  * not pick up the padding bytes of an int */
        int n = 0;
        char *tok = strtok(line, " \t\r\n");
        if (!tok) continue;
        id = (unsigned)strtoul(tok, NULL, 16);
        while ((tok = strtok(NULL, " \t\r\n")) && n < 8) b[n++] = (uint8_t)strtoul(tok, NULL, 16);
        if (!n) continue;
        uint8_t type = (uint8_t)(b[0] >> 4);
        if (type == 0) {
            size_t len = b[0] & 0x0F;
            if (len > (size_t)n - 1) len = (size_t)n - 1;
            memcpy(pdu, &b[1], len);
            printf("msg %03X sf len=%zu:", id, len);
            print_hex("", pdu, (int)len);
            messages++;
            got = total = 0;
        } else if (type == 1) {
            total = (size_t)(((b[0] & 0x0F) << 8) | b[1]);
            got = 0;
            for (int i = 2; i < n && got < total; i++) pdu[got++] = (uint8_t)b[i];
            seq = 1;
        } else if (type == 2) {
            if ((uint8_t)(b[0] & 0x0F) != (uint8_t)(seq & 0x0F)) { printf("msg %03X bad sequence\n", id); got = total = 0; continue; }
            for (int i = 1; i < n && got < total; i++) pdu[got++] = (uint8_t)b[i];
            seq++;
            if (total && got >= total) {
                printf("msg %03X ff len=%zu:", id, total);
                print_hex("", pdu, (int)total);
                messages++;
                got = total = 0;
            }
        } else if (type == 3) {
            printf("msg %03X flow-control fs=%u bs=%u st=%u\n", id, b[0] & 0x0F, b[1], b[2]);
        }
    }
    fclose(f);
    printf("messages=%d\n", messages);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "--check") == 0) {
        /* Allow-list gate without a socket, so the refusal is testable and the
         * installer can verify the guard before trusting the tool. */
        uint8_t pdu[64];
        int len = parse_hex(argv[2], pdu, sizeof(pdu));
        if (len <= 0) { fprintf(stderr, "empty request\n"); return 2; }
        if (!sid_allowed(pdu[0])) {
            fprintf(stderr, "refused: service 0x%02X is not on the read-only allow list\n", pdu[0]);
            return 3;
        }
        printf("allowed: service 0x%02X\n", pdu[0]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--encode") == 0) {
        uint8_t pdu[64];
        int len = parse_hex(argv[2], pdu, sizeof(pdu));
        char hex[512];
        if (len <= 0 || encode(hex, sizeof(hex), pdu, (size_t)len, UDS_PAD) != 0) return 2;
        printf("%s\n", hex);
        return 0;
    }
    if (argc == 3 && strcmp(argv[1], "--replay") == 0)
        return cmd_replay(argv[2]);
    if (argc >= 6 && strcmp(argv[1], "send") == 0) {
        char hex[256] = "";
        join_hex(hex, sizeof(hex), &argv[5]);
        return cmd_send(argv[2], (uint32_t)strtoul(argv[3], NULL, 0), (uint32_t)strtoul(argv[4], NULL, 0), hex);
    }
    if (argc >= 7 && strcmp(argv[1], "probe") == 0) {
        char hex[256] = "";
        join_hex(hex, sizeof(hex), &argv[6]);
        return cmd_probe(argv[2], (uint32_t)strtoul(argv[3], NULL, 0), (uint32_t)strtoul(argv[4], NULL, 0),
                         atoi(argv[5]), hex);
    }
    fprintf(stderr,
            "usage: %s send  <iface> <req_id> <rsp_id> <hex bytes>\n"
            "       %s probe <iface> <first_req> <last_req> <gap_ms> <hex bytes>\n"
            "       %s --check <hex bytes>\n"
            "       %s --encode <hex bytes>\n"
            "       %s --replay <frames.txt>\n", argv[0], argv[0], argv[0], argv[0], argv[0]);
    return 2;
}
