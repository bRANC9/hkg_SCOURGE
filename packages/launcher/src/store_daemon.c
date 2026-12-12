/* scourge-store-daemon - SCOURGE app-store backend for the launcher hub.
 *
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Tiny localhost HTTP service behind AppStorePage.qml:
 *
 *   GET  /health         {"ok":true,"version":"..."}
 *   GET  /store/list     index packages merged with installed state
 *   GET  /store/status   current/last job state (also kept in status.json)
 *   POST /store/refresh  fetch the release index (INDEX_URL) into the cache
 *   POST /store/install  {"id":"<id>"} download, verify, extract, install
 *
 * Trust model: the index pins every zip by SHA-256; the daemon refuses to
 * extract or install anything whose digest differs, then runs the payload's
 * own run_stuff.sh (which re-verifies its internal manifest).  Nothing is
 * built on the car - payloads arrive prebuilt (see STORE.md).  Downloads use
 * busybox wget when the URL is http(s)://, and a plain copy for file://
 * (LAN/USB testing and development).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define STORE_VERSION "2026-12-12.1"
#define STORE_PORT_DFLT 8097
#define STORE_CONF_DFLT "/rw_data/launcher/store.conf"
#define STORE_WORK_DFLT "/rw_data/launcher/store"
#define STORE_INDEX_URL_DFLT \
    "https://branc9.github.io/g5w-l-auncher-/store-index.json"

static volatile sig_atomic_t g_stop;
static void on_stop_signal(int sig) { (void)sig; g_stop = 1; }

static char g_conf_path[512] = STORE_CONF_DFLT;
static char g_index_url[1024] = STORE_INDEX_URL_DFLT;
static char g_work[512] = STORE_WORK_DFLT;
static char g_usb_dir[512] = "/media/usb";
static int g_port = STORE_PORT_DFLT;

static char g_log_path[640];
static char g_index_path[640];
static char g_status_path[640];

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
    if (g_log_path[0]) {
        int fd = open(g_log_path, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            dprintf(fd, "%04d-%02d-%02d %02d:%02d:%02d %s\n", tmv.tm_year + 1900,
                    tmv.tm_mon + 1, tmv.tm_mday, tmv.tm_hour, tmv.tm_min,
                    tmv.tm_sec, line);
            close(fd);
        }
    }
    fprintf(stderr, "scourge-store: %s\n", line);
}

static void config_load(void)
{
    FILE *f = fopen(g_conf_path, "r");
    if (!f) return;
    char line[1200];
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        char *val = eq + 1;
        size_t n = strlen(val);
        while (n && (val[n - 1] == '\n' || val[n - 1] == '\r' || val[n - 1] == ' '))
            val[--n] = 0;
        if (!strcmp(line, "INDEX_URL") && n) snprintf(g_index_url, sizeof(g_index_url), "%s", val);
        else if (!strcmp(line, "WORK_DIR") && n) snprintf(g_work, sizeof(g_work), "%s", val);
        else if (!strcmp(line, "PORT") && n) g_port = atoi(val);
        else if (!strcmp(line, "USB_DIR") && n) snprintf(g_usb_dir, sizeof(g_usb_dir), "%s", val);
    }
    fclose(f);
}

static void paths_init(void)
{
    snprintf(g_log_path, sizeof(g_log_path), "%s/store.log", g_work);
    snprintf(g_index_path, sizeof(g_index_path), "%s/index.json", g_work);
    snprintf(g_status_path, sizeof(g_status_path), "%s/status.json", g_work);
}

static int make_dirs(const char *path)
{
    char tmp[640];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

/* ---- SHA-256 (FIPS 180-4), streaming, for payload verification ---- */
typedef struct {
    uint32_t h[8];
    uint64_t len;
    unsigned char buf[64];
    size_t buflen;
} sha256_ctx;

