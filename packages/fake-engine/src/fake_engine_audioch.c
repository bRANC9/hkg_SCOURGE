/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Derived from NDG's ndg_audioch (cohaolain/ndg), GPL-3.0-or-later, with
 * attribution kept in the original comment below.
 */
/* ndg_audioch -> bin/AppTestAgent: N Sound's audio overlay switch (the maintainer approved late, dev/AGENTS.md).
 *
 * WHAT: opens / closes ONE MICOM audio mixing (overlay) channel, the way the navigation voice gets over the radio:
 *   D-Bus system bus, dest com.lge.car.micom, object /com/lge/car/micom, interface com.lge.car.micom.audio,
 *   method SetAudioMixingCHChange(ay), payload [channel, 1] = connect, [channel, 0] = disconnect (fire-and-forget, wire 0x112).
 *   Layout decoded from the AudioManager routing plugin (libPluginRoutingInterfaceDbus.so, CAmRoutingSenderDbus::asyncConnect
 *   0x115fc0: sources >= 0x100 -> SetAudioMixingCHChange [id & 0xFF, 1]; asyncDisconnect 0x117030 -> [id & 0xFF, 0]) and the
 *   source table in libPluginControlInterface.so (0x1128d0): Navi = 0x101 -> channel 0x01, Android_Auto_Media_Mixing = 0x140 -> 0x40.
 *   dev/tmp/ghidra_nsound/out/{rp_mix.c,cp_src.c}.
 * HARD LIMITS (compiled in): that one method only; channel 0x01 or 0x40 only; value 0 or 1 only. Nothing else can be sent.
 * WHY THE NAME: micommanager_userspace accepts Set* only from executables whose basename is in its binary_list;
 *   "AppTestAgent" is listed and no program on the car has that name (MICOM-WRITE-REFERENCE.md s2.2).
 *
 * Usage: AppTestAgent [--dry-run] [--log FILE] set <ch> <0|1>
 *        AppTestAgent [--dry-run] [--log FILE] hold <ch> [reassert_s]
 *   hold: connect, re-send the connect every reassert_s seconds (0 = never; the AudioManager disconnects the Navi channel after
 *   each real nav prompt), and on SIGTERM/SIGINT/SIGHUP send the disconnect and exit. Every call is logged with its result.
 *   --dry-run prints what would be sent; no socket is opened.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static const char *DBUS_SOCK = "/var/run/dbus/system_bus_socket";
static int dry = 0; static FILE *lg = NULL; static volatile sig_atomic_t g_stop = 0;
static long mono_ms(void){ struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }
static void logf_(const char *fmt, ...){
  char ts[32]; time_t t = time(NULL); struct tm tm; localtime_r(&t, &tm); strftime(ts, sizeof ts, "%H:%M:%S", &tm);
  va_list ap; for (int k = 0; k < 2; k++){ FILE *o = k ? lg : stderr; if (!o) continue;
    fprintf(o, "%s AppTestAgent[%d] ", ts, (int)getpid()); va_start(ap, fmt); vfprintf(o, fmt, ap); va_end(ap); fputc('\n', o); fflush(o); } }
static int allowed_ch(int ch){ return ch == 0x01 || ch == 0x40; }

/* ---- minimal raw D-Bus client (same transport as CANService) ---- */
static int dfd = -1; static uint32_t dserial = 1;
typedef struct { uint8_t *b; size_t n, cap; } buf_t;
static void bput(buf_t *b, const void *p, size_t n){ if (b->n + n > b->cap){ b->cap = (b->n + n) * 2 + 64; b->b = realloc(b->b, b->cap); } memcpy(b->b + b->n, p, n); b->n += n; }
static void bpad(buf_t *b, size_t a){ static const uint8_t z[8] = {0}; while (b->n % a) bput(b, z, 1); }
static void bu32(buf_t *b, uint32_t v){ bpad(b, 4); bput(b, &v, 4); }
static void bstr(buf_t *b, const char *s){ bu32(b, (uint32_t)strlen(s)); bput(b, s, strlen(s) + 1); }
static void bsig(buf_t *b, const char *s){ uint8_t l = (uint8_t)strlen(s); bput(b, &l, 1); bput(b, s, l + 1); }
static void hfield(buf_t *h, uint8_t code, const char *sig, const char *val){ bpad(h, 8); bput(h, &code, 1); bsig(h, sig); if (sig[0] == 'g') bsig(h, val); else bstr(h, val); }
static int wr_all(const void *p, size_t n){ const uint8_t *c = p; while (n){ ssize_t k = write(dfd, c, n); if (k < 0){ if (errno == EINTR) continue; return -1; } c += k; n -= (size_t)k; } return 0; }
static int rd_all(void *p, size_t n, int tmo){ uint8_t *c = p; while (n){ struct pollfd pf = { dfd, POLLIN, 0 }; int r = poll(&pf, 1, tmo); if (r <= 0) return -1;
  ssize_t k = read(dfd, c, n); if (k <= 0){ if (k < 0 && errno == EINTR) continue; return -1; } c += k; n -= (size_t)k; } return 0; }
