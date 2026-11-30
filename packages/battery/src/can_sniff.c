/*
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/*
 * can_sniff — passive I-CAN aggregator for the head unit.
 *
 * Why: the battery daemon decodes four I-CAN frames (0x2FC SoC/min-temp,
 * 0x326 charge connector, 0x25D BMS_04 conditioning, 0x036 gear) because those
 * are the ones we know by name.  Whether the pack BMS actually publishes more
 * (cell voltages, cell temperatures, SoH) is unknown, and there is no
 * candump/cansend on the unit to look.  This tool answers exactly that
 * question: it LISTENS only, aggregates per CAN id, and writes a report the
 * owner can read off the stick.
 *
 * Safety: the socket is opened raw with no filters and nothing is ever
 * transmitted.  The only state change is bringing the interface up when the
 * bus is asleep (a down can0 yields no frames at all, which is what the unit
 * looks like when the vehicle is off).
 *
 * Usage:
 *   can_sniff <iface> <seconds> <out.txt>   live capture (bounded, passive)
 *   can_sniff --replay <frames.txt> <out.txt>
 *        frames.txt: one frame per line, "id b0 b1 ... b7" (2-8 bytes,
 *        optional 0x prefix, '#' starts a comment).  Same aggregation, so the
 *        report format is testable on the host without a CAN device.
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

#define MAX_IDS 512

typedef struct {
    bool used;
    bool ext;
    uint32_t id;
    unsigned long count;
    uint8_t dlc;
    uint8_t first[8];
    uint8_t last[8];
    uint8_t change_mask;
    long long first_ms;
    long long last_ms;
    long long gap_min;
    long long gap_max;
    long long gap_sum;
    unsigned long gaps;
} id_stat;

static id_stat g_stats[MAX_IDS];
static unsigned long g_frames;
static unsigned long g_dropped;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The frames this project already understands.  Everything else is "unknown",
 * which is the interesting part of the report. */
static const char *known_name(uint32_t id)
{
    switch (id) {
    case 0x036: return "gear (VCU)";
    case 0x152: return "temperature (M-CAN)";
    case 0x25D: return "BMS_04 conditioning";
    case 0x2AD: return "precondition state (M-CAN)";
    case 0x2AE: return "utility (M-CAN)";
    case 0x2FC: return "SoC + min temp";
    case 0x326: return "charge connector";
    case 0x38:  return "READY (M-CAN)";
    case 0x3AA: return "charge door (M-CAN)";
    default: return NULL;
    }
}

static void account(uint32_t id, bool ext, uint8_t dlc, const uint8_t *data, long long t)
{
    id_stat *s = NULL;
    int free_slot = -1;
    for (int i = 0; i < MAX_IDS; i++) {
        if (g_stats[i].used && g_stats[i].id == id && g_stats[i].ext == ext) {
            s = &g_stats[i];
            break;
        }
        if (!g_stats[i].used && free_slot < 0)
            free_slot = i;
    }
    if (!s) {
        if (free_slot < 0) {          /* more ids than the table holds */
            g_dropped++;
            return;
        }
        s = &g_stats[free_slot];
        memset(s, 0, sizeof(*s));
        s->used = true;
        s->id = id;
        s->ext = ext;
        s->first_ms = t;
        s->gap_min = -1;
        if (dlc > 8) dlc = 8;
        s->dlc = dlc;
        memcpy(s->first, data, dlc);
    }
    if (dlc > 8) dlc = 8;
    /* Only a repeat frame can show a change: comparing the first frame against
     * the zero-filled last[] marked every non-zero byte as "changed". */
    if (s->count > 0) {
        for (uint8_t i = 0; i < dlc; i++) {
            if (i < s->dlc && s->last[i] != data[i])
                s->change_mask |= (uint8_t)(1u << i);
        }
        long long gap = t - s->last_ms;
        if (gap < 0) gap = 0;
        if (s->gap_min < 0 || gap < s->gap_min) s->gap_min = gap;
        if (gap > s->gap_max) s->gap_max = gap;
        s->gap_sum += gap;
        s->gaps++;
    }
    if (dlc > s->dlc) s->dlc = dlc;
    memcpy(s->last, data, dlc);
    s->last_ms = t;
    s->count++;
    g_frames++;
}