static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha256_block(sha256_ctx *c, const unsigned char *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROTR(w[i - 15], 7) ^ ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR(w[i - 2], 17) ^ ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = c->h[0], b = c->h[1], x = c->h[2], d = c->h[3];
    uint32_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t s1 = ROTR(e, 6) ^ ROTR(e, 11) ^ ROTR(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + K256[i] + w[i];
        uint32_t s0 = ROTR(a, 2) ^ ROTR(a, 13) ^ ROTR(a, 22);
        uint32_t mj = (a & b) ^ (a & x) ^ (b & x);
        uint32_t t2 = s0 + mj;
        h = g; g = f; f = e; e = d + t1; d = x; x = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += x; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

static void sha256_init(sha256_ctx *c)
{
    static const uint32_t iv[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
                                   0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(c->h, iv, sizeof(iv));
    c->len = 0;
    c->buflen = 0;
}

static void sha256_update(sha256_ctx *c, const unsigned char *data, size_t len)
{
    c->len += len;
    while (len) {
        size_t take = 64 - c->buflen;
        if (take > len) take = len;
        memcpy(c->buf + c->buflen, data, take);
        c->buflen += take;
        data += take;
        len -= take;
        if (c->buflen == 64) {
            sha256_block(c, c->buf);
            c->buflen = 0;
        }
    }
}

static void sha256_final(sha256_ctx *c, unsigned char out[32])
{
    uint64_t bits = c->len * 8;
    unsigned char pad = 0x80;
    sha256_update(c, &pad, 1);
    unsigned char zero = 0;
    while (c->buflen != 56) sha256_update(c, &zero, 1);
    unsigned char lenbuf[8];
    for (int i = 0; i < 8; i++) lenbuf[i] = (unsigned char)(bits >> (56 - i * 8));
    /* manual append: sha256_update would bump len past the padding point */
    memcpy(c->buf + c->buflen, lenbuf, 8);
    sha256_block(c, c->buf);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (unsigned char)(c->h[i] >> 24);
        out[i * 4 + 1] = (unsigned char)(c->h[i] >> 16);
        out[i * 4 + 2] = (unsigned char)(c->h[i] >> 8);
        out[i * 4 + 3] = (unsigned char)(c->h[i]);
    }
}

static int sha256_file_hex(const char *path, char out[65])
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    sha256_ctx c;
    sha256_init(&c);
    unsigned char buf[16384];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) sha256_update(&c, buf, n);
    fclose(f);
    unsigned char digest[32];
    sha256_final(&c, digest);
    for (int i = 0; i < 32; i++) sprintf(out + i * 2, "%02x", digest[i]);
    out[64] = 0;
    return 0;
}


/* ---- small file/JSON helpers (index format is ours, see STORE.md) ---- */
static char *read_whole(const char *path, size_t *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 16, len = 0;
    char *buf = malloc(cap);
    if (!buf) { fclose(f); return NULL; }
    size_t n;
    while ((n = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += n;
        if (cap - len < 4096) {
            cap *= 2;
            char *nb = realloc(buf, cap);
            if (!nb) { free(buf); fclose(f); return NULL; }
            buf = nb;
        }
    }
    fclose(f);
    buf[len] = 0;
    if (out_len) *out_len = len;
    return buf;
}

static int write_whole(const char *path, const char *data)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = strlen(data);
    int ok = fwrite(data, 1, n, f) == n;
    fclose(f);
    return ok ? 0 : -1;
}

/* Extract the string value of "key" in the JSON object starting at or after
 * the given start pointer.  Returns a malloc'd string or NULL. */
static char *json_get_str(const char *from, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(from, pat);
    if (!p) return NULL;
    p = strchr(p + strlen(pat), ':');
    if (!p) return NULL;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return NULL;
    p++;
    size_t cap = 128, len = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    while (*p && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && *p) {
            char e = *p++;
            ch = (e == 'n') ? '\n' : (e == 't') ? '\t' : e;
        }
        if (len + 2 > cap) { cap *= 2; out = realloc(out, cap); if (!out) return NULL; }
        out[len++] = ch;
    }
    out[len] = 0;
    return out;
}

/* Bounded JSON helpers: values are searched only within [start, end), so a
 * package's top-level fields never read ahead into its releases array (and
 * vice versa).  The generator fixes key order, but the bounds keep this
 * honest for any valid index. */
static const char *span_key_value(const char *start, const char *end, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t patlen = strlen(pat);
    for (const char *p = start; p + patlen <= end; p++) {
        if (memcmp(p, pat, patlen) != 0) continue;
        const char *c = p + patlen;
        while (c < end && *c != ':') c++;
        if (c >= end) return NULL;
        c++;
        while (c < end && (*c == ' ' || *c == '\t')) c++;
        return c < end ? c : NULL;
    }
    return NULL;
}

static const char *span_key_pos(const char *start, const char *end, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    size_t patlen = strlen(pat);
    for (const char *p = start; p + patlen <= end; p++)
        if (memcmp(p, pat, patlen) == 0) return p;
    return NULL;
}

static char *json_get_str_span(const char *start, const char *end, const char *key)
{
    const char *p = span_key_value(start, end, key);
    if (!p || *p != '"') return NULL;
    p++;
    size_t cap = 128, len = 0;
    char *out = malloc(cap);
    if (!out) return NULL;
    while (p < end && *p != '"') {
        char ch = *p++;
        if (ch == '\\' && p < end) {
            char e = *p++;
            ch = (e == 'n') ? '\n' : (e == 't') ? '\t' : e;
        }
        if (len + 2 > cap) { cap *= 2; out = realloc(out, cap); if (!out) return NULL; }
        out[len++] = ch;
    }
    out[len] = 0;
    return out;
}

static long json_get_num_span(const char *start, const char *end, const char *key, long dflt)
{
    const char *p = span_key_value(start, end, key);
    if (!p || p >= end) return dflt;
    return atol(p);
}

/* Matching closing brace for the '{' at open, skipping string literals. */
static const char *find_matching_brace(const char *open)
{
    int depth = 0;
    for (const char *p = open; *p; p++) {
        if (*p == '"') {
            p++;
            while (*p && *p != '"') { if (*p == '\\') p++; if (*p) p++; }
            if (!*p) return NULL;
        } else if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            depth--;
            if (depth == 0) return p;
        }
    }
    return NULL;
}

