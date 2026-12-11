/* fake_engine_daemon - virtual engine sound supervisor for the Ioniq 5 Gen5W HU.
 *
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Replaces the old loop-player: the sound is synthesised live by the NDG-
 * derived synth (src/fake_engine_synth.c, GPL-3.0-or-later from cohaolain/ndg
 * with attribution in that file) following speed/pedal feed files, piped to
 * aplay on the media mixer. The daemon owns the pipeline lifecycle, the
 * synthesised feed file, the settings file the synth re-reads every second,
 * the silent Sounds-of-Nature bind mounts that open the car's audio output,
 * the optional MICOM audio overlay channel (AppTestAgent), and a tiny HTTP
 * control surface for the page:
 *
 *   GET  /health
 *   GET  /status     merged daemon state + the synth's live status object
 *   POST /sound?action=start|stop|demo|tone[&value=secs]
 *   POST /sound?action=volume&value=0..100
 *   POST /sound?action=profile&value=0..7
 *   POST /sound?action=setting&key=NSOUND_POPS&value=2
 *   POST /drive?speed=kmh&pedal=0..100   (feed source, back-compat)
 *   POST /shift                          (accepted no-op: synth gearbox)
 *
 * Sound only: this never touches CAN transmit, D-Bus/MICOM or the pedestrian
 * warning sound. The synth itself opens no CAN socket and no D-Bus.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>

#define FE_VERSION "2026-12-11.2-ndg"
#define FE_PORT 8095
#define FE_DIR "/rw_data/fake-engine"
#define FE_BIN FE_DIR "/bin"
#define FE_SYNTH FE_BIN "/fake_engine_synth"
#define FE_AUDIOCH FE_BIN "/AppTestAgent"
#define FE_SILENCE FE_BIN "/silence.ogg"
#define FE_CONF FE_DIR "/nsound.conf"
#define FE_LOG FE_DIR "/engine.log"
#define FE_FEED "/tmp/.fake_engine_fast.json"
#define FE_SYNTH_STATUS FE_DIR "/synth-status.json"
#define FE_SPEED_FILE FE_DIR "/speed"
#define FE_PEDAL_FILE FE_DIR "/pedal"
#define FE_BATTERY_STATUS "/rw_data/battery/status.json"
#define FE_SON_DIR "/app/share/AppMediaPlayer/SoundOfNature"

static volatile sig_atomic_t g_stop;
static void on_stop_signal(int sig) { (void)sig; g_stop = 1; }
static pid_t g_pid;
static pid_t g_audioch_pid;
static char g_mode[16] = "off";
static char g_binds[1024];

static void log_msg(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    int fd = open(FE_LOG, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        dprintf(fd, "%04d-%02d-%02d %02d:%02d:%02d %s\n", tmv.tm_year + 1900,
                tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min, tmv.tm_sec, line);
        close(fd);
    }
    fprintf(stderr, "fake-engine: %s\n", line);
}

/* ---- settings (KEY=digits, the synth re-reads the file every second) ---- */
typedef struct { const char *key; int lo; int hi; int dflt; } setting_spec;
static const setting_spec SETTINGS[] = {
    {"NSOUND_PROFILE", 0, 7, 1},
    {"NSOUND_VOL", 0, 100, 50},
    {"NSOUND_POPS", 0, 3, 1},
    {"NSOUND_POPVOL", 0, 100, 70},
    {"NSOUND_SHIFTS", 0, 1, 1},
    {"NSOUND_PADDLE", 0, 1, 1},
    {"NSOUND_IDLE_S", 0, 3600, 0},
    {"NSOUND_MAXKMH", 0, 400, 0},
    {"NSOUND_START", 0, 2, 1},
    {"NSOUND_PRND", 0, 1, 0},
    {"NSOUND_LIFT", 0, 2, 1},
    {"NSOUND_DEV", 0, 1, 0},
    {"NSOUND_BUF", 20, 200, 80},
    {"NSOUND_SON", 0, 1, 1},
    {"NSOUND_MIX", 0, 1, 0},
};
#define N_SETTINGS (sizeof(SETTINGS) / sizeof(SETTINGS[0]))
static int g_settings[N_SETTINGS];

static int setting_index(const char *key)
{
    for (size_t i = 0; i < N_SETTINGS; i++)
        if (!strcmp(SETTINGS[i].key, key)) return (int)i;
    return -1;
}

static int setting_get(const char *key, int dflt)
{
    int i = setting_index(key);
    return i >= 0 ? g_settings[i] : dflt;
}