static int cmp_count(const void *a, const void *b)
{
    const id_stat *x = a, *y = b;
    if (!x->used || !y->used) return (int)x->used - (int)y->used;
    if (x->count != y->count) return x->count < y->count ? 1 : -1;
    return x->id < y->id ? -1 : (x->id > y->id);
}

static void write_report(FILE *o, const char *source, long seconds)
{
    int ids = 0, unknown = 0;
    for (int i = 0; i < MAX_IDS; i++) {
        if (!g_stats[i].used) continue;
        ids++;
        if (!known_name(g_stats[i].id)) unknown++;
    }
    qsort(g_stats, MAX_IDS, sizeof(g_stats[0]), cmp_count);
    fprintf(o, "=== SCOURGE CAN probe: %s (%ld s, %lu frames, %d ids, %d unknown)",
            source, seconds, g_frames, ids, unknown);
    if (g_dropped) fprintf(o, " dropped_ids=%lu", g_dropped);
    fprintf(o, "\n");
    fprintf(o, "id        ext count      dlc gap_ms(min/avg/max)     changed  last\n");
    for (int i = 0; i < MAX_IDS; i++) {
        id_stat *s = &g_stats[i];
        if (!s->used) continue;
        long long avg = s->gaps ? s->gap_sum / (long long)s->gaps : -1;
        const char *name = known_name(s->id);
        /* One token per value: the report is read by eye AND parsed by the host
         * test, so no padded fields that split() would break apart. */
        char gaps[64];
        snprintf(gaps, sizeof(gaps), "%lld/%lld/%lld", s->gap_min, avg, s->gap_max);
        fprintf(o, "0x%03X  %3u %8lu %3u %s  %02x  ",
                s->id, s->ext ? 1u : 0u, s->count, s->dlc, gaps, s->change_mask);
        for (int b = 0; b < s->dlc; b++) fprintf(o, "%02x ", s->last[b]);
        fprintf(o, "%s\n", name ? name : "UNKNOWN");
    }
    if (!g_frames) {
        fprintf(o, "no frames seen: the bus is asleep (can0 down, vehicle off) or the\n"
                   "interface name is wrong\n");
    }
}

static int parse_hex_bytes(char *line, uint32_t *id, bool *ext, uint8_t *dlc, uint8_t *data)
{
    char *save = NULL;
    char *tok = strtok_r(line, " \t\r\n", &save);
    if (!tok) return -1;
    *id = (uint32_t)strtoul(tok, NULL, 16);
    *ext = *id > 0x7FF;
    int n = 0;
    while ((tok = strtok_r(NULL, " \t\r\n", &save)) && n < 8) {
        data[n++] = (uint8_t)strtoul(tok, NULL, 16);
    }
    *dlc = (uint8_t)n;
    return 0;
}

static int replay(const char *path, FILE *out)
{
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); return 2; }
    char line[256];
    long long t = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n') continue;
        uint32_t id; bool ext; uint8_t dlc, data[8] = {0};
        char copy[256];
        snprintf(copy, sizeof(copy), "%s", line);
        if (parse_hex_bytes(copy, &id, &ext, &dlc, data) != 0) continue;
        account(id, ext, dlc, data, t);
        t += 1;
    }
    fclose(f);
    write_report(out, path, 0);
    return 0;
}

static int bring_up(int fd, const char *iface)
{
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
    if (ioctl(fd, SIOCGIFFLAGS, &ifr) != 0) return -1;
    if (ifr.ifr_flags & IFF_UP) return 0;
    ifr.ifr_flags = (short)(ifr.ifr_flags | IFF_UP);
    if (ioctl(fd, SIOCSIFFLAGS, &ifr) != 0) return -1;
    return 1;                       /* changed: report it */
}