static void json_escape(FILE *f, const char *s)
{
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') fprintf(f, "\\%c", *p);
        else if (*p == '\n') fputs("\\n", f);
        else if (*p < 0x20) fprintf(f, "\\u%04x", *p);
        else fputc(*p, f);
    }
}

static int valid_id(const char *id)
{
    if (!id || !*id) return 0;
    for (const char *p = id; *p; p++)
        if (!(islower((unsigned char)*p) || isdigit((unsigned char)*p) || *p == '-')) return 0;
    return 1;
}

/* ---- package index ---- */
typedef struct {
    char *version, *date, *url, *sha256, *notes;
    long size;
} release_t;

typedef struct {
    char *id, *title, *detail, *version, *url, *sha256, *page, *icon;
    long size;
    /* Published releases, newest first; may be empty (top-level fields are
     * the latest-release mirror for older indexes). */
    release_t *rels;
    int nrels;
} package_t;

static package_t *g_pkgs;
static int g_npkgs;

static void index_free(void)
{
    for (int i = 0; i < g_npkgs; i++) {
        free(g_pkgs[i].id); free(g_pkgs[i].title); free(g_pkgs[i].detail);
        free(g_pkgs[i].version); free(g_pkgs[i].url); free(g_pkgs[i].sha256);
        free(g_pkgs[i].page);
        free(g_pkgs[i].icon);
        for (int j = 0; j < g_pkgs[i].nrels; j++) {
            free(g_pkgs[i].rels[j].version); free(g_pkgs[i].rels[j].date);
            free(g_pkgs[i].rels[j].url); free(g_pkgs[i].rels[j].sha256);
            free(g_pkgs[i].rels[j].notes);
        }
        free(g_pkgs[i].rels);
    }
    free(g_pkgs);
    g_pkgs = NULL;
    g_npkgs = 0;
}

static int index_load(void)
{
    index_free();
    char *text = read_whole(g_index_path, NULL);
    if (!text) return -1;
    /* Parse only the packages array: starting at the root object would
     * fabricate a duplicate of its first entry (the id search runs ahead
     * into the first package object). */
    const char *p = strstr(text, "\"packages\"");
    if (!p) { free(text); return -1; }
    p = strchr(p, '[');
    if (!p) { free(text); return -1; }
    const char *cursor = p + 1;
    for (;;) {
        const char *obj = strchr(cursor, '{');
        const char *obj_end = obj ? find_matching_brace(obj) : NULL;
        if (!obj || !obj_end) break;
        package_t pkg;
        memset(&pkg, 0, sizeof(pkg));
        const char *relkey = span_key_pos(obj, obj_end, "releases");
        const char *limit = relkey ? relkey : obj_end;
        pkg.id = json_get_str_span(obj, limit, "id");
        if (pkg.id) {
            pkg.title = json_get_str_span(obj, limit, "title");
            pkg.detail = json_get_str_span(obj, limit, "detail");
            pkg.version = json_get_str_span(obj, limit, "version");
            pkg.url = json_get_str_span(obj, limit, "url");
            pkg.sha256 = json_get_str_span(obj, limit, "sha256");
            pkg.page = json_get_str_span(obj, limit, "page");
            pkg.icon = json_get_str_span(obj, limit, "icon");
            pkg.size = json_get_num_span(obj, limit, "size", 0);
            if (!pkg.title) pkg.title = strdup(pkg.id);
            if (!pkg.detail) pkg.detail = strdup("");
            if (!pkg.version) pkg.version = strdup("");
            if (!pkg.url) pkg.url = strdup("");
            if (!pkg.sha256) pkg.sha256 = strdup("");
            if (!pkg.page) pkg.page = strdup("");
            if (!pkg.icon) pkg.icon = strdup("");
            if (relkey) {
                const char *rc = strchr(relkey, '[');
                if (rc) {
                    rc++;
                    for (;;) {
                        const char *robj = strchr(rc, '{');
                        const char *rend = robj ? find_matching_brace(robj) : NULL;
                        if (!robj || !rend || rend > obj_end) break;
                        release_t rel;
                        memset(&rel, 0, sizeof(rel));
                        rel.version = json_get_str_span(robj, rend, "version");
                        if (rel.version) {
                            rel.date = json_get_str_span(robj, rend, "date");
                            rel.url = json_get_str_span(robj, rend, "url");
                            rel.sha256 = json_get_str_span(robj, rend, "sha256");
                            rel.notes = json_get_str_span(robj, rend, "notes");
                            rel.size = json_get_num_span(robj, rend, "size", 0);
                            if (!rel.date) rel.date = strdup("");
                            if (!rel.url) rel.url = strdup("");
                            if (!rel.sha256) rel.sha256 = strdup("");
                            if (!rel.notes) rel.notes = strdup("");
                            pkg.rels = realloc(pkg.rels, sizeof(release_t) * (pkg.nrels + 1));
                            pkg.rels[pkg.nrels++] = rel;
                        }
                        rc = rend + 1;
                    }
                }
            }
            g_pkgs = realloc(g_pkgs, sizeof(package_t) * (g_npkgs + 1));
            g_pkgs[g_npkgs++] = pkg;
        }
        cursor = obj_end + 1;
    }
    free(text);
    return g_npkgs;
}