static void settings_load(void)
{
    for (size_t i = 0; i < N_SETTINGS; i++) g_settings[i] = SETTINGS[i].dflt;
    FILE *f = fopen(FE_CONF, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        int idx = setting_index(line);
        if (idx >= 0) {
            int v = atoi(eq + 1);
            if (v < SETTINGS[idx].lo) v = SETTINGS[idx].lo;
            if (v > SETTINGS[idx].hi) v = SETTINGS[idx].hi;
            g_settings[idx] = v;
        }
    }
    fclose(f);
}

static void settings_save(void)
{
    mkdir(FE_DIR, 0755);
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp", FE_CONF);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (size_t i = 0; i < N_SETTINGS; i++)
        fprintf(f, "%s=%d\n", SETTINGS[i].key, g_settings[i]);
    fclose(f);
    rename(tmp, FE_CONF);
}

static bool setting_set(const char *key, int value)
{
    int idx = setting_index(key);
    if (idx < 0) return false;
    if (value < SETTINGS[idx].lo || value > SETTINGS[idx].hi) return false;
    g_settings[idx] = value;
    settings_save();
    return true;
}

/* ---- small helpers ---------------------------------------------------- */
static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static bool read_small(const char *path, char *buf, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;
    ssize_t got = read(fd, buf, n - 1);
    close(fd);
    if (got <= 0) { if (n) buf[0] = 0; return false; }
    buf[got] = 0;
    return true;
}

static double read_num_file(const char *path, double dflt)
{
    char buf[64];
    if (!read_small(path, buf, sizeof(buf))) return dflt;
    char *e;
    double v = strtod(buf, &e);
    return e == buf ? dflt : v;
}

static double json_num(const char *text, const char *key, double dflt)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\":", key);
    const char *p = strstr(text, pat);
    if (!p) return dflt;
    char *e;
    double v = strtod(p + strlen(pat), &e);
    return e == p + strlen(pat) ? dflt : v;
}

static bool playing(void) { return g_pid > 1 && kill(g_pid, 0) == 0; }

/* ---- Sounds-of-Nature silent binds (open the car's audio output) ------ */
static void son_off(void)
{
    if (!g_binds[0]) return;
    char copy[1024];
    snprintf(copy, sizeof(copy), "%s", g_binds);
    g_binds[0] = 0;
    char *save = NULL;
    for (char *f = strtok_r(copy, ":", &save); f; f = strtok_r(NULL, ":", &save)) {
        pid_t pid = fork();
        if (pid == 0) { execl("/bin/umount", "umount", f, (char *)NULL); _exit(127); }
        if (pid > 0) { int st; waitpid(pid, &st, 0); }
    }
}

static void son_on(void)
{
    if (setting_get("NSOUND_SON", 1) == 0) return;
    DIR *d = opendir(FE_SON_DIR);
    if (!d) return;
    struct dirent *de;
    int n = 0;
    while ((de = readdir(d)) != NULL) {
        size_t len = strlen(de->d_name);
        if (len < 4 || strcmp(de->d_name + len - 4, ".ogg")) continue;
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", FE_SON_DIR, de->d_name);
        pid_t pid = fork();
        if (pid == 0) {
            execl("/bin/mount", "mount", "--bind", FE_SILENCE, path, (char *)NULL);
            _exit(127);
        }
        int st = 0;
        if (pid > 0 && waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0) {
            if (g_binds[0]) strncat(g_binds, ":", sizeof(g_binds) - strlen(g_binds) - 1);
            strncat(g_binds, path, sizeof(g_binds) - strlen(g_binds) - 1);
            n++;
        }
    }
    closedir(d);
    log_msg("sounds-of-nature: %d track(s) silenced", n);
}

/* ---- pipeline ---------------------------------------------------------- */
static void stop_pipeline(void)
{
    if (g_audioch_pid > 1) {
        kill(-g_audioch_pid, SIGTERM);
        kill(g_audioch_pid, SIGTERM);
        g_audioch_pid = 0;
    }
    if (g_pid > 1) {
        kill(-g_pid, SIGTERM);
        kill(g_pid, SIGTERM);
        for (int i = 0; i < 25 && kill(g_pid, 0) == 0; i++) usleep(100000);
        if (kill(g_pid, 0) == 0) { kill(-g_pid, SIGKILL); kill(g_pid, SIGKILL); }
        int st = 0;
        waitpid(g_pid, &st, WNOHANG);
        log_msg("stopped (pid %d)", (int)g_pid);
    }
    g_pid = 0;
    snprintf(g_mode, sizeof(g_mode), "off");
    son_off();
}