static int live(const char *iface, long seconds, FILE *out)
{
    int fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
    if (fd < 0) { perror("socket(PF_CAN)"); return 2; }
    /* A CAN interface refuses IFF_UP when no bitrate was ever set (EINVAL) and
     * then still delivers the frames the vendor's configuration left running -
     * so this is a note for the report, not a fatal error and not stderr noise. */
    int up = bring_up(fd, iface);
    int up_errno = up < 0 ? errno : 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", iface);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) != 0) {
        perror("SIOCGIFINDEX");
        close(fd);
        return 2;
    }
    struct sockaddr_can addr;
    memset(&addr, 0, sizeof(addr));
    addr.can_family = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind(AF_CAN)");
        close(fd);
        return 2;
    }
    long long deadline = now_ms() + seconds * 1000;
    struct can_frame frame;
    while (now_ms() < deadline) {
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int rc = poll(&p, 1, 500);
        if (rc < 0) { if (errno == EINTR) continue; break; }
        if (rc == 0) continue;
        ssize_t n = read(fd, &frame, sizeof(frame));
        if (n != (ssize_t)sizeof(frame)) continue;
        account(frame.can_id & (frame.can_id & CAN_EFF_FLAG ? CAN_EFF_MASK : CAN_SFF_MASK),
                (frame.can_id & CAN_EFF_FLAG) != 0, frame.can_dlc, frame.data, now_ms());
    }
    close(fd);
    char label[128];
    if (up < 0)
        snprintf(label, sizeof(label), "%s link=up-request-failed (%s)", iface, strerror(up_errno));
    else
        snprintf(label, sizeof(label), "%s link=%s", iface, up == 1 ? "brought up" : "already up");
    write_report(out, label, seconds);
    return 0;
}

/* --- report diff: what changed between two captures ----------------------- */

/* The intended flow for identifying an unknown id: capture a baseline, do ONE
 * thing in the car (close the door, switch the AC on, put it in D), capture
 * again, then diff.  Only the ids that reacted are printed, so the answer for
 * one action is a couple of lines instead of two full reports to eyeball. */
#define DIFF_MAX 512

typedef struct {
    uint32_t id;
    unsigned long count;
    unsigned dlc;
    unsigned avg_ms;
    uint8_t data[8];
} rep_row;

static int load_report(const char *path, rep_row *rows, int max)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    int n = 0;
    while (fgets(line, sizeof(line), f) && n < max) {
        if (line[0] != '0') continue;              /* id rows start with 0x */
        char *save = NULL;
        char *tok = strtok_r(line, " \t\r\n", &save);
        if (!tok || strncmp(tok, "0x", 2) != 0) continue;
        rep_row r;
        memset(&r, 0, sizeof(r));
        r.id = (uint32_t)strtoul(tok + 2, NULL, 16);
        char *ext = strtok_r(NULL, " \t\r\n", &save);
        char *cnt = strtok_r(NULL, " \t\r\n", &save);
        char *dlc = strtok_r(NULL, " \t\r\n", &save);
        char *gaps = strtok_r(NULL, " \t\r\n", &save);
        char *mask = strtok_r(NULL, " \t\r\n", &save);
        if (!ext || !cnt || !dlc || !gaps || !mask) continue;
        r.count = strtoul(cnt, NULL, 10);
        r.dlc = (unsigned)strtoul(dlc, NULL, 10);
        if (r.dlc > 8) r.dlc = 8;
        const char *slash = strchr(gaps, '/');
        if (slash) r.avg_ms = (unsigned)strtoul(slash + 1, NULL, 10);
        for (unsigned b = 0; b < r.dlc; b++) {
            char *byte = strtok_r(NULL, " \t\r\n", &save);
            if (!byte) break;
            r.data[b] = (uint8_t)strtoul(byte, NULL, 16);
        }
        rows[n++] = r;
    }
    fclose(f);
    return n;
}