static package_t *index_find(const char *id)
{
    for (int i = 0; i < g_npkgs; i++)
        if (!strcmp(g_pkgs[i].id, id)) return &g_pkgs[i];
    return NULL;
}

static void installed_marker_path(char *out, size_t cap, const char *id)
{
    snprintf(out, cap, "%s/installed/%s.version", g_work, id);
}

static char *installed_version(const char *id)
{
    char path[768];
    installed_marker_path(path, sizeof(path), id);
    char *v = read_whole(path, NULL);
    if (!v) return NULL;
    size_t n = strlen(v);
    while (n && (v[n - 1] == '\n' || v[n - 1] == '\r')) v[--n] = 0;
    return v;
}

/* ---- job status kept in status.json, written by worker children ---- */
static char g_job_state[32] = "idle";
static char g_job_package[64] = "";
static char g_job_message[256] = "";

static void status_write(const char *state, const char *pkg, const char *fmt, ...)
{
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    snprintf(g_job_state, sizeof(g_job_state), "%s", state);
    snprintf(g_job_package, sizeof(g_job_package), "%s", pkg ? pkg : "");
    snprintf(g_job_message, sizeof(g_job_message), "%s", msg);
    FILE *f = fopen(g_status_path, "w");
    if (!f) return;
    fputs("{\"state\":\"", f); json_escape(f, g_job_state);
    fputs("\",\"package\":\"", f); json_escape(f, g_job_package);
    fputs("\",\"message\":\"", f); json_escape(f, g_job_message);
    fputs("\"}\n", f);
    fclose(f);
    log_msg("job %s %s: %s", g_job_state, g_job_package, g_job_message);
}

static void status_read(void)
{
    char *text = read_whole(g_status_path, NULL);
    if (!text) return;
    char *v;
    if ((v = json_get_str(text, "state"))) { snprintf(g_job_state, sizeof(g_job_state), "%s", v); free(v); }
    if ((v = json_get_str(text, "package"))) { snprintf(g_job_package, sizeof(g_job_package), "%s", v); free(v); }
    if ((v = json_get_str(text, "message"))) { snprintf(g_job_message, sizeof(g_job_message), "%s", v); free(v); }
    free(text);
}

static int job_busy(void)
{
    status_read();
    return !strcmp(g_job_state, "downloading") || !strcmp(g_job_state, "verifying") ||
           !strcmp(g_job_state, "extracting") || !strcmp(g_job_state, "installing") || !strcmp(g_job_state, "uninstalling") ||
           !strcmp(g_job_state, "refreshing");
}

/* ---- download and subprocess helpers, worker children only ---- */
static int run_quiet(char *const argv[])
{
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open("/dev/null", O_WRONLY);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid < 0) return -1;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int download(const char *url, const char *dst)
{
    if (!strncmp(url, "file://", 7)) {
        const char *src = url + 7;
        FILE *in = fopen(src, "rb");
        if (!in) return -1;
        FILE *out = fopen(dst, "wb");
        if (!out) { fclose(in); return -1; }
        unsigned char buf[16384];
        size_t n;
        int ok = 1;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0)
            if (fwrite(buf, 1, n, out) != n) { ok = 0; break; }
        fclose(in);
        fclose(out);
        return ok ? 0 : -1;
    }
    char tmp[768];
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
    char *args_bb[] = {"busybox", "wget", "-q", "-O", tmp, (char *)url, NULL};
    char *args_wg[] = {"wget", "-q", "-O", tmp, (char *)url, NULL};
    int rc = run_quiet(args_bb);
    if (rc != 0) rc = run_quiet(args_wg);
    if (rc != 0) {
        char *args_curl[] = {"curl", "-fsSL", "-o", tmp, (char *)url, NULL};
        rc = run_quiet(args_curl);
    }
    if (rc != 0) return -1;
    return rename(tmp, dst) == 0 ? 0 : -1;
}

static int fetch_run(char *const argv[], const char *cwd, char **envp)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (cwd && chdir(cwd) != 0) _exit(126);
        if (envp) {
            extern char **environ;
            environ = envp;
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    if (pid < 0) return -1;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) { }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ---- local USB packages: <USB_DIR>/<id>.zip installs like a download ----
 * The same verify/extract/install path serves pendrive zips: the file is
 * copied through download(), SHA-256-checked (for indexed packages the pin
 * comes from the index and the local file must match it unless it overrides
 * as the local copy, whose digest is taken from the file itself - physical
 * media is the trust anchor there), extracted and installed.  This makes
 * the first install work fully offline: drop zips on a stick, Refresh,
 * Install. */
typedef struct {
    char id[64];
    char path[768];
    long size;
    long long mtime;
    char sha[65];
    int sha_ok;
} local_t;

