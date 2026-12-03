/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors */
/* SPDX-License-Identifier: AGPL-3.0-only */
/*
 * micom_tap — read-only sniffer for the micom UART (/dev/ttyS1).
 *
 * Why it exists (docs/34): the cluster/HUD guidance frames the head unit draws are
 * NOT on a CAN bus, they are written to the micom over the UART in two wire forms:
 *
 *   CAN frame     AA 04 00 0B <id hi> <id lo> 08 <d0..d7> <xor>
 *   text / lane   AA 04 03 <len(body)> <id hi> <id lo> <len> <msg…> 00 <xor>
 *
 * The shared mod can only relay a capture; the field meaning of 0x4CC/0x63E/0x640 is
 * not documented anywhere.  This tool turns a drive into that documentation: it
 * opens the port READ ONLY (it never writes a byte, so it cannot disturb the nav, the
 * cluster or the micom), decodes the two forms, verifies the checksum and logs one
 * line per frame.  Run it while the built-in navigation guides, then diff the log
 * against what the cluster showed.
 *
 * Usage:
 *   micom_tap [--tty PATH] [--log FILE] [--seconds N] [--limit N] [--raw] [--quiet]
 *   micom_tap --input FILE …        (replay a byte dump; used by the test)
 *
 * Defaults: --tty /dev/ttyS1, log to stdout, run until SIGINT/SIGTERM.
 */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define TAP_MAX_FRAME 512u

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) { (void)sig; g_stop = 1; }

static long long now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000LL + (long long)(ts.tv_nsec / 1000000LL);
}

static const char *frame_name(unsigned id)
{
    switch (id) {
      case 0x4CC: return "maneuver";
      case 0x63E: return "turn-distances";
      case 0x640: return "distance-bar";
      case 0x641: return "display-641";
      case 0x642: return "display-642";
      case 0x4E8: return "dest-eta";
      case 0x6E7: return "text";
      case 0x680: return "lane-680";
      case 0x681: return "lane-681";
      case 0x0C7: return "station-event";
      case 0x4ED: return "route-metadata";
      default: return "unknown";
    }
}

static unsigned char xor_of(const unsigned char *b, size_t n)
{
    unsigned char x = 0;
    for (size_t i = 0; i < n; i++) x ^= b[i];
    return x;
}

static void hex(char *dst, size_t cap, const unsigned char *b, size_t n)
{
    size_t off = 0;
    dst[0] = '\0';
    for (size_t i = 0; i < n && off + 3u < cap; i++)
        off += (size_t)snprintf(dst + off, cap - off, "%02x", b[i]);
}