static int cmd_diff(const char *base_path, const char *new_path)
{
    static rep_row base[DIFF_MAX], fresh[DIFF_MAX];
    int nb = load_report(base_path, base, DIFF_MAX);
    int nf = load_report(new_path, fresh, DIFF_MAX);
    if (nb < 0) { perror(base_path); return 2; }
    if (nf < 0) { perror(new_path); return 2; }
    printf("=== CAN diff\nbaseline %s: %d ids\nnew      %s: %d ids\n",
           base_path, nb, new_path, nf);
    int changed = 0;
    for (int i = 0; i < nf; i++) {
        rep_row *f = &fresh[i];
        rep_row *b = NULL;
        for (int j = 0; j < nb; j++)
            if (base[j].id == f->id) { b = &base[j]; break; }
        if (!b) {
            printf("NEW   0x%03X  %lu frames  last:", f->id, f->count);
            for (unsigned k = 0; k < f->dlc; k++) printf(" %02x", f->data[k]);
            printf("\n");
            changed++;
            continue;
        }
        unsigned changed_bytes[8];
        int nbytes = 0;
        for (unsigned k = 0; k < f->dlc; k++)
            if (k >= b->dlc || f->data[k] != b->data[k]) changed_bytes[nbytes++] = k;
        long rate = 0;
        if (b->avg_ms && f->avg_ms)
            rate = ((long)f->avg_ms - (long)b->avg_ms) * 100 / (long)b->avg_ms;
        bool rate_moved = rate >= 20 || rate <= -20;
        if (nbytes || rate_moved) {
            printf("0x%03X  ", f->id);
            if (rate_moved) printf("period %u->%u ms (%+ld%%)  ", b->avg_ms, f->avg_ms, rate);
            if (nbytes) {
                printf("bytes");
                for (int k = 0; k < nbytes; k++) printf(" %u", changed_bytes[k]);
                printf("  ");
                for (unsigned k = 0; k < b->dlc; k++) printf("%02x ", b->data[k]);
                printf("-> ");
                for (unsigned k = 0; k < f->dlc; k++) printf("%02x ", f->data[k]);
            }
            printf("\n");
            changed++;
        }
    }
    for (int j = 0; j < nb; j++) {
        bool found = false;
        for (int i = 0; i < nf; i++)
            if (fresh[i].id == base[j].id) { found = true; break; }
        if (!found) {
            printf("GONE  0x%03X  was %lu frames in the baseline\n", base[j].id, base[j].count);
            changed++;
        }
    }
    if (!changed) printf("no change: same ids, same payloads, same periods\n");
    printf("changed_ids=%d\n", changed);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--diff") == 0)
        return cmd_diff(argv[2], argv[3]);
    if (argc == 4 && strcmp(argv[1], "--replay") == 0) {
        FILE *out = fopen(argv[3], "w");
        if (!out) { perror(argv[3]); return 2; }
        int rc = replay(argv[2], out);
        fclose(out);
        return rc;
    }
    if (argc != 4) {
        fprintf(stderr, "usage: %s <iface> <seconds> <out.txt>\n"
                        "       %s --replay <frames.txt> <out.txt>\n"
                        "       %s --diff <baseline.txt> <new.txt>\n", argv[0], argv[0], argv[0]);
        return 2;
    }
    long seconds = strtol(argv[2], NULL, 10);
    if (seconds <= 0 || seconds > 600) {
        fprintf(stderr, "seconds out of range (1..600)\n");
        return 2;
    }
    FILE *out = fopen(argv[3], "w");
    if (!out) { perror(argv[3]); return 2; }
    int rc = live(argv[1], seconds, out);
    fclose(out);
    return rc;
}