static local_t g_locals[32];
static int g_nlocals;

static void locals_scan(void)
{
    local_t fresh[32];
    int n = 0;
    DIR *d = opendir(g_usb_dir);
    if (!d) { g_nlocals = 0; return; }
    struct dirent *de;
    while ((de = readdir(d)) != NULL && n < 32) {
        const char *name = de->d_name;
        size_t len = strlen(name);
        if (len < 5 || strcmp(name + len - 4, ".zip") != 0) continue;
        char id[64];
        if (len - 4 >= sizeof(id)) continue;
        memcpy(id, name, len - 4);
        id[len - 4] = 0;
        if (!valid_id(id)) continue;
        char path[768];
        snprintf(path, sizeof(path), "%s/%s", g_usb_dir, name);
        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        local_t *slot = &fresh[n];
        memset(slot, 0, sizeof(*slot));
        snprintf(slot->id, sizeof(slot->id), "%s", id);
        snprintf(slot->path, sizeof(slot->path), "%s", path);
        slot->size = (long)st.st_size;
        slot->mtime = (long long)st.st_mtime;
        for (int i = 0; i < g_nlocals; i++)
            if (!strcmp(g_locals[i].path, path) && g_locals[i].size == slot->size &&
                g_locals[i].mtime == slot->mtime && g_locals[i].sha_ok) {
                memcpy(slot->sha, g_locals[i].sha, sizeof(slot->sha));
                slot->sha_ok = 1;
            }
        n++;
    }
    closedir(d);
    /* Stable order regardless of readdir: sort by id. */
    for (int i = 0; i < n; i++)
        for (int j = i + 1; j < n; j++)
            if (strcmp(fresh[j].id, fresh[i].id) < 0) {
                local_t tmp = fresh[i]; fresh[i] = fresh[j]; fresh[j] = tmp;
            }
    memcpy(g_locals, fresh, sizeof(local_t) * n);
    g_nlocals = n;
}

static local_t *local_find(const char *id)
{
    for (int i = 0; i < g_nlocals; i++)
        if (!strcmp(g_locals[i].id, id)) return &g_locals[i];
    return NULL;
}

static const char *local_sha(local_t *l)
{
    if (!l->sha_ok) {
        if (sha256_file_hex(l->path, l->sha) == 0) l->sha_ok = 1;
        else l->sha[0] = 0;
    }
    return l->sha;
}

/* ---- workers, run in a forked child; the parent keeps serving HTTP ---- */
static void worker_refresh(void)
{
    status_write("refreshing", "", "Fetching the app index");
    char dir[640];
    snprintf(dir, sizeof(dir), "%s/dl", g_work);
    make_dirs(dir);
    char dst[768];
    snprintf(dst, sizeof(dst), "%s/index.json", dir);
    if (download(g_index_url, dst) != 0) {
        status_write("error", "", "Index download failed");
        _exit(0);
    }
    if (rename(dst, g_index_path) != 0) {
        status_write("error", "", "Index download failed");
        _exit(0);
    }
    status_write("done", "", "Index refreshed");
    _exit(0);
}