static uint32_t send_call(const char *dest, const char *path, const char *iface, const char *member, const uint8_t *ay, size_t ayn){
  buf_t body = {0}, h = {0}, m = {0};
  if (ay){ bu32(&body, (uint32_t)ayn); bput(&body, ay, ayn); }
  hfield(&h, 1, "o", path); hfield(&h, 2, "s", iface); hfield(&h, 3, "s", member); hfield(&h, 6, "s", dest);
  if (ay) hfield(&h, 8, "g", "ay");
  uint32_t serial = dserial++; uint8_t fix[4] = { 'l', 1, 0, 1 }; bput(&m, fix, 4);
  uint32_t bl = (uint32_t)body.n; bput(&m, &bl, 4); bput(&m, &serial, 4);
  uint32_t hl = (uint32_t)h.n; bput(&m, &hl, 4); bput(&m, h.b, h.n); bpad(&m, 8); if (body.n) bput(&m, body.b, body.n);
  int r = wr_all(m.b, m.n); free(body.b); free(h.b); free(m.b); return r < 0 ? 0 : serial; }
static int wait_reply(uint32_t serial, char *err, size_t en, int tmo){   /* 0 return, 1 error, -1 timeout/io */
  long until = mono_ms() + tmo;
  for (;;){
    long left = until - mono_ms(); if (left <= 0) return -1;
    uint8_t fx[16]; if (rd_all(fx, 16, (int)left) < 0) return -1; if (fx[0] != 'l') return -1;
    uint32_t bl, hl; memcpy(&bl, fx + 4, 4); memcpy(&hl, fx + 12, 4);
    size_t rest = hl + ((8 - ((16 + hl) % 8)) % 8) + bl; if (rest > (1u << 20)) return -1;
    uint8_t *x = malloc(rest + 1); if (!x || rd_all(x, rest, (int)left) < 0){ free(x); return -1; }
    uint32_t rs = 0; char en_[128] = ""; size_t o = 0;
    while (o < hl){ o = (o + 7) & ~(size_t)7; if (o >= hl) break; uint8_t code = x[o++]; uint8_t sl = x[o++]; char sig = (char)x[o]; o += sl + 1;
      if (sig == 'u'){ o = (o + 3) & ~(size_t)3; uint32_t v; memcpy(&v, x + o, 4); o += 4; if (code == 5) rs = v; }
      else if (sig == 's' || sig == 'o'){ o = (o + 3) & ~(size_t)3; uint32_t l; memcpy(&l, x + o, 4); o += 4; if (code == 4) snprintf(en_, sizeof en_, "%.*s", (int)(l < 127 ? l : 127), (char *)x + o); o += l + 1; }
      else if (sig == 'g'){ uint8_t l = x[o]; o += 1 + l + 1; }
      else break; }
    free(x);
    if ((fx[1] == 2 || fx[1] == 3) && rs == serial){ if (fx[1] == 3){ snprintf(err, en, "%s", en_[0] ? en_ : "error"); return 1; } return 0; } } }
static int dbus_open(char *err, size_t en){
  if (getenv("NDG_DBUS_SOCK")) DBUS_SOCK = getenv("NDG_DBUS_SOCK");   /* host mock-bus test only */
  dfd = socket(AF_UNIX, SOCK_STREAM, 0); if (dfd < 0){ snprintf(err, en, "socket: %s", strerror(errno)); return -1; }
  struct sockaddr_un a; memset(&a, 0, sizeof a); a.sun_family = AF_UNIX; snprintf(a.sun_path, sizeof a.sun_path, "%s", DBUS_SOCK);
  if (connect(dfd, (struct sockaddr *)&a, sizeof a) < 0){ snprintf(err, en, "connect %s: %s", DBUS_SOCK, strerror(errno)); close(dfd); dfd = -1; return -1; }
  char uid[16], hex[40] = "", line[256]; snprintf(uid, sizeof uid, "%u", (unsigned)getuid());
  for (char *p = uid; *p; p++) snprintf(hex + strlen(hex), sizeof hex - strlen(hex), "%02x", (unsigned char)*p);
  char auth[96]; int n = snprintf(auth, sizeof auth, "AUTH EXTERNAL %s\r\n", hex);
  if (wr_all("\0", 1) < 0 || wr_all(auth, (size_t)n) < 0){ snprintf(err, en, "auth write"); return -1; }
  size_t k = 0; while (k < sizeof line - 1){ if (rd_all(line + k, 1, 2000) < 0) break; if (line[k++] == '\n') break; } line[k] = 0;
  if (strncmp(line, "OK ", 3)){ snprintf(err, en, "auth rejected: %.60s", line); return -1; }
  if (wr_all("BEGIN\r\n", 7) < 0){ snprintf(err, en, "begin"); return -1; }
  uint32_t s = send_call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "Hello", NULL, 0);
  if (!s || wait_reply(s, err, en, 2000) != 0){ if (!err[0]) snprintf(err, en, "Hello failed"); return -1; }
  return 0; }