static bool start_pipeline(const char *mode, int secs)
{
    if (playing()) stop_pipeline();
    if (access(FE_SYNTH, X_OK) != 0) { log_msg("synth missing: %s", FE_SYNTH); return false; }
    const char *dev = setting_get("NSOUND_MIX", 0) == 1 ? "navi_mixer"
                      : setting_get("NSOUND_DEV", 0) == 1 ? "media_mixer" : "main_mixer";
    int buf = setting_get("NSOUND_BUF", 80);
    char cmd[1024];
    if (secs > 0 && strcmp(mode, "run"))
        snprintf(cmd, sizeof(cmd), "exec %s %s %d | exec aplay -q -D %s -t raw -f S16_LE -r 48000 -c 2 -B %d -F 10000",
                 FE_SYNTH, mode, secs, dev, buf * 1000);
    else
        snprintf(cmd, sizeof(cmd), "exec %s %s | exec aplay -q -D %s -t raw -f S16_LE -r 48000 -c 2 -B %d -F 10000",
                 FE_SYNTH, mode, dev, buf * 1000);
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        setenv("NS_FAST", FE_FEED, 1);
        setenv("NS_STATUS", FE_SYNTH_STATUS, 1);
        setenv("NS_SETTINGS", FE_CONF, 1);
        for (int fd = 3; fd < 1024; fd++) close(fd);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    if (pid <= 0) return false;
    setpgid(pid, pid);
    g_pid = pid;
    snprintf(g_mode, sizeof(g_mode), "%s", mode);
    if (setting_get("NSOUND_MIX", 0) == 1 && access(FE_AUDIOCH, X_OK) == 0) {
        pid_t apid = fork();
        if (apid == 0) {
            setpgid(0, 0);
            for (int fd = 3; fd < 1024; fd++) close(fd);
            execl(FE_AUDIOCH, FE_AUDIOCH, "--log", FE_LOG, "hold", "0x01", "5", (char *)NULL);
            _exit(127);
        }
        if (apid > 0) { setpgid(apid, apid); g_audioch_pid = apid; }
    }
    son_on();
    log_msg("started mode=%s dev=%s pid=%d", g_mode, dev, (int)g_pid);
    return true;
}

/* ---- feed writer -------------------------------------------------------- */
static void feed_tick(void)
{
    double spd = read_num_file(FE_SPEED_FILE, 0.0);
    if (spd < 0) spd = 0;
    double pedal = read_num_file(FE_PEDAL_FILE, 0.0);
    if (pedal < 0) pedal = 0;
    if (pedal > 100) pedal = 100;
    double mkw = 0.0;
    char bst[8192];
    if (read_small(FE_BATTERY_STATUS, bst, sizeof(bst)))
        mkw = json_num(bst, "ev_power_w", 0.0) / 1000.0;
    double tq = spd > 0.5 ? pedal * 1.4 : 0.0;
    int ap = (int)(pedal * 1.27);
    if (ap > 127) ap = 127;
    char body[512];
    snprintf(body, sizeof(body),
             "{\"T\":%lld,\"spd\":%.1f,\"lon\":0,\"tq\":%.1f,\"mkw\":%.2f,\"ap\":%d,\"brk\":0}\n",
             now_ms(), spd, tq, mkw, ap);
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp%d", FE_FEED, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    ssize_t w = write(fd, body, strlen(body));
    (void)w;
    close(fd);
    rename(tmp, FE_FEED);
}

/* ---- HTTP --------------------------------------------------------------- */
static bool query_get(const char *query, const char *name, char *out, size_t n)
{
    if (!query || !*query) return false;
    size_t nl = strlen(name);
    const char *p = query;
    while (*p) {
        if (!strncmp(p, name, nl) && p[nl] == '=') {
            const char *v = p + nl + 1;
            size_t i = 0;
            while (*v && *v != '&' && i + 1 < n) out[i++] = *v++;
            out[i] = 0;
            return true;
        }
        p = strchr(p, '&');
        if (!p) break;
        p++;
    }
    return false;
}