static void worker_install(const char *id, const char *version_req)
{
    locals_scan();
    local_t *loc = local_find(id);
    int have_index = index_load() >= 0;
    package_t *pkg = have_index ? index_find(id) : NULL;
    if (!pkg && !loc) {
        status_write("error", id, have_index ? "Unknown package" : "No app index cached - refresh first");
        _exit(0);
    }
    char url[1024], want[65], version[128];
    const char *sel_url = pkg ? pkg->url : "", *sel_sha = pkg ? pkg->sha256 : "",
               *sel_ver = pkg ? pkg->version : "";
    if (version_req && *version_req) {
        if (!pkg) {
            status_write("error", id, "Unknown version %s", version_req);
            _exit(0);
        }
        release_t *rel = NULL;
        for (int i = 0; i < pkg->nrels; i++)
            if (!strcmp(pkg->rels[i].version, version_req)) rel = &pkg->rels[i];
        if (!rel) {
            status_write("error", id, "Unknown version %s", version_req);
            _exit(0);
        }
        sel_url = rel->url; sel_sha = rel->sha256; sel_ver = rel->version;
    }
    if (loc && (!version_req || !*version_req || (pkg && !strcmp(version_req, pkg->version)))) {
        /* The pendrive copy wins for the latest/default install: install
         * exactly this file (its digest is taken from the file itself -
         * physical media is the trust anchor).  An explicit older version
         * goes through the indexed release download instead. */
        snprintf(url, sizeof(url), "file://%s", loc->path);
        snprintf(want, sizeof(want), "%s", local_sha(loc));
        snprintf(version, sizeof(version), "%s", sel_ver);
    } else {
        snprintf(url, sizeof(url), "%s", sel_url);
        snprintf(want, sizeof(want), "%s", sel_sha);
        snprintf(version, sizeof(version), "%s", sel_ver);
    }

    char dl_dir[640], app_root[640], inst_dir[640];
    snprintf(dl_dir, sizeof(dl_dir), "%s/dl", g_work);
    snprintf(app_root, sizeof(app_root), "%s/app/%s", g_work, id);
    snprintf(inst_dir, sizeof(inst_dir), "%s/installed", g_work);
    make_dirs(dl_dir);
    make_dirs(inst_dir);

    char zip[768];
    snprintf(zip, sizeof(zip), "%s/%s.zip", dl_dir, id);
    status_write("downloading", id, "Downloading %s %s", id, version);
    if (download(url, zip) != 0) {
        status_write("error", id, "Download failed for %s", id);
        _exit(0);
    }
    status_write("verifying", id, "Verifying %s", id);
    char got[65];
    if (sha256_file_hex(zip, got) != 0) {
        status_write("error", id, "Cannot read downloaded file");
        _exit(0);
    }
    for (char *p = want; *p; p++) *p = tolower((unsigned char)*p);
    if (strcmp(got, want) != 0) {
        status_write("error", id, "SHA-256 mismatch - refusing to install");
        _exit(0);
    }
    status_write("extracting", id, "Extracting %s", id);
    char rm_cmd[900];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", app_root);
    (void)system(rm_cmd);
    make_dirs(app_root);
    char *unzip_args[] = {"unzip", "-o", "-q", zip, "-d", app_root, NULL};
    int rc = fetch_run(unzip_args, NULL, NULL);
    if (rc != 0) {
        char *bb_args[] = {"busybox", "unzip", "-o", zip, "-d", app_root, NULL};
        rc = fetch_run(bb_args, NULL, NULL);
    }
    if (rc != 0) {
        status_write("error", id, "Extract failed (unzip rc=%d)", rc);
        _exit(0);
    }
    /* A staged tree may carry a force_menu marker (standalone sticks
     * replace the menus).  A store install is a subset install on a unit
     * that may already carry other packages' blocks - never let a
     * payload replace the shared home screen wholesale. */
    {
        char fm[768];
        snprintf(fm, sizeof(fm), "%s/force_menu", app_root);
        unlink(fm);
    }
    status_write("installing", id, "Installing %s %s", id, version);
    char usb_env[800];
    snprintf(usb_env, sizeof(usb_env), "USB_DIR=%s", app_root);
    /* A store install is a subset install by definition: the unit may
     * already carry other packages' blocks in the shared menu files. */
    /* FACTORY_TILES=1 (not 0): with tiles off the tweaks installer forces
     * a stock menu replacement and drops the launcher card; with tiles on
     * the subset verdict keeps the live menus instead. */
    char *envp[] = {usb_env, "SCOURGE_SUBSET_RUN=1", "SCOURGE_FACTORY_TILES=1", "PATH=/bin:/sbin:/usr/bin:/usr/sbin", NULL};
    char *sh_args[] = {"sh", "./run_stuff.sh", NULL};
    rc = fetch_run(sh_args, app_root, envp);
    if (rc != 0) {
        status_write("error", id, "Installer failed (rc=%d) for %s", rc, id);
        _exit(0);
    }
    char marker[768];
    installed_marker_path(marker, sizeof(marker), id);
    char vline[160];
    snprintf(vline, sizeof(vline), "%s\n", version);
    write_whole(marker, vline);
    status_write("done", id, "Installed %s %s", id, version);
    _exit(0);
}



/* Uninstall: run the extracted payload's own restore script (the same
 * run_stuff_restore.sh a USB install would run), then drop the marker and
 * the extracted tree.  The downloaded zip stays for a fast reinstall. */
static void worker_uninstall(const char *id)
{
    char app_root[640], inst_dir[640];
    snprintf(app_root, sizeof(app_root), "%s/app/%s", g_work, id);
    snprintf(inst_dir, sizeof(inst_dir), "%s/installed", g_work);
    make_dirs(inst_dir);
    char restore[768];
    snprintf(restore, sizeof(restore), "%s/run_stuff_restore.sh", app_root);
    struct stat st;
    if (stat(restore, &st) != 0) {
        status_write("error", id, "No extracted payload to uninstall %s", id);
        _exit(0);
    }
    status_write("uninstalling", id, "Uninstalling %s", id);
    char usb_env[800];
    snprintf(usb_env, sizeof(usb_env), "USB_DIR=%s", app_root);
    char *envp[] = {usb_env, "PATH=/bin:/sbin:/usr/bin:/usr/sbin", NULL};
    char *sh_args[] = {"sh", "./run_stuff_restore.sh", NULL};
    int rc = fetch_run(sh_args, app_root, envp);
    char marker[768];
    installed_marker_path(marker, sizeof(marker), id);
    if (rc != 0) {
        status_write("error", id, "Restore failed (rc=%d) for %s", rc, id);
        _exit(0);
    }
    unlink(marker);
    char rm_cmd[900];
    snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf %s", app_root);
    (void)system(rm_cmd);
    status_write("done", id, "Uninstalled %s", id);
    _exit(0);
}