int main(int argc, char **argv)
{
    const char *tty = "/dev/ttyS1";
    const char *log_path = NULL;
    const char *input = NULL;
    long seconds = 0;
    long limit = 0;
    int raw = 0;
    int quiet = 0;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--tty") && i + 1 < argc) tty = argv[++i];
        else if (!strcmp(argv[i], "--log") && i + 1 < argc) log_path = argv[++i];
        else if (!strcmp(argv[i], "--input") && i + 1 < argc) input = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atol(argv[++i]);
        else if (!strcmp(argv[i], "--limit") && i + 1 < argc) limit = atol(argv[++i]);
        else if (!strcmp(argv[i], "--raw")) raw = 1;
        else if (!strcmp(argv[i], "--quiet")) quiet = 1;
        else {
            fprintf(stderr,
                    "usage: micom_tap [--tty PATH] [--log FILE] [--seconds N] [--limit N]"
                    " [--raw] [--quiet] [--input FILE]\n");
            return 2;
        }
    }

    FILE *out = stdout;
    if (log_path != NULL) {
        out = fopen(log_path, "a");
        if (out == NULL) {
            fprintf(stderr, "micom_tap: cannot open %s: %s\n", log_path, strerror(errno));
            return 1;
        }
    }

    int fd = -1;
    if (input != NULL) {
        fd = open(input, O_RDONLY);
    } else {
        /* O_RDONLY on purpose: this tool must never be able to write to the port. */
        fd = open(tty, O_RDONLY | O_NOCTTY);
    }
    if (fd < 0) {
        fprintf(stderr, "micom_tap: cannot open %s: %s\n", input ? input : tty, strerror(errno));
        if (out != stdout) fclose(out);
        return 1;
    }

    if (input == NULL) {
        struct termios tio;
        if (tcgetattr(fd, &tio) == 0) {
            /* The head unit hands the micom raw bytes; the tty defaults would mangle
             * 0x0a (opost/onlcr), which is exactly what the shared mod warns about. */
            tio.c_oflag &= (tcflag_t)~OPOST;
            tio.c_iflag &= (tcflag_t)~(ICRNL | INLCR | IXON | IXOFF);
            tio.c_lflag &= (tcflag_t)~(ICANON | ECHO);
            tio.c_cc[VMIN] = 1;
            tio.c_cc[VTIME] = 0;
            (void)tcsetattr(fd, TCSANOW, &tio);
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    (void)sigaction(SIGINT, &sa, NULL);
    (void)sigaction(SIGTERM, &sa, NULL);

    unsigned char buf[TAP_MAX_FRAME * 4u];
    size_t have = 0;
    long frames = 0;
    const long long started = now_ms();
    long long deadline = seconds > 0 ? started + seconds * 1000LL : 0;

    fprintf(out, "# micom_tap start source=%s t=%lld\n", input ? input : tty, started);

    while (!g_stop) {
        if (deadline != 0 && now_ms() >= deadline) break;
        if (limit > 0 && frames >= limit) break;

        ssize_t n = read(fd, buf + have, sizeof buf - have);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) {
                const struct timespec pause = {0, 20000000L};
                (void)nanosleep(&pause, NULL);
                continue;
            }
            fprintf(stderr, "micom_tap: read failed: %s\n", strerror(errno));
            break;
        }
        if (n == 0) break;          /* --input reached EOF */
        have += (size_t)n;

        /* Parse what is complete; keep a partial tail for the next read. */
        size_t off = 0;
        while (have - off >= 4u) {
            if (buf[off] != 0xAAu) { off++; continue; }
            const unsigned char form = buf[off + 1u];
            size_t need = 0;
            if (buf[off + 2u] == 0x00u && buf[off + 3u] == 0x0Bu) {
                need = 16u;             /* CAN frame: AA 04 00 0B id id 08 d0..d7 xor */
                if (have - off < need) break;
                /* proto byte at [1] must be 0x04 for both forms */
                if (form != 0x04u) { off++; continue; }
            } else if (form == 0x04u && buf[off + 2u] == 0x03u) {
                if (have - off < 5u) break;
                const size_t body = buf[off + 3u];
                need = 4u + body + 1u;  /* AA 04 03 <len> + body + xor */
                if (body == 0u || need > sizeof buf) { off++; continue; }
                if (have - off < need) break;
            } else {
                off++;
                continue;
            }

            const unsigned char *f = buf + off;
            const unsigned char want = f[need - 1u];
            const unsigned char got = xor_of(f, need - 1u);
            const unsigned id = (unsigned)((f[4] << 8) | f[5]);
            char payload[3u * 256u];
            if (got != want) {
                hex(payload, sizeof payload, f, need);
                fprintf(out, "%8lld BAD-XOR id=0x%03X len=%zu raw=%s\n",
                        now_ms() - started, id, need, payload);
                off += need;
                continue;
            }
            if (f[2] == 0x00u && f[3] == 0x0Bu) {
                hex(payload, sizeof payload, f + 7u, 8u);
                fprintf(out, "%8lld CAN  id=0x%03X %-14s %s\n", now_ms() - started, id,
                        frame_name(id), payload);
            } else {
                const size_t msg_len = f[6];
                hex(payload, sizeof payload, f + 7u, msg_len < sizeof payload / 3u ? msg_len : 0u);
                fprintf(out, "%8lld TEXT id=0x%03X %-14s %s\n", now_ms() - started, id,
                        frame_name(id), payload);
            }
            frames++;
            off += need;
            /* A single read() can carry many frames: honour --limit here too. */
            if (limit > 0 && frames >= limit) break;
        }
        if (off != 0u) {
            memmove(buf, buf + off, have - off);
            have -= off;
        }
        if (have == sizeof buf) have = 0;   /* garbage flood: drop it */
        if (raw && input == NULL) {
            fflush(out);
        }
        if (!quiet) fflush(out);
    }

    fprintf(out, "# micom_tap done frames=%ld elapsed_ms=%lld\n", frames, now_ms() - started);
    if (out != stdout) fclose(out); else fflush(out);
    close(fd);
    return 0;
}