static void reply(int fd, int code, const char *body)
{
    char head[256];
    int hl = snprintf(head, sizeof(head),
                      "HTTP/1.1 %d %s\r\nContent-Type: application/json\r\n"
                      "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                      code, code == 200 ? "OK" : "Bad Request", strlen(body));
    if (write(fd, head, (size_t)hl) < 0) return;
    if (write(fd, body, strlen(body)) < 0) return;
}

static void write_small(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    ssize_t w = write(fd, text, strlen(text));
    (void)w;
    close(fd);
}

static void handle(int fd)
{
    char req[2048];
    ssize_t n = read(fd, req, sizeof(req) - 1);
    if (n <= 0) { close(fd); return; }
    req[n] = 0;
    char method[8] = "", path[256] = "", query[512] = "";
    if (sscanf(req, "%7s %255s", method, path) != 2) { reply(fd, 400, "{\"ok\":false}\n"); close(fd); return; }
    char *q = strchr(path, '?');
    if (q) { snprintf(query, sizeof(query), "%s", q + 1); *q = 0; }
    char body[8192];
    int code = 200;
    bool is_post = !strcmp(method, "POST");
    bool is_get = !strcmp(method, "GET");
    if (!is_get && !is_post) {
        code = 400;
        snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"method not allowed\"}\n");
    } else if (is_get && !strcmp(path, "/health")) {
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (is_get && !strcmp(path, "/status")) {
        char synth[4096];
        const char *synth_json = read_small(FE_SYNTH_STATUS, synth, sizeof(synth)) ? synth : "null";
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"version\":\"%s\",\"playing\":%s,\"mode\":\"%s\","
                 "\"profile\":%d,\"vol\":%d,\"pops\":%d,\"shifts\":%d,\"paddle\":%d,\"synth\":%s}\n",
                 FE_VERSION, playing() ? "true" : "false", g_mode,
                 setting_get("NSOUND_PROFILE", 1), setting_get("NSOUND_VOL", 50),
                 setting_get("NSOUND_POPS", 1), setting_get("NSOUND_SHIFTS", 1),
                 setting_get("NSOUND_PADDLE", 1), synth_json);
    } else if (!strcmp(path, "/drive")) {
        char speed[16] = "", pedal[16] = "";
        if (query_get(query, "speed", speed, sizeof(speed)) && atof(speed) >= 0) {
            char num[32];
            snprintf(num, sizeof(num), "%s", speed);
            write_small(FE_SPEED_FILE, num);
        }
        if (query_get(query, "pedal", pedal, sizeof(pedal)) && atof(pedal) >= 0) {
            char num[32];
            snprintf(num, sizeof(num), "%s", pedal);
            write_small(FE_PEDAL_FILE, num);
        }
        feed_tick();
        snprintf(body, sizeof(body), "{\"ok\":true,\"playing\":%s}\n",
                 playing() ? "true" : "false");
    } else if (!strcmp(path, "/shift")) {
        snprintf(body, sizeof(body), "{\"ok\":true,\"playing\":%s}\n",
                 playing() ? "true" : "false");
    } else if (!strcmp(path, "/sound")) {
        char action[24] = "", value[32] = "", key[40] = "";
        query_get(query, "action", action, sizeof(action));
        query_get(query, "value", value, sizeof(value));
        query_get(query, "key", key, sizeof(key));
        bool ok = true;
        if (!strcmp(action, "start") || !strcmp(action, "demo") || !strcmp(action, "tone")) {
            int secs = value[0] ? atoi(value) : 0;
            if (secs < 0 || secs > 3600) ok = false;
            else ok = start_pipeline(action, secs);
        } else if (!strcmp(action, "stop")) {
            stop_pipeline();
        } else if (!strcmp(action, "volume")) {
            ok = setting_set("NSOUND_VOL", atoi(value));
        } else if (!strcmp(action, "profile")) {
            ok = setting_set("NSOUND_PROFILE", atoi(value));
        } else if (!strcmp(action, "setting")) {
            ok = setting_set(key, atoi(value));
        } else if (action[0] && strcmp(action, "status")) {
            ok = false;
        }
        snprintf(body, sizeof(body),
                 "{\"ok\":%s,\"playing\":%s,\"mode\":\"%s\",\"profile\":%d,\"vol\":%d}\n",
                 ok ? "true" : "false", playing() ? "true" : "false", g_mode,
                 setting_get("NSOUND_PROFILE", 1), setting_get("NSOUND_VOL", 50));
        if (!ok) code = 400;
    } else {
        code = 400;
        snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"unknown path\"}\n");
    }
    reply(fd, code, body);
    close(fd);
}

int main(int argc, char **argv)
{
    int port = FE_PORT;
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
    mkdir(FE_DIR, 0755);
    mkdir(FE_BIN, 0755);
    settings_load();
    feed_tick();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);
    signal(SIGTERM, on_stop_signal);
    signal(SIGINT, on_stop_signal);
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { log_msg("socket: %s", strerror(errno)); return 1; }
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        log_msg("bind %d: %s", port, strerror(errno));
        return 1;
    }
    listen(srv, 8);
    log_msg("started 127.0.0.1:%d (NDG synth supervisor)", port);
    for (;;) {
        fd_set rfds;
        struct timeval tv;
        FD_ZERO(&rfds);
        FD_SET(srv, &rfds);
        tv.tv_sec = 0;
        tv.tv_usec = 200000;
        int ready = select(srv + 1, &rfds, NULL, NULL, &tv);
        if (ready == 0) { feed_tick(); continue; }
        if (g_stop) break;
        if (ready < 0) { if (errno == EINTR) continue; break; }
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) { if (errno == EINTR) continue; break; }
        handle(fd);
        feed_tick();
    }
    stop_pipeline();
    return 0;
}