/* ---- tiny HTTP server: GET list/status/health, POST refresh/install ---- */
static void http_write(int fd, const char *status, const char *body)
{
    char head[256];
    int hn = snprintf(head, sizeof(head),
                      "HTTP/1.1 %s\r\nContent-Type: application/json\r\n"
                      "Content-Length: %zu\r\nConnection: close\r\n\r\n",
                      status, strlen(body));
    (void)!write(fd, head, hn);
    (void)!write(fd, body, strlen(body));
}


/* Render the merged list JSON into a malloc'd string. */
static char *render_list(void)
{
    status_read();
    int have_index = index_load() >= 0;
    locals_scan();
    FILE *mem = tmpfile();
    if (!mem) return strdup("{\"index_state\":\"none\",\"packages\":[]}");
    fputs("{\"index_state\":\"", mem);
    fputs(have_index ? "cached" : "none", mem);
    fputs("\",\"status\":{\"state\":\"", mem); json_escape(mem, g_job_state);
    fputs("\",\"package\":\"", mem); json_escape(mem, g_job_package);
    fputs("\",\"message\":\"", mem); json_escape(mem, g_job_message);
    fputs("\"},\"packages\":[", mem);
    for (int i = 0; i < g_npkgs; i++) {
        package_t *p = &g_pkgs[i];
        char *iv = installed_version(p->id);
        int installed = iv && *p->version && !strcmp(iv, p->version);
        int update = iv && *p->version && strcmp(iv, p->version) != 0;
        if (i) fputc(',', mem);
        fputs("{\"id\":\"", mem); json_escape(mem, p->id);
        fputs("\",\"title\":\"", mem); json_escape(mem, p->title);
        fputs("\",\"page\":\"", mem); json_escape(mem, p->page);
        fputs("\",\"icon\":\"", mem); json_escape(mem, p->icon);
        fputs("\",\"detail\":\"", mem); json_escape(mem, p->detail);
        fputs("\",\"version\":\"", mem); json_escape(mem, p->version);
        local_t *loc = local_find(p->id);
        fprintf(mem, "\",\"size\":%ld,\"installed\":%s,\"update\":%s,\"local\":%s,\"installed_version\":\"",
                loc ? loc->size : p->size, installed ? "true" : "false", update ? "true" : "false", loc ? "true" : "false");
        json_escape(mem, iv ? iv : "");
        fputs("\",\"releases\":[", mem);
        for (int j = 0; j < p->nrels; j++) {
            release_t *r = &p->rels[j];
            if (j) fputc(',', mem);
            fputs("{\"version\":\"", mem); json_escape(mem, r->version);
            fputs("\",\"date\":\"", mem); json_escape(mem, r->date);
            fputs("\",\"notes\":\"", mem); json_escape(mem, r->notes);
            fprintf(mem, "\",\"size\":%ld,\"installed\":%s}",
                    r->size, (iv && !strcmp(iv, r->version)) ? "true" : "false");
        }
        fputs("]}", mem);
        free(iv);
    }
    /* Local USB packages not in the index still list (and install). */
    for (int i = 0; i < g_nlocals; i++) {
        local_t *loc = &g_locals[i];
        if (index_find(loc->id)) continue;
        char *iv = installed_version(loc->id);
        if (g_npkgs > 0 || i > 0) fputc(',', mem);
        fputs("{\"id\":\"", mem); json_escape(mem, loc->id);
        fputs("\",\"title\":\"", mem); json_escape(mem, loc->id);
        fputs("\",\"page\":\"\",\"detail\":\"Local package (USB)\",\"version\":\"\",\"size\":", mem);
        fprintf(mem, "%ld,\"installed\":%s,\"update\":false,\"local\":true,\"installed_version\":\"",
                loc->size, iv ? "true" : "false");
        json_escape(mem, iv ? iv : "");
        fputs("\",\"releases\":[]}", mem);
        free(iv);
    }
    fputs("]}", mem);
    long size = ftell(mem);
    rewind(mem);
    char *out = malloc(size + 1);
    if (!out) { fclose(mem); return strdup("{}"); }
    size_t got = fread(out, 1, size, mem);
    out[got] = 0;
    fclose(mem);
    return out;
}

static char *render_status(void)
{
    status_read();
    char *out = malloc(1024);
    if (!out) return strdup("{}");
    FILE *mem = fmemopen(out, 1024, "w");
    if (!mem) { free(out); return strdup("{}"); }
    fputs("{\"state\":\"", mem); json_escape(mem, g_job_state);
    fputs("\",\"package\":\"", mem); json_escape(mem, g_job_package);
    fputs("\",\"message\":\"", mem); json_escape(mem, g_job_message);
    fputs("\"}", mem);
    fclose(mem);
    return out;
}