/* the ONE call this program can make */
static int mix(int ch, int on, const char *why){
  if (!allowed_ch(ch) || (on != 0 && on != 1)){ logf_("REFUSED channel 0x%02X value %d (%s): only channel 0x01/0x40, value 0/1", ch, on, why); return 3; }
  uint8_t ay[2] = { (uint8_t)ch, (uint8_t)on };
  if (dry){ logf_("DRYRUN would send com.lge.car.micom.audio.SetAudioMixingCHChange ay=[%02X %02X] (%s)", ay[0], ay[1], why); return 0; }
  char err[160] = "";
  if (dfd < 0 && dbus_open(err, sizeof err) < 0){ logf_("D-Bus open failed: %s", err); return 7; }
  uint32_t s = send_call("com.lge.car.micom", "/com/lge/car/micom", "com.lge.car.micom.audio", "SetAudioMixingCHChange", ay, 2);
  int r = s ? wait_reply(s, err, sizeof err, 3000) : -1;   /* keep our pid alive while micommanager checks /proc/<pid>/exe */
  if (r == 0) logf_("SENT SetAudioMixingCHChange ay=[%02X %02X] (%s) -> method_return (acceptance: DLT MMUS 'got binary_list ... AppTestAgent')", ay[0], ay[1], why);
  else logf_("SEND-ERROR SetAudioMixingCHChange ay=[%02X %02X] (%s) -> %s", ay[0], ay[1], why, r < 0 ? "timeout/io" : err);
  if (r < 0 && dfd >= 0){ close(dfd); dfd = -1; }          /* reconnect next time */
  return r == 0 ? 0 : 7; }

static void on_sig(int s){ (void)s; g_stop = 1; }
int main(int argc, char **argv){
  int i = 1;
  for (; i < argc; i++){
    if (!strcmp(argv[i], "--dry-run")) dry = 1;
    else if (!strcmp(argv[i], "--log") && i + 1 < argc) lg = fopen(argv[++i], "a");
    else break; }
  if (i >= argc) goto usage;
  signal(SIGPIPE, SIG_IGN);
  if (!strcmp(argv[i], "set") && argc - i == 3){
    int ch = (int)strtol(argv[i + 1], NULL, 0), v = atoi(argv[i + 2]);
    return mix(ch, v, "set"); }
  if (!strcmp(argv[i], "hold") && (argc - i == 2 || argc - i == 3)){
    int ch = (int)strtol(argv[i + 1], NULL, 0), re = argc - i == 3 ? atoi(argv[i + 2]) : 0;
    if (!allowed_ch(ch)) return mix(ch, 1, "hold");
    if (re < 0) re = 0; if (re > 0 && re < 2) re = 2;       /* never more often than every 2 s */
    struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_sig;
    sigaction(SIGTERM, &sa, NULL); sigaction(SIGINT, &sa, NULL); sigaction(SIGHUP, &sa, NULL);
    int rc = mix(ch, 1, "hold: connect");
    logf_("holding overlay channel 0x%02X%s; SIGTERM = disconnect + exit", ch, re ? "" : " (no re-assert)");
    long next = mono_ms() + re * 1000L;
    while (!g_stop){ struct timespec t = { 0, 200 * 1000000L }; nanosleep(&t, NULL);
      if (re && mono_ms() >= next){ next = mono_ms() + re * 1000L; mix(ch, 1, "hold: re-assert"); } }
    int rc2 = mix(ch, 0, "hold: disconnect on stop");
    if (dfd >= 0) close(dfd);
    return rc ? rc : rc2; }
usage:
  fprintf(stderr, "usage: AppTestAgent [--dry-run] [--log F] set <0x01|0x40> <0|1> | hold <0x01|0x40> [reassert_s]\n");
  return 2; }