static void handle_client(int fd)
{
    char req[16384];
    /* Read until the header block and the full Content-Length body have
     * arrived: headers and body may land in separate packets. */
    struct timeval tv = {3, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    size_t total = 0;
    while (total < sizeof(req) - 1) {
        ssize_t n = read(fd, req + total, sizeof(req) - 1 - total);
        if (n <= 0) break;
        total += (size_t)n;
        req[total] = 0;
        char *hdr_end = strstr(req, "\r\n\r\n");
        if (!hdr_end) continue;
        long clen = 0;
        char *cl = strstr(req, "Content-Length:");
        if (cl && cl < hdr_end) clen = atol(cl + strlen("Content-Length:"));
        if ((size_t)(hdr_end + 4 - req) + (size_t)clen <= total) break;
    }
    if (total == 0) return;
    req[total] = 0;
    char method[16] = "", route[256] = "";
    sscanf(req, "%15s %255s", method, route);

    if (!strcmp(method, "GET") && !strcmp(route, "/health")) {
        char body[128];
        snprintf(body, sizeof(body), "{\"ok\":true,\"version\":\"%s\"}", STORE_VERSION);
        http_write(fd, "200 OK", body);
        return;
    }
    if (!strcmp(method, "GET") && !strcmp(route, "/store/status")) {
        char *body = render_status();
        http_write(fd, "200 OK", body);
        free(body);
        return;
    }
    if (!strcmp(method, "GET") && !strcmp(route, "/store/list")) {
        char *body = render_list();
        http_write(fd, "200 OK", body);
        free(body);
        index_free();
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(route, "/store/refresh")) {
        if (job_busy()) {
            http_write(fd, "409 Conflict", "{\"ok\":false,\"error\":\"busy\"}");
            return;
        }
        if (fork() == 0) worker_refresh();
        http_write(fd, "200 OK", "{\"ok\":true,\"state\":\"refreshing\"}");
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(route, "/store/uninstall")) {
        const char *body = strstr(req, "\r\n\r\n");
        char *id = body ? json_get_str(body, "id") : NULL;
        if (!id || !valid_id(id)) {
            free(id);
            http_write(fd, "400 Bad Request", "{\"ok\":false,\"error\":\"bad id\"}");
            return;
        }
        if (job_busy()) {
            free(id);
            http_write(fd, "409 Conflict", "{\"ok\":false,\"error\":\"busy\"}");
            return;
        }
        pid_t pid = fork();
        if (pid == 0) worker_uninstall(id);
        char resp[256];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"state\":\"uninstalling\",\"package\":\"%s\"}", id);
        free(id);
        http_write(fd, pid > 0 ? "200 OK" : "500 Error", resp);
        return;
    }
    if (!strcmp(method, "POST") && !strcmp(route, "/store/install")) {
        const char *body = strstr(req, "\r\n\r\n");
        char *id = body ? json_get_str(body, "id") : NULL;
        char *ver = body ? json_get_str(body, "version") : NULL;
        if (!id || !valid_id(id)) {
            free(id);
            http_write(fd, "400 Bad Request", "{\"ok\":false,\"error\":\"bad id\"}");
            return;
        }
        if (job_busy()) {
            free(id);
            http_write(fd, "409 Conflict", "{\"ok\":false,\"error\":\"busy\"}");
            return;
        }
        pid_t pid = fork();
        if (pid == 0) worker_install(id, ver);
        char resp[256];
        snprintf(resp, sizeof(resp), "{\"ok\":true,\"state\":\"downloading\",\"package\":\"%s\"}", id);
        free(id);
        free(ver);
        http_write(fd, pid > 0 ? "200 OK" : "500 Error", resp);
        return;
    }
    http_write(fd, "404 Not Found", "{\"ok\":false,\"error\":\"not found\"}");
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--config") && i + 1 < argc)
            snprintf(g_conf_path, sizeof(g_conf_path), "%s", argv[++i]);
        else if (!strncmp(argv[i], "--config=", 9))
            snprintf(g_conf_path, sizeof(g_conf_path), "%s", argv[i] + 9);
        else if (!strcmp(argv[i], "--port") && i + 1 < argc)
            g_port = atoi(argv[++i]);
    }
    const char *env_conf = getenv("SCOURGE_STORE_CONF");
    if (env_conf && *env_conf) snprintf(g_conf_path, sizeof(g_conf_path), "%s", env_conf);
    config_load();
    paths_init();
    if (make_dirs(g_work) != 0) {
        fprintf(stderr, "scourge-store: cannot create work dir %s\n", g_work);
        return 1;
    }
    signal(SIGTERM, on_stop_signal);
    signal(SIGINT, on_stop_signal);
    signal(SIGPIPE, SIG_IGN);

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return 1;
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)g_port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        log_msg("bind 127.0.0.1:%d failed: %s", g_port, strerror(errno));
        return 1;
    }
    if (listen(srv, 16) != 0) return 1;
    log_msg("listening on 127.0.0.1:%d, work=%s index=%s", g_port, g_work, g_index_url);
    while (!g_stop) {
        struct timeval tv = {1, 0};
        setsockopt(srv, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        int fd = accept(srv, NULL, NULL);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EINTR) continue;
            break;
        }
        handle_client(fd);
        close(fd);
        /* Reap finished workers so zombies do not pile up. */
        while (waitpid(-1, NULL, WNOHANG) > 0) { }
    }
    close(srv);
    return 0;
}
