/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/*
 * wifi_daemon — WiFi / CarPlay AP / SSH manager for Ioniq 5 Gen5W (260128)
 *
 * Runs as root on the head unit.  Exposes a tiny HTTP/JSON API on
 * 127.0.0.1:8090 for the QML WiFi page and mirrors state to
 * /rw_data/wifi/status.json.
 *
 * Modes:
 *   off      - wlan0 down, OEM WiFi managers stopped, SSH stopped
 *   client   - ConnMan station mode using imported wifi.txt credentials
 *   carplay  - ConnMan AP/tether + CarPlay IE + CarPlay services
 *
 * It deliberately owns wlan0 against the OEM supplicantmanager/ConnMan
 * race observed in the earlier owner-access field tests.
 *
 * This is research tooling for the owner's own head unit.  It does not
 * flash firmware, touch the updater, bootloader, or partitions.
 */

#define _GNU_SOURCE
#include <sys/file.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>
#include "../../common/radio_owner.h"

#ifndef APP_DIR
#define APP_DIR        "/rw_data/wifi"
#endif
#ifndef WIFI_BUILD_ID
#define WIFI_BUILD_ID "development"
#endif
#define CONFIG_PATH    APP_DIR "/config.conf"
#define STATUS_PATH    APP_DIR "/status.json"
#define LOG_PATH       APP_DIR "/daemon.log"
#ifndef AA_WIP_LOG_DIR
#define AA_WIP_LOG_DIR "/rw_data/aa/wireless-aa-state"
#endif
#ifndef AA_RADIO_GUARD
#define AA_RADIO_GUARD "/run/scourge-aa-radio-guard"
#endif
#define WIFI_TXT_COPY  APP_DIR "/wifi.txt"
/* The Android Auto bootstrap (tools/aa/aa_bootstrap.c) runs inside vbtd and
 * needs the AP endpoint.  It is written only while the AA AP is up and removed
 * otherwise, so the key does not sit on disk for a CarPlay or plain AP. */
#define AA_ENDPOINT    APP_DIR "/aa_endpoint.conf"
/* Legacy raw-WPP/TLS bootstrap port. The native AppProjection profile uses
 * the separate 5277 relay; its SPP daemon overrides this endpoint port. */
#define AA_AP_PORT_DEFAULT 5288u
#define SSH_DIR        APP_DIR "/ssh"
/* The AA probe writes the vendor BT symbol measurement next to the WiFi state. */
#define AA_BT_API      APP_DIR "/../aa/bt_api.json"
#define SSH_HOME       APP_DIR "/home"
#define SSH_KEYS       SSH_DIR "/authorized_keys"
#define SSH_PID        SSH_DIR "/dropbear.pid"
#define DROPBEAR_BIN   APP_DIR "/bin/dropbear"
#define DROPBEAR_KEY   APP_DIR "/bin/dropbearkey"
#define DROPBEAR_MULTI APP_DIR "/bin/dropbearmulti"
#define VBT_BAK_DIR    APP_DIR "/backup"
#define WPA_CONF       APP_DIR "/wpa_supplicant.conf"
#define WPA_LOG        APP_DIR "/wpa_supplicant.log"
#define WPA_PIDFILE    APP_DIR "/wpa_supplicant.pid"
#define APPLY_RESULT   APP_DIR "/apply.result"
#define SCAN_RESULT    APP_DIR "/scan.json"
#define BT_STATE       APP_DIR "/bt.state"
#define SSH_BOUND      APP_DIR "/ssh.bound"
#define AP_STATION_IP  APP_DIR "/ap.station-ip"
#define HOME_STATE     APP_DIR "/home.json"
#define SESSION_ENV    "/tmp/session_appmgr.env"
#define SESSION_ADDR   "/tmp/session_appmgr"
#define WPA_CTRL_DIR   "/var/run/wpa_supplicant"
#define HOME_BUS_FILE  "/tmp/session_appmgr"
#define DBUS_MONITOR   "/usr/bin/dbus-monitor"

#define BCMDHD_KO \
    "/lib/modules/4.1.27-abl/kernel/drivers/net/wireless/bcmdhd/bcmdhd.ko"
#define CFG80211_KO \
    "/lib/modules/4.1.27-abl/kernel/net/wireless/cfg80211.ko"

#define DEFAULT_HTTP_PORT 8090
/* The client join is retried across several windows: one window is a coin flip
 * on this radio, see the no-ConnMan branch in apply_client(). */
#define CLIENT_JOIN_ATTEMPTS  3
#define CLIENT_JOIN_WINDOW_S  25
#define SSH_DEFAULT_PORT  2222
#define SSH_FALLBACK_LAST 2230

#define CAR_PASSWD_LINE \
    "car:x:0:0:Car User:/rw_data/wifi/home:/bin/sh"
#define CAR_SHADOW_LINE \
    "car:$6$ioniq5$/BDNqdHDOkg.wPr3W8PkQx0vbdQWmJBPkU9/.pwGNtL.v/IyXbR20nEEY/CYImn04cI8NlGDKK6A6kPA5noPZ.:19000:0:99999:7:::"

typedef enum { MODE_OFF = 0, MODE_CLIENT, MODE_CARPLAY } wifi_mode_t;

#define WIFI_NETS_MAX 4

typedef struct {
    wifi_mode_t mode;
    bool wlan_on;

    char ssid[80];           /* client network 1 (highest priority) */
    char psk[160];

    /* Client networks 2..4 by priority.  net_count is 1..WIFI_NETS_MAX;
     * it is 1 for a legacy single-network config (config_version < 3). */
    char net2_ssid[80];  char net2_psk[160];
    char net3_ssid[80];  char net3_psk[160];
    char net4_ssid[80];  char net4_psk[160];
    int  net_count;

    char cp_ssid[80];
    char cp_psk[160];
    int  cp_band;          /* 0 auto, 1 = 2.4 GHz, 2 = 5 GHz */
    int  cp_channel;
    bool cp_hidden;
    int  cp_max_sta;

    char cp_manufacturer[64];
    char cp_model[64];
    char cp_name[64];
    char cp_id[64];
    char cp_btaddr[32];

    bool ssh_enabled;
    int  ssh_port;

    char imported_from[256];
    bool imported;
    /* The access point serves Android Auto, not CarPlay: the radio role is the
     * same, but the CarPlay advertisement (IE, iAP2, mDNS, VBT) must stay off or
     * the car announces CarPlay while the user asked for Android Auto
     * (2026-11-24: "a carplay módot indítja az Android autó is"). */
    bool aa_ap;
    /* How the AP is created.  "tether" asks ConnMan, which the vendor refuses
     * on this unit (rc=0, rejected=1, measured 2026-11-25 for hours), so the
     * default is our own static wpa_supplicant AP with our own DHCP server
     * (packages/common/ap_dhcpd.inc). */
    int ap_method;   /* AP_METHOD_STATIC | AP_METHOD_TETHER */
    int ap_purpose;  /* ap_purpose_t: UNSET | SSH | CARPLAY | AA; see ap_role() */
} config_t;

typedef enum { AP_METHOD_STATIC = 0, AP_METHOD_TETHER = 1 } ap_method_t;
/* What the access point is FOR.  These are three different products on one
 * radio role, and conflating them caused real faults: the AA build was torn
 * down by CarPlay service checks (2026-11-30), and the UI could not say which
 * identity an AP had.  AP_PURPOSE_CARPLAY = 1 because legacy configs wrote
 * "ssh" for the CarPlay behaviour; config_load migrates it. */
typedef enum {
    /* No explicit choice yet.  Resolves to CarPlay, which is what every build
     * before the role split did; a plain AP is only entered on purpose. */
    AP_PURPOSE_UNSET = 0,
    AP_PURPOSE_SSH = 1,     /* plain AP: no CarPlay/AA identity, 2.4 GHz allowed */
    AP_PURPOSE_CARPLAY = 2, /* CarPlay: app_info=1, IE + iAP2 + mDNS + VBT */
    AP_PURPOSE_AA = 3       /* Android Auto: app_info=0, no CarPlay services, 5 GHz only */
} ap_purpose_t;


static config_t g_cfg;

/* The single source of truth for the AP role.  Legacy configs carry only the
 * aa_ap flag, so normalisation lives here instead of at ~12 call sites. */
static ap_purpose_t ap_role(void)
{
    if (g_cfg.ap_purpose == AP_PURPOSE_AA) return AP_PURPOSE_AA;
    if (g_cfg.ap_purpose == AP_PURPOSE_SSH) return AP_PURPOSE_SSH;
    if (g_cfg.ap_purpose == AP_PURPOSE_CARPLAY) return AP_PURPOSE_CARPLAY;
    return g_cfg.aa_ap ? AP_PURPOSE_AA : AP_PURPOSE_CARPLAY;
}

static const char *ap_role_name(ap_purpose_t role)
{
    switch (role) {
    case AP_PURPOSE_AA: return "aa";
    case AP_PURPOSE_SSH: return "plain";
    default: return "carplay";
    }
}

/* One sentence the UI can show verbatim, so "what does this AP actually do" has
 * exactly one author: the daemon. */
static const char *ap_role_note(ap_purpose_t role)
{
    switch (role) {
    case AP_PURPOSE_AA:
        return "Android Auto AP: app_info=0, no CarPlay IE/iAP2/mDNS, 5 GHz only, no band fallback";
    case AP_PURPOSE_CARPLAY:
        return "CarPlay AP: app_info=1, CarPlay IE + iAP2 + mDNS + VBT, may fall back to 2.4 GHz ch6";
    case AP_PURPOSE_SSH:
        return "Plain AP: app_info=0, no CarPlay or AA services, 2.4 GHz allowed";
    default:
        return "";
    }
}

static volatile sig_atomic_t g_stop;
static bool g_daemon_restart_requested; /* exit cleanly; systemd Restart=always brings us back */
static bool g_log_stderr = true;   /* one-shot CLI mode; daemon redirects stderr into the same log file */
static bool g_pure_query;
static int g_apply_gen;            /* increments per apply; stale children cannot publish */
static bool g_carplay_ie;          /* last observed CarPlay IE state */
static const char *g_status_path = STATUS_PATH;
static char g_last_msg[256] = "starting";
static int64_t g_last_apply_ms;
static int64_t g_last_watchdog_ms;
static int64_t g_last_status_ms;
static bool g_apply_failed;
static int64_t g_start_ms;
static pid_t g_apply_pid;
static wifi_mode_t g_apply_mode = MODE_OFF; /* mode snapshot for the active worker */
static int64_t g_apply_start_ms;
static bool g_in_child;
static int64_t g_last_autodump_ms;
static int64_t g_last_dump_try_ms;
static bool g_boot_dumped;
static int g_ssh_active_port;
static bool g_ssh_port_fallback;
static bool g_ap_station_fallback;
/* The listen spec of the running listener, e.g. "-p <station-ip>:2222 -p <ap-ip>:2222". */
static char g_ssh_bound_ip[192];
static bool g_config_migrated;
static bool g_bt_discoverable;
static bool g_bt_pairable;
static int64_t g_bt_fail_ms;
static char g_pair_msg[256];
static pid_t g_home_pid = -1;
static int g_home_fd = -1;
static int64_t g_home_retry_ms;
static int g_home_seq;
static long g_home_epoch;
static char g_home_source[12] = "none";
static int g_home_last_key = -1;
static bool g_home_monitor;
static char g_home_line[512];
static size_t g_home_line_len;
static char g_home_member[48];

typedef enum { WORK_MODE, WORK_SCAN, WORK_SSH, WORK_PAIR_START, WORK_PAIR_STOP, WORK_DUMP } work_t;
static work_t g_work_kind = WORK_MODE, g_pending_kind;
static bool g_work_pending, g_pending_pair, g_apply_cancelled;
static bool g_current_pair, g_dump_requested;
static bool g_pairing_stop_requested;
static bool g_pair_stop_confirmed;
static bool g_ap_restart_requested; /* explicit user restart, not watchdog recovery */
static int g_scan_gen = -1;
static bool g_network_failed;
static int64_t g_last_mode_ms;
static int64_t g_cancel_ms;
static pid_t g_probe_pid;
static int g_probe_fd = -1;
static int64_t g_probe_start_ms, g_last_probe_ms;
static bool g_probe_child;
static int64_t g_ap_unready_ms;
static int g_ap_unready_gen = -1;
/* Set when the vendor refuses the tether request itself ("rejected=1", not
 * permission denied).  See tether_rejected_active(). */
static bool g_tether_rejected;
static int64_t g_tether_rejected_ms;
static bool credential_line(const char *s);
static void ensure_wpa_conf(void);

/* The static AP owns WPA_CONF while it runs: ensure_wpa_conf() must not
 * overwrite the mode=2 config with the client network list. */
static bool g_ap_conf_active;
/* Client mode uses nl80211's normal scan path (ap_scan=1).  The old automatic
 * ap_scan=2 fallback is explicitly unsupported by this nl80211 build; it caused
 * repeated association failures after an AP attempt (2026-11-29 car trace). */
#define TETHER_REJECT_COOLDOWN_MS 600000

typedef enum { AP_UNKNOWN, AP_ABSENT, AP_INTERFACE_UP, AP_READY } ap_state_t;
#define AP_CLIENT_LIST_MAX 128
#define AP_CLIENT_LIST_SIZE (AP_CLIENT_LIST_MAX * 18 + 1)
typedef struct {
    ap_state_t state;
    int role, tether; /* -1 unknown, 0 absent/non-AP or false, 1 AP or true */
    bool station, conflict;
    int64_t sampled_ms;
    char ssid[80], configured_ssid[80], ip[64];
} ap_probe_t;

typedef struct {
    int gen;
    bool driver, associated, ap_on, carplay_svc, mdns_svc, ssh_ours;
    /* ConnMan has a ready service for our address.  Informational only: the link
     * works without it on this unit. */
    bool connman_service;
    ap_probe_t ap;
    bool vendor_ssh_22, debug_console;
    int signal, clients, secure_console;
    bool clients_known, clients_truncated;
    char client_list[AP_CLIENT_LIST_SIZE];
    char ip[64], ssid[80], ap_ssid[80];
} observation_t;
static observation_t g_observed;
static int64_t g_observed_ms;

static bool dhcp_acquire(void);
static bool iw_link_any_configured(void);
static bool fw_open_dhcp(void);
static bool iface_type(char *out, size_t n);
static bool iface_type_is_ap(char *out, size_t n);
/* Set when the D-Bus attempt failed: the vendor supplicant manager owns
 * fi.w1.wpa_supplicant1, so -u makes wpa_supplicant die at startup with
 * "dbus: Could not request service name: already registered / Failed to
 * initialize wpa_supplicant" and the control socket never appears. */
static bool g_supp_no_dbus;
/* The wireless-CarPlay flag in VBTConfig.json changed and only a reboot applies it;
 * surfaced in the status JSON so the page can say so instead of guessing. */
static bool g_vbt_needs_reboot;

static void home_monitor_tick(void);
static void apply_reap(void);
static void probe_tick(void);

/* ------------------------------------------------------------------ */
/* small helpers                                                       */
/* ------------------------------------------------------------------ */

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void str_copy(char *dst, size_t n, const char *src)
{
    if (!n) return;
    if (!src) src = "";
    snprintf(dst, n, "%s", src);
}

static char *trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}

/* ---- multi-network client config (priority order) --------------------- */
/* Priority-ordered access to the configured client networks.  Index 0 is
 * the primary (legacy g_cfg.ssid/psk). */
static const char *net_ssid(int i)
{
    switch (i) {
    case 0: return g_cfg.ssid;
    case 1: return g_cfg.net2_ssid;
    case 2: return g_cfg.net3_ssid;
    case 3: return g_cfg.net4_ssid;
    }
    return "";
}

static const char *net_psk(int i)
{
    switch (i) {
    case 0: return g_cfg.psk;
    case 1: return g_cfg.net2_psk;
    case 2: return g_cfg.net3_psk;
    case 3: return g_cfg.net4_psk;
    }
    return "";
}

static void set_net_ssid(int i, const char *v)
{
    char *dst = NULL; size_t n = 0;
    switch (i) {
    case 0: dst = g_cfg.ssid;        n = sizeof(g_cfg.ssid);        break;
    case 1: dst = g_cfg.net2_ssid;   n = sizeof(g_cfg.net2_ssid);   break;
    case 2: dst = g_cfg.net3_ssid;   n = sizeof(g_cfg.net3_ssid);   break;
    case 3: dst = g_cfg.net4_ssid;   n = sizeof(g_cfg.net4_ssid);   break;
    }
    if (dst) str_copy(dst, n, v);
}

static void set_net_psk(int i, const char *v)
{
    char *dst = NULL; size_t n = 0;
    switch (i) {
    case 0: dst = g_cfg.psk;         n = sizeof(g_cfg.psk);         break;
    case 1: dst = g_cfg.net2_psk;    n = sizeof(g_cfg.net2_psk);    break;
    case 2: dst = g_cfg.net3_psk;    n = sizeof(g_cfg.net3_psk);    break;
    case 3: dst = g_cfg.net4_psk;    n = sizeof(g_cfg.net4_psk);    break;
    }
    if (dst) str_copy(dst, n, v);
}

/* Number of configured client networks (a net counts when its SSID is set). */
static int net_total(void)
{
    int count = 0;
    for (int i = 0; i < WIFI_NETS_MAX; i++)
        if (net_ssid(i)[0]) count++;
    return count;
}

static void redact_secret(char *buf, const char *secret);

#define LOG_MAX_BYTES (1024 * 1024)

/* The systemd unit appends stderr to daemon.log and the wpa_supplicant child
 * appends its stdout/stderr to wpa_supplicant.log.  Both writers keep their
 * descriptor across a rename, so the cap must truncate in place: a rename
 * would leave them writing to an unlinked inode, leaking the space instead of
 * freeing it.  /rw_data is a 1.2 GB partition and this daemon is the largest
 * writer on it, so every append path is capped. */
static void log_cap(const char *path)
{
    struct stat st;
    if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= LOG_MAX_BYTES) return;
    int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (fd >= 0) close(fd);
}

static void log_msg(const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    for (int i = 0; i < WIFI_NETS_MAX; i++) redact_secret(buf, net_psk(i));
    redact_secret(buf, g_cfg.cp_psk);

    if (!g_pure_query) {
        log_cap(LOG_PATH);
        log_cap(WPA_LOG);
    }
    int logfd = g_pure_query ? -1 : open(LOG_PATH, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (logfd >= 0) fchmod(logfd, 0600);
    FILE *f = logfd >= 0 ? fdopen(logfd, "a") : NULL;
    if (!f && logfd >= 0) close(logfd);
    if (f) {
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d %s\n",
                tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                tm.tm_hour, tm.tm_min, tm.tm_sec, buf);
        fclose(f);
    }
    /* In daemon mode the service redirects stderr into LOG_PATH already;
     * writing there too duplicates every line.  One-shot CLI invocations
     * keep stderr output. */
    if (g_log_stderr && !g_in_child)
        fprintf(stderr, "%s\n", buf);
}

static void set_msg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_last_msg, sizeof(g_last_msg), fmt, ap);
    va_end(ap);
    log_msg("msg: %s", g_last_msg);
}

/* Bounded command execution. Workers own a process group: a command deadline
 * kills that disposable group, never a detached, persistent supplicant. No
 * secret-bearing command text is logged. The parent uses cached observations
 * and never runs network commands from its HTTP/event loop. */
#ifdef WIFI_TEST
static int (*test_command)(char *, size_t, const char *);
static bool (*test_work)(work_t, bool);
static int test_iface = -1, test_owned_wpa = -1;
/* Static-AP hooks: the real sequence forks a supplicant, a DHCP server and
 * changes the host's addressing, none of which a unit test may do. */
static bool test_supplicant_ok;
static int test_dhcpd_ok = -1;
static int test_static_ip_ok = -1;
#endif
/* A mode apply runs against a cold radio: the vendor stack bring-up and the
 * 5 GHz chanspec priming routinely need more than the 8 s default, and the
 * observation probe's 1.5 s is far too short while an apply is in flight.  On
 * 2026-11-30 16:34 the worker died on a 8018 ms timeout and the probe on three
 * 1519 ms ones, so the apply never reached ap_start_static() and the AA AP
 * stayed down ("worker failed; result absent, invalid or stale"). */
static int g_apply_cmd_budget;          /* ms, non-zero while a mode apply runs */
static char g_apply_fail_reason[192];

static int cmd_budget(int base)
{
    if (g_probe_child)
        return (g_apply_pid > 0 || g_apply_cmd_budget) ? 4000 : 1500;
    return g_apply_cmd_budget ? g_apply_cmd_budget : base;
}

static int run_command(char *out, size_t outsz, const char *cmd, int timeout_ms)
{
    if (out && outsz) out[0] = 0;
#ifdef WIFI_TEST
    if (test_command) return test_command(out, outsz, cmd);
#endif
    if (g_stop) return -1;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        if (!g_in_child) setpgid(0, 0);
        signal(SIGTERM, SIG_DFL);
        signal(SIGINT, SIG_DFL);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) { dup2(nul, STDIN_FILENO); close(nul); }
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]); close(fds[1]);
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return -1; }
    if (!g_in_child) setpgid(pid, pid);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    size_t used = 0;
    bool eof = false, reaped = false;
    int st = 0;
    int64_t started = now_ms();
    int64_t until = started + timeout_ms;
    while (!eof || !reaped) {
        char buf[1024];
        ssize_t nr;
        while ((nr = read(fds[0], buf, sizeof(buf))) > 0) {
            if (out && used + 1 < outsz) {
                size_t take = (size_t)nr;
                if (take > outsz - used - 1) take = outsz - used - 1;
                memcpy(out + used, buf, take); used += take; out[used] = 0;
            }
        }
        if (nr == 0) eof = true;
        if (!reaped && waitpid(pid, &st, WNOHANG) == pid) reaped = true;
        if (eof && reaped) break;
        if (g_stop || now_ms() >= until) {
            bool cancelled = g_stop;
            int64_t elapsed_ms = now_ms() - started;
            close(fds[0]);
            if (g_in_child && getpgrp() == getpid()) {
                /* Name the program that ran out of budget: the command text can
                 * carry a key, the first token (the binary) cannot. */
                char prog[48] = "?";
                size_t plen = strcspn(cmd, " ");
                if (plen >= sizeof(prog) - 1) plen = sizeof(prog) - 2;
                memcpy(prog, cmd, plen);
                prog[plen] = 0;
                if (strchr(prog, '=')) snprintf(prog, sizeof(prog), "(assignment)");
                log_msg("worker command %s after %lld ms (budget %d ms) program=%s",
                        cancelled ? "cancelled" : "timed out",
                        (long long)elapsed_ms, timeout_ms, prog);
                kill(-getpgrp(), SIGKILL);
                _exit(124);
            }
            kill(-pid, SIGKILL); kill(pid, SIGKILL);
            if (!reaped) while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            return 124;
        }
        struct pollfd pfd = {.fd = fds[0], .events = POLLIN};
        poll(&pfd, 1, 30);
    }
    close(fds[0]);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int sh(const char *fmt, ...)
{
    char cmd[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof(cmd), fmt, ap);
    va_end(ap);

    return run_command(NULL, 0, cmd, cmd_budget(8000));
}

/* Some steps are legitimately slow: a DHCP exchange needs 30-40 s on a quiet radio,
 * and run_command's deadline kills the whole worker group, so the 8 s default ended
 * a client apply with "worker command deadline/cancellation reached" right after
 * "dhcp: clients rc=0" (2026-11-26 11:35-11:38, three applies in a row).  Anything
 * slower than the default gets an explicit budget instead of a dead worker. */
static int sh_to(int timeout_ms, const char *fmt, ...)
{
    char cmd[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof(cmd), fmt, ap);
    va_end(ap);
    return run_command(NULL, 0, cmd, g_probe_child ? 1500 : timeout_ms);
}

static int sh_out(char *out, size_t outsz, const char *fmt, ...)
{
    char cmd[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof(cmd), fmt, ap);
    va_end(ap);
    return run_command(out, outsz, cmd, cmd_budget(8000));
}

/* Output-capturing counterpart to sh_to(): a command with bounded internal
 * waits may need more than the ordinary 8-second shell-command budget. */
static int sh_out_to(int timeout_ms, char *out, size_t outsz, const char *fmt, ...)
{
    char cmd[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof(cmd), fmt, ap);
    va_end(ap);
    return run_command(out, outsz, cmd, g_probe_child ? 1500 : timeout_ms);
}

/* Single-quote a value for /bin/sh. */
static void shq(char *dst, size_t n, const char *src)
{
    size_t j = 0;
    if (!n) return;
    if (j + 1 < n) dst[j++] = '\'';
    for (const char *p = src ? src : ""; *p && j + 5 < n; p++) {
        if (*p == '\'') {
            memcpy(dst + j, "'\\''", 4);
            j += 4;
        } else {
            dst[j++] = *p;
        }
    }
    if (j + 1 < n) dst[j++] = '\'';
    dst[j] = 0;
}

/* Overwrite every occurrence of a secret in a captured command output.
 * connmanctl's interactive loop may print an unrecognised line verbatim;
 * the passphrase is one of those lines when no RequestInput was needed. */
static void redact_secret(char *buf, const char *secret)
{
    if (!buf || !secret || !*secret) return;
    size_t sl = strlen(secret);
    char *p = buf;
    while ((p = strstr(p, secret)) != NULL) {
        memset(p, '*', sl);
        p += sl;
    }
}

static void json_escape(char *dst, size_t n, const char *src)
{
    size_t j = 0;
    if (!n) return;
    for (const unsigned char *p = (const unsigned char *)(src ? src : "");
         *p && j + 7 < n; p++) {
        switch (*p) {
        case '"':  dst[j++] = '\\'; dst[j++] = '"'; break;
        case '\\': dst[j++] = '\\'; dst[j++] = '\\'; break;
        case '\n': dst[j++] = '\\'; dst[j++] = 'n'; break;
        case '\r': dst[j++] = '\\'; dst[j++] = 'r'; break;
        case '\t': dst[j++] = '\\'; dst[j++] = 't'; break;
        default:
            if (*p < 0x20) {
                snprintf(dst + j, n - j, "\\u%04x", *p);
                j += 6;
            } else {
                dst[j++] = (char)*p;
            }
            break;
        }
    }
    dst[j] = 0;
}

static bool file_exists(const char *path)
{
    return access(path, F_OK) == 0;
}

static int read_file(const char *path, char *buf, size_t n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t r = read(fd, buf, n - 1);
    close(fd);
    if (r < 0) return -1;
    buf[r] = 0;
    return (int)r;
}

/* The last error-looking line of the supplicant log.
 *
 * The interesting AP failures only show up there: "nl80211: Could not configure
 * driver mode" is what the 2026-11-29 HU attempt ended with, and until now the
 * owner had to pull the whole wifi_logs dump off the stick to see it.  Reading
 * the tail here puts it into the daemon message, which /status exposes as
 * ap_fail_reason. */
static void supplicant_last_error(char *out, size_t n)
{
    if (!out || !n) return;
    out[0] = 0;
    /* read_file() reads from the START; the interesting line is at the END of a
     * log that can be megabytes long, so seek to the last window instead. */
    char *buf = malloc(8192);
    if (!buf) return;
    int fd = open(WPA_LOG, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { free(buf); return; }
    off_t end = lseek(fd, 0, SEEK_END);
    if (end <= 0) { close(fd); free(buf); return; }
    off_t from = end > 8191 ? end - 8191 : 0;
    if (lseek(fd, from, SEEK_SET) < 0) { close(fd); free(buf); return; }
    ssize_t got = read(fd, buf, 8191);
    close(fd);
    if (got <= 0) { free(buf); return; }
    buf[got] = 0;
    static const char *needles[] = {
        "Could not", "could not", "failed", "FAILED", "error", "EINVAL",
        "unsupported", "not supported", NULL
    };
    char *save = NULL;
    char *line = strtok_r(buf, "\n", &save);
    char last[256] = "";
    while (line) {
        for (int i = 0; needles[i]; i++) {
            if (strstr(line, needles[i])) {
                str_copy(last, sizeof(last), trim(line));
                break;
            }
        }
        line = strtok_r(NULL, "\n", &save);
    }
    free(buf);
    if (!last[0]) return;
    if (strlen(last) >= n) last[n - 1] = 0;
    str_copy(out, n, last);
}

static bool same_smack64(int fd, const char *label, size_t len)
{
    char current[256];
    ssize_t n = fgetxattr(fd, "security.SMACK64", current, sizeof(current));
    return n > 0 && (size_t)n == len && !memcmp(current, label, len);
}

static int write_file_atomic(const char *path, const char *data, mode_t mode)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s.tmp.%d", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) {
        log_msg("write_file_atomic %s open failed: %s", path, strerror(errno));
        return -1;
    }
    struct stat original;
    if (stat(path, &original) == 0) {
        struct stat current;
        char label[256];
        ssize_t ln = getxattr(path, "security.SMACK64", label, sizeof(label));
        bool label_error = false;
        if (fstat(fd, &current) != 0 ||
            ((current.st_uid != original.st_uid || current.st_gid != original.st_gid) &&
             fchown(fd, original.st_uid, original.st_gid) != 0)) {
            label_error = true;
        } else if (ln > 0) {
            /* The floor label is the default for new files.  Avoid asking
             * SMACK to set security.SMACK64="_" explicitly: on the car this
             * can return EPERM in an otherwise valid "_" installer/daemon
             * context and made config import fail.  For non-floor labels,
             * avoid the syscall when the temp file already inherited it. */
            bool floor = (ln == 1 && label[0] == '_');
            if (!floor && !same_smack64(fd, label, (size_t)ln) &&
                fsetxattr(fd, "security.SMACK64", label, (size_t)ln, 0) != 0 &&
                !same_smack64(fd, label, (size_t)ln)) {
                label_error = true;
            }
        }
        if (label_error) {
            int saved = errno;
            close(fd); unlink(tmp); errno = saved;
            log_msg("write_file_atomic %s label/owner failed: %s", path, strerror(saved));
            return -1;
        }
    }
    size_t len = strlen(data);
    ssize_t w = write(fd, data, len);
    bool runtime = !strcmp(path, g_status_path) || !strcmp(path, HOME_STATE) ||
                   !strcmp(path, APPLY_RESULT) || !strcmp(path, BT_STATE) ||
                   !strcmp(path, SSH_BOUND) || !strcmp(path, SCAN_RESULT);
    int sync_rc = runtime ? 0 : fsync(fd);
    close(fd);
    if (w != (ssize_t)len || sync_rc != 0) {
        int saved = errno;
        unlink(tmp); errno = saved;
        log_msg("write_file_atomic %s write/fsync failed: %s", path, strerror(saved));
        return -1;
    }
    chmod(tmp, mode);
    if (rename(tmp, path) != 0) {
        int saved = errno;
        unlink(tmp); errno = saved;
        log_msg("write_file_atomic %s rename failed: %s", path, strerror(saved));
        return -1;
    }
    return 0;
}

static bool pid_has_argument(int pid, const char *argument)
{
    char path[64], args[4096];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int n = read_file(path, args, sizeof(args));
    if (n <= 0) return false;
    for (int at = 0; at < n;) {
        size_t len = strnlen(args + at, (size_t)(n - at));
        if (len == strlen(argument) && !memcmp(args + at, argument, len)) return true;
        at += (int)len + 1;
    }
    return false;
}

static int owned_wpa_pid(void)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *de;
    int found = -1;
    while ((de = readdir(d))) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        int pid = atoi(de->d_name);
        char path[80], comm[32];
        snprintf(path, sizeof(path), "/proc/%d/comm", pid);
        if (read_file(path, comm, sizeof(comm)) > 0 && !strcmp(trim(comm), "wpa_supplicant") &&
            pid_has_argument(pid, "-c" WPA_CONF) &&
            pid_has_argument(pid, "-O" WPA_CTRL_DIR)) { found = pid; break; }
    }
    closedir(d);
    return found;
}

/* Read the last n-1 bytes of a file (whole file if smaller), trimming a
 * partial first line. */
static int read_tail(const char *path, char *buf, size_t n)
{
    if (!buf || n < 2) return -1;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) { close(fd); return -1; }
    size_t len = n - 1;
    bool partial = false;
    if ((off_t)len > sz) len = (size_t)sz;
    else partial = true;
    lseek(fd, sz - (off_t)len, SEEK_SET);
    ssize_t r = read(fd, buf, len);
    close(fd);
    if (r < 0) return -1;
    buf[r] = 0;
    if (partial) {
        char *nl = strchr(buf, '\n');
        if (nl) memmove(buf, nl + 1, strlen(nl + 1) + 1);
    }
    return (int)strlen(buf);
}

#define LOG_PAGE_BYTES 4096

typedef struct {
    char text[LOG_PAGE_BYTES + 1];
    char token[80];
    off_t start, end;
} log_page_t;

/* Negative cursors select the latest page. A changed token or an offset past
 * EOF invalidates a cursor (the bounded logs are truncated in place). */
static int read_log_page(const char *path, off_t before, off_t after,
                         const char *token, log_page_t *page)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    int result = -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) goto done;
    unsigned char head[64];
    size_t head_len = st.st_size < (off_t)sizeof(head) ? (size_t)st.st_size : sizeof(head);
    if (pread(fd, head, head_len, 0) != (ssize_t)head_len) goto done;
    unsigned long fingerprint = 5381;
    for (size_t i = 0; i < head_len; i++) {
        fingerprint = fingerprint * 33 + head[i];
        if (head[i] == '\n') break;
    }
    snprintf(page->token, sizeof(page->token), "%llx-%llx-%lx",
             (unsigned long long)st.st_dev, (unsigned long long)st.st_ino, fingerprint);
    if (before > st.st_size || after > st.st_size ||
        ((before >= 0 || after >= 0) && strcmp(token, page->token))) {
        result = 1;
        goto done;
    }
    off_t end = before >= 0 ? before : st.st_size;
    if (after >= 0 && end - after > LOG_PAGE_BYTES) end = after + LOG_PAGE_BYTES;
    off_t start = after >= 0 ? after : end > LOG_PAGE_BYTES ? end - LOG_PAGE_BYTES : 0;
    size_t len = (size_t)(end - start);
    if (pread(fd, page->text, len, start) != (ssize_t)len) goto done;
    off_t data_start = start;
    if (len && start > 0) {
        char previous;
        if (pread(fd, &previous, 1, start - 1) != 1) goto done;
        if (previous != '\n') {
            char *nl = memchr(page->text, '\n', len);
            size_t skip = nl ? (size_t)(nl - page->text) + 1 : len;
            if (!nl && after >= 0 && len < LOG_PAGE_BYTES) skip = 0;
            data_start += (off_t)skip;
            if (skip) memmove(page->text, page->text + skip, len - skip);
            len -= skip;
            if (after < 0 && len) start = data_start;
        }
    }
    if (len && page->text[len - 1] != '\n') {
        size_t last = len;
        while (last && page->text[last - 1] != '\n') last--;
        /* Skip an oversized line in bounded chunks instead of exposing fragments. */
        if (!last && end - data_start == LOG_PAGE_BYTES) data_start = end;
        len = last;
    }
    page->text[len] = 0;
    page->start = start;
    page->end = before >= 0 ? before : data_start + (off_t)len;
    result = 0;
done:
    close(fd);
    return result;
}

static bool log_offset(const char *text, off_t *offset)
{
    if (!text[0] || strspn(text, "0123456789") != strlen(text)) return false;
    errno = 0;
    long long value = strtoll(text, NULL, 10);
    *offset = (off_t)value;
    return !errno && *offset >= 0 && (long long)*offset == value;
}

/* Copy the last non-empty line of a log file into out. */
static void log_tail(const char *path, char *out, size_t n)
{
    if (out && n) out[0] = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    char buf[1024];
    size_t len = sizeof(buf) - 1;
    off_t sz = lseek(fd, 0, SEEK_END);
    if (sz < 0) { close(fd); return; }
    if (sz > (off_t)len)
        lseek(fd, sz - (off_t)len, SEEK_SET);
    else {
        len = (size_t)sz;
        lseek(fd, 0, SEEK_SET);
    }
    ssize_t r = read(fd, buf, len);
    close(fd);
    if (r <= 0) return;
    buf[r] = 0;

    char *p = buf + r - 1;
    while (p >= buf && (*p == '\n' || *p == '\r' || *p == ' ')) *p-- = 0;
    char *nl = NULL;
    for (char *q = buf; *q; q++)
        if (*q == '\n') nl = q;
    str_copy(out, n, nl ? nl + 1 : buf);
}

/* Find a process by /proc/<pid>/comm.  Returns first pid or -1. */
static int pid_by_comm(const char *name)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        char path[64], comm[128];
        snprintf(path, sizeof(path), "/proc/%s/comm", de->d_name);
        if (read_file(path, comm, sizeof(comm)) <= 0) continue;
        char *nl = strchr(comm, '\n');
        if (nl) *nl = 0;
        if (!strcmp(comm, name)) {
            int pid = atoi(de->d_name);
            closedir(d);
            return pid;
        }
    }
    closedir(d);
    return -1;
}

/* /proc/comm truncates names to 15 bytes. Match executable basename instead,
 * not a substring of arbitrary arguments or a guessed truncated comm. */
static int pid_by_executable(const char *name)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *de;
    int found = -1;
    while ((de = readdir(d))) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        char path[80], exe[1024];
        snprintf(path, sizeof(path), "/proc/%s/exe", de->d_name);
        ssize_t n = readlink(path, exe, sizeof(exe) - 1);
        if (n <= 0) continue;
        exe[n] = 0;
        char *deleted = strstr(exe, " (deleted)");
        if (deleted) *deleted = 0;
        const char *base = strrchr(exe, '/');
        if (!strcmp(base ? base + 1 : exe, name)) { found = atoi(de->d_name); break; }
    }
    closedir(d);
    return found;
}

/* Find a process whose /proc/<pid>/cmdline contains needle. */
static int pid_by_cmdline(const char *needle)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!isdigit((unsigned char)de->d_name[0])) continue;
        char path[64];
        snprintf(path, sizeof(path), "/proc/%s/cmdline", de->d_name);
        char cmd[1024];
        int n = read_file(path, cmd, sizeof(cmd));
        if (n <= 0) continue;
        /* cmdline has NUL separators; replace them for strstr */
        for (int i = 0; i < n; i++)
            if (cmd[i] == 0) cmd[i] = ' ';
        if (strstr(cmd, needle)) {
            int pid = atoi(de->d_name);
            closedir(d);
            return pid;
        }
    }
    closedir(d);
    return -1;
}

static void kill_pid(int pid)
{
    if (pid > 1) kill(pid, SIGTERM);
}

static bool iface_present(void)
{
#ifdef WIFI_TEST
    if (test_iface >= 0) return test_iface != 0;
#endif
    return file_exists("/sys/class/net/wlan0");
}

static void iface_up(void)
{
    sh("ifconfig wlan0 up 2>/dev/null");
}

static void iface_down(void)
{
    sh("ifconfig wlan0 down 2>/dev/null");
}

/* Get IPv4 address of wlan0 into out. */
static bool wlan_ip(char *out, size_t n)
{
    char buf[2048];
    /* Vendor images differ: `ifconfig` may be missing or print a shape this
     * parser does not know, and when it does the daemon believed it had no
     * address while wlan0 really had one (2026-11-23: 192.0.2.60/24 on the
     * interface, ip="" in status.json, so the dropbear gate never fired and SSH
     * stayed down run after run).  iproute2 is present on the unit. */
    if (sh_out(buf, sizeof(buf), "ifconfig wlan0 2>/dev/null") == 0) {
        const char *p = strstr(buf, "inet addr:");
        if (p) {
            p += 10;
        } else {
            p = strstr(buf, "inet ");
            if (p) p += 5;
        }
        if (p) {
            size_t i = 0;
            while (*p && *p != ' ' && *p != '\n' && *p != '\t' && *p != '/' && i + 1 < n)
                out[i++] = *p++;
            out[i] = 0;
            if (i > 0 && strcmp(out, "127.0.0.1") != 0 && strcmp(out, "0.0.0.0") != 0)
                return true;
        }
    }
    if (sh_out(buf, sizeof(buf), "ip -4 -o addr show dev wlan0 2>/dev/null") != 0)
        return false;
    const char *q = strstr(buf, " inet ");
    if (!q) return false;
    q += 6;
    size_t j = 0;
    while (*q && *q != ' ' && *q != '\n' && *q != '\t' && *q != '/' && j + 1 < n)
        out[j++] = *q++;
    out[j] = 0;
    return j > 0 && strcmp(out, "127.0.0.1") != 0 && strcmp(out, "0.0.0.0") != 0;
}

static void wlan_link(char *ssid, size_t ssid_n, int *signal)
{
    if (ssid && ssid_n) ssid[0] = 0;
    if (signal) *signal = 0;
    char buf[4096];
    if (sh_out(buf, sizeof(buf), "iw dev wlan0 link 2>/dev/null") != 0)
        return;

    char *line = strtok(buf, "\n");
    while (line) {
        char *p = line;
        while (*p && isspace((unsigned char)*p)) p++;
        if (!strncmp(p, "SSID:", 5)) {
            p += 5;
            while (*p && isspace((unsigned char)*p)) p++;
            if (ssid) str_copy(ssid, ssid_n, p);
        } else if (!strncmp(p, "signal:", 7)) {
            p += 7;
            while (*p && isspace((unsigned char)*p)) p++;
            if (signal) *signal = atoi(p);
        }
        line = strtok(NULL, "\n");
    }
}

/* A successful empty association table is zero, not a DHCP lease count. */
static bool parse_ap_clients(char *buf, bool vendor, int *count,
                             char *list, size_t list_size, bool *truncated)
{
    *count = 0;
    list[0] = 0;
    if (truncated) *truncated = false;
    const char *prefix = vendor ? "assoclist " : "Station ";
    const size_t prefix_len = strlen(prefix);
    bool complete = true, list_full = false;
    size_t used = 0;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        while (isspace((unsigned char)*line)) line++;
        if (!*line) continue;
        if (strncmp(line, prefix, prefix_len)) {
            if (vendor) complete = false; /* wl prints only assoclist records */
            continue;
        }
        const char *mac = line + prefix_len;
        while (isspace((unsigned char)*mac)) mac++;
        bool valid = strlen(mac) >= 17;
        for (size_t i = 0; valid && i < 17; i++)
            valid = (i % 3) == 2 ? mac[i] == ':' : isxdigit((unsigned char)mac[i]) != 0;
        if (!valid || (mac[17] && !isspace((unsigned char)mac[17]))) {
            complete = false;
            continue;
        }
        size_t needed = 17 + (used != 0);
        if (!list_full && *count < AP_CLIENT_LIST_MAX && needed < list_size - used) {
            if (used) list[used++] = ',';
            memcpy(list + used, mac, 17);
            used += 17;
            list[used] = 0;
        } else {
            list_full = true;
            if (truncated) *truncated = true;
        }
        (*count)++;
    }
    return complete;
}

static bool ap_clients(int *count, char *list, size_t list_size, bool *truncated)
{
    if (!count || !list || list_size == 0) return false;
    char buf[16384];
    const bool iw_ok = sh_out(buf, sizeof(buf), "iw dev wlan0 station dump 2>/dev/null") == 0 &&
                       parse_ap_clients(buf, false, count, list, list_size, truncated);
    if (iw_ok && *count > 0) return true;

    /* Fullmac may expose associations via the vendor tool even when nl80211
     * has an empty or unsupported station dump. Neither command changes AP state. */
    if (sh_out(buf, sizeof(buf), "wl -i wlan0 assoclist 2>/dev/null") == 0 &&
        parse_ap_clients(buf, true, count, list, list_size, truncated))
        return true;
    *count = 0;
    list[0] = 0;
    if (truncated) *truncated = false;
    return iw_ok;
}

/* The configured identifier is diagnostic data, never broadcast evidence. */
static int tethering_state(char *ap_ssid, size_t ap_ssid_n)
{
    if (ap_ssid && ap_ssid_n) ap_ssid[0] = 0;
    char buf[8192];
    if (sh_out(buf, sizeof(buf), "connmanctl technologies 2>/dev/null") != 0)
        return -1;

    bool in_wifi = false;
    int tether = -1;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char *p = trim(line);
        if (!strncmp(p, "/net/connman/technology/", 24)) {
            in_wifi = !strcmp(p + 24, "wifi");
            continue;
        }
        if (!in_wifi) continue;
        if (!strncmp(p, "Tethering = ", 12)) {
            p = trim(p + 12);
            tether = !strcmp(p, "True") ? 1 : !strcmp(p, "False") ? 0 : -1;
        } else if (!strncmp(p, "TetheringIdentifier = ", 22)) {
            if (ap_ssid) str_copy(ap_ssid, ap_ssid_n, trim(p + 22));
        }
    }
    return tether;
}

/* Find a ConnMan service token for an SSID. */
/* Extract the displayed name from a `connmanctl services` line: the text
 * after the optional state marker ('*') and before the wifi_ token. */
static void service_line_name(const char *line, char *out, size_t n)
{
    if (out && n) out[0] = 0;
    const char *svc = NULL;
    for (const char *p = line; (p = strstr(p, "wifi_")); p += 5)
        if (p == line || isspace((unsigned char)p[-1])) svc = p;
    if (!svc) return;
    const char *p = line;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '*') {
        while (*p && !isspace((unsigned char)*p)) p++;
        while (*p && isspace((unsigned char)*p)) p++;
    }
    size_t len = (size_t)(svc - p);
    while (len > 0 && isspace((unsigned char)p[len - 1])) len--;
    if (len >= n) len = n - 1;
    memcpy(out, p, len);
    out[len] = 0;
}

/* find_service matches the primary network (legacy single-network call
 * sites); find_service_psk matches a specific network whose psk decides
 * the _psk/_none security suffix in the ConnMan service id. */
static bool find_service_psk(const char *services, const char *ssid,
                            const char *security_want,
                            char *service, size_t service_n)
{
    if (!ssid || !*ssid || strlen(ssid) > 32) return false;
    char *copy = strdup(services ? services : "");
    if (!copy) return false;
    bool found = false;
    /* Vendor service IDs encode SSID bytes as hex, not MD5. Require the
     * exact ID component; never select a similarly named guest network. */
    char encoded[68] = "_";
    size_t at = 1;
    for (const unsigned char *p = (const unsigned char *)ssid; *p; p++) {
        snprintf(encoded + at, sizeof(encoded) - at, "%02x", *p); at += 2;
    }
    encoded[at++] = '_'; encoded[at] = 0;
    char *save = NULL;
    for (char *line = strtok_r(copy, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char name[256];
        service_line_name(line, name, sizeof(name));
        char *token = NULL;
        for (char *p = line; (p = strstr(p, "wifi_")); p += 5)
            if (p == line || isspace((unsigned char)p[-1])) token = p;
        if (!token) continue;
        size_t len = strcspn(token, " \t\r");
        token[len] = 0;
        if (strcmp(name, ssid) && !strstr(token, encoded)) continue;
        const char *security = strrchr(token, '_');
        if (!security || strcmp(security, security_want)) continue;
        /* Treat the token as data even when interpolated into CLI commands. */
        if (strspn(token, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != len)
            continue;
        str_copy(service, service_n, token);
        found = true;
        break;
    }
    free(copy);
    return found;
}

/* Index of the client network an in-flight connect/agent exchange is for.
 * find_service_any sets it; the agent passphrase reply and the connect
 * result messages read it. */
static int g_client_net = 0;

/* Multi-network selection: scan output -> the highest-priority configured
 * network that is visible.  Returns the network index and fills service
 * (and ssid_out when given), or -1 when none of the networks is visible. */
static int find_service_any(const char *services, char *service, size_t service_n,
                            char *ssid_out, size_t ssid_n)
{
    for (int i = 0; i < WIFI_NETS_MAX; i++) {
        const char *ssid = net_ssid(i);
        if (!ssid[0]) continue;
        if (find_service_psk(services, ssid,
                             net_psk(i)[0] ? "_psk" : "_none",
                             service, service_n)) {
            if (ssid_out && ssid_n) str_copy(ssid_out, ssid_n, ssid);
            return i;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* config                                                              */
/* ------------------------------------------------------------------ */

/* Channels this firmware can actually beacon on (measured 2026-11-25):
 * 2.4 GHz 1-13 and the 5 GHz UNII-3 set 149/153/157/161/165. Everything
 * else (e.g. the old UI default 36) is refused so a bad value can never
 * be persisted into config.conf and reach wl as "Bad Channel". */
static bool valid_wifi_channel(int ch)
{
    if (ch >= 1 && ch <= 13) return true;
    return ch == 149 || ch == 153 || ch == 157 || ch == 161 || ch == 165;
}

/* Band and channel must agree (2.4 GHz band=1 with ch 1-13, 5 GHz band=2
 * with a UNII-3 channel); repair a mismatched pair from a hand-edited or
 * legacy config instead of letting it reach wl as "Bad Channel". */
static void normalize_band_channel(void)
{
    if (g_cfg.cp_band == 1) {
        if (!valid_wifi_channel(g_cfg.cp_channel) || g_cfg.cp_channel > 13)
            g_cfg.cp_channel = 6;
    } else {
        if (!valid_wifi_channel(g_cfg.cp_channel) || g_cfg.cp_channel < 32)
            g_cfg.cp_channel = 149;
    }
}

static void config_defaults(void)
{
    memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.mode = MODE_OFF;
    g_cfg.wlan_on = false;
    g_cfg.cp_band = 2;
    /* ch149, not ch36: this unit's FullMAC firmware only knows
     * 1-13 + 149,153,157,161,165 (measured 2026-11-25), so a 5 GHz AP on ch36 can
     * never beacon here - "wl: Bad Channel".  ch149 is the first channel of the
     * 5725-5875 MHz band the HU rules allow at 25 mW with no NO-IR. */
    g_cfg.cp_channel = 149;
    g_cfg.cp_hidden = false;
    g_cfg.cp_max_sta = 2;
    g_cfg.ap_method = AP_METHOD_STATIC;
    g_cfg.ap_purpose = AP_PURPOSE_UNSET;   /* resolves to CarPlay until chosen */
    str_copy(g_cfg.cp_manufacturer, sizeof(g_cfg.cp_manufacturer), "Hyundai");
    str_copy(g_cfg.cp_model, sizeof(g_cfg.cp_model), "Ioniq 5");
    str_copy(g_cfg.cp_name, sizeof(g_cfg.cp_name), "Ioniq 5");
    str_copy(g_cfg.cp_ssid, sizeof(g_cfg.cp_ssid), "IONIQ5-CarPlay");
    g_cfg.ssh_enabled = false;
    g_cfg.ssh_port = SSH_DEFAULT_PORT;
}

static void config_load(void)
{
    config_defaults();
    char buf[8192];
    if (read_file(CONFIG_PATH, buf, sizeof(buf)) <= 0) return;

    bool has_version = false;
    bool has_ssh_port = false;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char *p = trim(line);
        if (!*p || *p == '#' || *p == ';') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0;
        char *k = trim(p);
        char *v = trim(eq + 1);

        if (!strcmp(k, "mode")) {
            if (!strcmp(v, "client")) g_cfg.mode = MODE_CLIENT;
            else if (!strcmp(v, "carplay")) g_cfg.mode = MODE_CARPLAY;
            else g_cfg.mode = MODE_OFF;
        } else if (!strcmp(k, "wlan_on")) {
            g_cfg.wlan_on = atoi(v) != 0;
        } else if (!strcmp(k, "ssid")) {
            str_copy(g_cfg.ssid, sizeof(g_cfg.ssid), v);
        } else if (!strcmp(k, "psk")) {
            str_copy(g_cfg.psk, sizeof(g_cfg.psk), v);
        } else if (!strcmp(k, "net2_ssid")) {
            str_copy(g_cfg.net2_ssid, sizeof(g_cfg.net2_ssid), v);
        } else if (!strcmp(k, "net2_psk")) {
            str_copy(g_cfg.net2_psk, sizeof(g_cfg.net2_psk), v);
        } else if (!strcmp(k, "net3_ssid")) {
            str_copy(g_cfg.net3_ssid, sizeof(g_cfg.net3_ssid), v);
        } else if (!strcmp(k, "net3_psk")) {
            str_copy(g_cfg.net3_psk, sizeof(g_cfg.net3_psk), v);
        } else if (!strcmp(k, "net4_ssid")) {
            str_copy(g_cfg.net4_ssid, sizeof(g_cfg.net4_ssid), v);
        } else if (!strcmp(k, "net4_psk")) {
            str_copy(g_cfg.net4_psk, sizeof(g_cfg.net4_psk), v);
        } else if (!strcmp(k, "net_count")) {
            g_cfg.net_count = atoi(v);
            if (g_cfg.net_count < 1) g_cfg.net_count = 1;
            if (g_cfg.net_count > WIFI_NETS_MAX) g_cfg.net_count = WIFI_NETS_MAX;
        } else if (!strcmp(k, "carplay_ssid")) {
            str_copy(g_cfg.cp_ssid, sizeof(g_cfg.cp_ssid), v);
        } else if (!strcmp(k, "carplay_psk")) {
            str_copy(g_cfg.cp_psk, sizeof(g_cfg.cp_psk), v);
        } else if (!strcmp(k, "carplay_band")) {
            if (!strcmp(v, "2.4")) g_cfg.cp_band = 1;
            else if (!strcmp(v, "5")) g_cfg.cp_band = 2;
            else g_cfg.cp_band = 0;
        } else if (!strcmp(k, "carplay_channel")) {
            int want_ch = atoi(v);
            if (valid_wifi_channel(want_ch)) g_cfg.cp_channel = want_ch;
            else log_msg("config: ignoring invalid carplay_channel %d", want_ch);
        } else if (!strcmp(k, "carplay_hidden")) {
            g_cfg.cp_hidden = atoi(v) != 0;
        } else if (!strcmp(k, "carplay_max_sta")) {
            g_cfg.cp_max_sta = atoi(v);
            if (g_cfg.cp_max_sta < 1) g_cfg.cp_max_sta = 1;
            if (g_cfg.cp_max_sta > 128) g_cfg.cp_max_sta = 128;
        } else if (!strcmp(k, "carplay_manufacturer")) {
            str_copy(g_cfg.cp_manufacturer, sizeof(g_cfg.cp_manufacturer), v);
        } else if (!strcmp(k, "carplay_model")) {
            str_copy(g_cfg.cp_model, sizeof(g_cfg.cp_model), v);
        } else if (!strcmp(k, "carplay_name")) {
            str_copy(g_cfg.cp_name, sizeof(g_cfg.cp_name), v);
        } else if (!strcmp(k, "carplay_id")) {
            str_copy(g_cfg.cp_id, sizeof(g_cfg.cp_id), v);
        } else if (!strcmp(k, "carplay_btaddr")) {
            str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), v);
        } else if (!strcmp(k, "ap_method")) {
            g_cfg.ap_method = !strcmp(v, "tether") ? AP_METHOD_TETHER : AP_METHOD_STATIC;
        } else if (!strcmp(k, "ap_purpose")) {
            if (!strcmp(v, "aa"))
                g_cfg.ap_purpose = AP_PURPOSE_AA;
            else if (!strcmp(v, "carplay"))
                g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
            else if (!strcmp(v, "plain"))
                g_cfg.ap_purpose = AP_PURPOSE_SSH;
            else if (!strcmp(v, "ssh")) {
                /* Builds before the explicit role split wrote "ssh" for the
                 * CarPlay behaviour (app_info=1, IE + iAP2 + mDNS).  Keep that
                 * behaviour instead of silently dropping CarPlay from a car. */
                g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
                log_msg("config migration: ap_purpose=ssh meant CarPlay before the role split; using carplay");
            } else {
                g_cfg.ap_purpose = AP_PURPOSE_UNSET;
            }
        } else if (!strcmp(k, "ssh")) {
            g_cfg.ssh_enabled = atoi(v) != 0;
        } else if (!strcmp(k, "ssh_port")) {
            has_ssh_port = true;
            g_cfg.ssh_port = atoi(v);
            if (g_cfg.ssh_port < 1 || g_cfg.ssh_port > 65535)
                g_cfg.ssh_port = SSH_DEFAULT_PORT;
        } else if (!strcmp(k, "config_version")) {
            has_version = true;
        } else if (!strcmp(k, "aa_ap")) {
            g_cfg.aa_ap = atoi(v) != 0;
        } else if (!strcmp(k, "imported")) {
            g_cfg.imported = atoi(v) != 0;
        } else if (!strcmp(k, "imported_from")) {
            str_copy(g_cfg.imported_from, sizeof(g_cfg.imported_from), v);
        }
    }

    /* Old builds defaulted to 22.  Migrate once to the non-conflicting
     * default; a config with config_version=2 is left alone. */
    if (!has_version && has_ssh_port && g_cfg.ssh_port == 22) {
        g_cfg.ssh_port = SSH_DEFAULT_PORT;
        g_config_migrated = true;
        log_msg("config migration: SSH port 22 -> %d", SSH_DEFAULT_PORT);
    }
    /* A legacy config (version < 3) has only the primary network; make
     * net_count consistent with what is actually configured.  */
    {
        int total = net_total();
        if (g_cfg.net_count < 1) g_cfg.net_count = 1;
        if (total == 0) g_cfg.net_count = 1;          /* empty primary */
        else if (total > g_cfg.net_count) g_cfg.net_count = total;
    }
    normalize_band_channel();
}

static bool config_save(void)
{
    /* Only the parent daemon persists config.  An apply child reports
     * observed adjustments through APPLY_RESULT instead, so a canceled or
     * stale worker can never save a config it did not apply. */
    if (g_in_child) return true;
    char buf[4096];
    snprintf(buf, sizeof(buf),
             "# wifi_daemon config\n"
             "config_version=3\n"
             "mode=%s\n"
             "wlan_on=%d\n"
             "ssid=%s\n"
             "psk=%s\n"
             "net2_ssid=%s\n"
             "net2_psk=%s\n"
             "net3_ssid=%s\n"
             "net3_psk=%s\n"
             "net4_ssid=%s\n"
             "net4_psk=%s\n"
             "net_count=%d\n"
             "carplay_ssid=%s\n"
             "carplay_psk=%s\n"
             "carplay_band=%s\n"
             "carplay_channel=%d\n"
             "carplay_hidden=%d\n"
             "carplay_max_sta=%d\n"
             "carplay_manufacturer=%s\n"
             "carplay_model=%s\n"
             "carplay_name=%s\n"
             "carplay_id=%s\n"
             "carplay_btaddr=%s\n"
             "ssh=%d\n"
             "ssh_port=%d\n"
             "aa_ap=%d\n"
             "imported=%d\n"
             "imported_from=%s\n"
             "ap_method=%s\n"
             "ap_purpose=%s\n",
             g_cfg.mode == MODE_CLIENT ? "client" :
             g_cfg.mode == MODE_CARPLAY ? "carplay" : "off",
             g_cfg.wlan_on ? 1 : 0,
             g_cfg.ssid, g_cfg.psk,
             g_cfg.net2_ssid, g_cfg.net2_psk,
             g_cfg.net3_ssid, g_cfg.net3_psk,
             g_cfg.net4_ssid, g_cfg.net4_psk,
             g_cfg.net_count,
             g_cfg.cp_ssid, g_cfg.cp_psk,
             g_cfg.cp_band == 1 ? "2.4" : g_cfg.cp_band == 2 ? "5" : "auto",
             g_cfg.cp_channel, g_cfg.cp_hidden ? 1 : 0, g_cfg.cp_max_sta,
             g_cfg.cp_manufacturer, g_cfg.cp_model, g_cfg.cp_name,
             g_cfg.cp_id, g_cfg.cp_btaddr,
             g_cfg.ssh_enabled ? 1 : 0, g_cfg.ssh_port,
             ap_role() == AP_PURPOSE_AA ? 1 : 0,
             g_cfg.imported ? 1 : 0, g_cfg.imported_from,
             g_cfg.ap_method == AP_METHOD_TETHER ? "tether" : "static",
             ap_role_name(ap_role()));

    mkdir(APP_DIR, 0755);
    return write_file_atomic(CONFIG_PATH, buf, 0600) == 0;
}

/* ------------------------------------------------------------------ */
/* USB import                                                          */
/* ------------------------------------------------------------------ */

static bool newest_match(const char *pattern, char *out, size_t n)
{
    glob_t g;
    bool found = false;
    time_t best = 0;
    if (glob(pattern, 0, NULL, &g) != 0) return false;
    for (size_t i = 0; i < g.gl_pathc; i++) {
        struct stat st;
        if (stat(g.gl_pathv[i], &st) != 0) continue;
        if (!found || st.st_mtime > best) {
            best = st.st_mtime;
            str_copy(out, n, g.gl_pathv[i]);
            found = true;
        }
    }
    globfree(&g);
    return found;
}

static bool find_usb_file(const char *name, char *out, size_t n)
{
    char pat[256];
    snprintf(pat, sizeof(pat), "/media/usb/*/*/%s", name);
    if (newest_match(pat, out, n)) return true;
    snprintf(pat, sizeof(pat), "/media/usb/*/%s", name);
    if (newest_match(pat, out, n)) return true;
    snprintf(pat, sizeof(pat), "/media/usb/%s", name);
    if (newest_match(pat, out, n)) return true;
    snprintf(pat, sizeof(pat), "/run/media/*/%s", name);
    if (newest_match(pat, out, n)) return true;
    snprintf(pat, sizeof(pat), "/run/media/*/*/%s", name);
    if (newest_match(pat, out, n)) return true;
    snprintf(pat, sizeof(pat), "/mnt/*/%s", name);
    return newest_match(pat, out, n);
}

static void random_psk(char *out, size_t n)
{
    static const char chars[] =
        "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    unsigned char rnd[32];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd >= 0) {
        ssize_t r = read(fd, rnd, sizeof(rnd));
        close(fd);
        if (r <= 0) memset(rnd, 0x5a, sizeof(rnd));
    } else {
        memset(rnd, 0x5a, sizeof(rnd));
    }
    size_t j = 0;
    for (size_t i = 0; i < sizeof(rnd) && j + 1 < n; i++)
        out[j++] = chars[rnd[i] % (sizeof(chars) - 1)];
    out[j] = 0;
}

/* Parse wifi.txt.  Supports key=value and a two-line SSID/PSK fallback. */
static bool parse_wifi_txt(const char *path)
{
    config_t previous = g_cfg;
    char buf[8192];
    if (read_file(path, buf, sizeof(buf)) <= 0) return false;

    char ssid[80] = {0}, psk[160] = {0};
    char net_ssid_v[WIFI_NETS_MAX - 1][80] = {{0}};
    char net_psk_v[WIFI_NETS_MAX - 1][160] = {{0}};
    char cp_ssid[80] = {0}, cp_psk[160] = {0};
    int cp_band = -1, cp_channel = -1, cp_hidden = -1, cp_max = -1;
    int ssh_port = -1;   /* accepted as a stored preference; `ssh=` ignored */
    char cp_manufacturer[64] = {0}, cp_model[64] = {0};
    char cp_name[64] = {0}, cp_id[64] = {0}, cp_btaddr[32] = {0};
    int plain_lines = 0;
    /* The client's own address can come with the credentials: a static address wins
     * over DHCP, so an owner can provision one for a network without a DHCP server.
     * dhcp_probe=1 keeps one informational DHCP query in the log. */
    char static_ip_v[64] = {0}, static_gw_v[64] = {0};
    int dhcp_probe_v = -1;

    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char *p = trim(line);
        if (!*p || *p == '#' || *p == ';') continue;
        char *eq = strchr(p, '=');
        if (!eq) {
            if (plain_lines == 0) str_copy(ssid, sizeof(ssid), p);
            else if (plain_lines == 1) str_copy(psk, sizeof(psk), p);
            plain_lines++;
            continue;
        }
        *eq = 0;
        char *k = trim(p);
        char *v = trim(eq + 1);
        if (!strcmp(k, "ssid")) str_copy(ssid, sizeof(ssid), v);
        else if (!strcmp(k, "psk") || !strcmp(k, "key") || !strcmp(k, "password"))
            str_copy(psk, sizeof(psk), v);
        /* Additional client networks in priority order: ssid2/psk2 ..
         * ssid4/psk4 (net2_ssid/net2_psk synonyms).  The plain ssid/psk
         * pair is network 1 (highest priority). */
        else if (!strcmp(k, "ssid2") || !strcmp(k, "net2_ssid")) str_copy(net_ssid_v[0], sizeof(net_ssid_v[0]), v);
        else if (!strcmp(k, "psk2") || !strcmp(k, "net2_psk"))    str_copy(net_psk_v[0], sizeof(net_psk_v[0]), v);
        else if (!strcmp(k, "ssid3") || !strcmp(k, "net3_ssid")) str_copy(net_ssid_v[1], sizeof(net_ssid_v[1]), v);
        else if (!strcmp(k, "psk3") || !strcmp(k, "net3_psk"))    str_copy(net_psk_v[1], sizeof(net_psk_v[1]), v);
        else if (!strcmp(k, "ssid4") || !strcmp(k, "net4_ssid")) str_copy(net_ssid_v[2], sizeof(net_ssid_v[2]), v);
        else if (!strcmp(k, "psk4") || !strcmp(k, "net4_psk"))    str_copy(net_psk_v[2], sizeof(net_psk_v[2]), v);
        else if (!strcmp(k, "carplay_ssid")) str_copy(cp_ssid, sizeof(cp_ssid), v);
        else if (!strcmp(k, "carplay_psk") || !strcmp(k, "carplay_key"))
            str_copy(cp_psk, sizeof(cp_psk), v);
        else if (!strcmp(k, "carplay_band")) {
            if (!strcmp(v, "2.4")) cp_band = 1;
            else if (!strcmp(v, "5")) cp_band = 2;
            else cp_band = 0;
        } else if (!strcmp(k, "carplay_channel")) cp_channel = atoi(v);
        else if (!strcmp(k, "carplay_hidden")) cp_hidden = atoi(v) != 0;
        else if (!strcmp(k, "carplay_max_sta")) cp_max = atoi(v);
        else if (!strcmp(k, "carplay_manufacturer")) str_copy(cp_manufacturer, sizeof(cp_manufacturer), v);
        else if (!strcmp(k, "carplay_model")) str_copy(cp_model, sizeof(cp_model), v);
        else if (!strcmp(k, "carplay_name")) str_copy(cp_name, sizeof(cp_name), v);
        else if (!strcmp(k, "carplay_id")) str_copy(cp_id, sizeof(cp_id), v);
        else if (!strcmp(k, "carplay_btaddr")) str_copy(cp_btaddr, sizeof(cp_btaddr), v);
        /* `ssh` and `mode` are deliberately ignored: importing wifi.txt only
         * stores credentials/AP settings.  Activation (WLAN mode, SSH) is
         * always an explicit user action in the UI, never an import side
         * effect.  ssh_port is accepted as a stored preference only. */
        else if (!strcmp(k, "static_ip")) str_copy(static_ip_v, sizeof(static_ip_v), v);
        else if (!strcmp(k, "static_gw")) str_copy(static_gw_v, sizeof(static_gw_v), v);
        else if (!strcmp(k, "dhcp_probe")) dhcp_probe_v = atoi(v) != 0;
        else if (!strcmp(k, "ssh_port")) ssh_port = atoi(v);
    }

    if (!ssid[0] || strlen(ssid) > 32 || strlen(cp_ssid) > 32) {
        set_msg("WiFi SSIDs must be 1-32 bytes");
        return false;
    }
    for (int i = 0; i < WIFI_NETS_MAX - 1; i++) {
        if (strlen(net_ssid_v[i]) > 32) {
            set_msg("WiFi SSIDs must be 1-32 bytes");
            return false;
        }
    }
    str_copy(g_cfg.ssid, sizeof(g_cfg.ssid), ssid);
    str_copy(g_cfg.psk, sizeof(g_cfg.psk), psk);
    set_net_ssid(1, net_ssid_v[0]);
    set_net_psk(1, net_psk_v[0]);
    set_net_ssid(2, net_ssid_v[1]);
    set_net_psk(2, net_psk_v[1]);
    set_net_ssid(3, net_ssid_v[2]);
    set_net_psk(3, net_psk_v[2]);
    g_cfg.net_count = net_total();
    if (g_cfg.net_count < 1) g_cfg.net_count = 1;
    if (cp_ssid[0]) str_copy(g_cfg.cp_ssid, sizeof(g_cfg.cp_ssid), cp_ssid);
    if (cp_psk[0]) str_copy(g_cfg.cp_psk, sizeof(g_cfg.cp_psk), cp_psk);
    if (cp_band >= 0) g_cfg.cp_band = cp_band;
    if (valid_wifi_channel(cp_channel)) g_cfg.cp_channel = cp_channel;
    if (cp_hidden >= 0) g_cfg.cp_hidden = cp_hidden != 0;
    if (cp_max > 0) g_cfg.cp_max_sta = cp_max;
    if (cp_manufacturer[0]) str_copy(g_cfg.cp_manufacturer, sizeof(g_cfg.cp_manufacturer), cp_manufacturer);
    if (cp_model[0]) str_copy(g_cfg.cp_model, sizeof(g_cfg.cp_model), cp_model);
    if (cp_name[0]) str_copy(g_cfg.cp_name, sizeof(g_cfg.cp_name), cp_name);
    if (cp_id[0]) str_copy(g_cfg.cp_id, sizeof(g_cfg.cp_id), cp_id);
    if (cp_btaddr[0]) str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), cp_btaddr);
    if (ssh_port > 0 && ssh_port < 65536) g_cfg.ssh_port = ssh_port;

    if (!g_cfg.cp_psk[0]) random_psk(g_cfg.cp_psk, sizeof(g_cfg.cp_psk));
    if (g_cfg.cp_max_sta < 1) g_cfg.cp_max_sta = 2;
    normalize_band_channel();

    str_copy(g_cfg.imported_from, sizeof(g_cfg.imported_from), path);
    g_cfg.imported = true;
    if (!config_save()) {
        g_cfg = previous;
        set_msg("WiFi import failed: could not persist credentials");
        return false;
    }

    /* Regenerate the supplicant's own config NOW: it is the file the association
     * actually uses, and an import that only updates config.conf leaves the old key
     * in there - the silent half of the 2026-11-26 WRONG_KEY loop. */
    if (!g_ap_conf_active) ensure_wpa_conf();

    /* The client's fixed address travels with the credentials: written as plain
     * files, because config_save() rewrites config.conf from the struct and would
     * drop them (the same trap that made static_ip ineffective before).  dhcp_probe
     * is a marker file: present = one informational DHCP query per apply. */
    if (static_ip_v[0]) {
        write_file_atomic(APP_DIR "/static_ip", static_ip_v, 0600);
        log_msg("import: static address %s%s%s", static_ip_v,
                static_gw_v[0] ? " gw " : "", static_gw_v[0] ? static_gw_v : "");
    }
    if (static_gw_v[0]) write_file_atomic(APP_DIR "/static_gw", static_gw_v, 0600);
    else unlink(APP_DIR "/static_gw");
    /* A stale fixed address is worse than none: it wins over DHCP (see dhcp_acquire),
     * so a unit carrying a fixed address from an older wifi.txt stays invisible on
     * the hotspot it now joins - dropbear is up, nothing can reach it
     * (2026-11-26).  Importing a list without static_ip now clears it. */
    if (!static_ip_v[0]) {
        if (file_exists(APP_DIR "/static_ip")) {
            unlink(APP_DIR "/static_ip");
            log_msg("import: static address cleared (the file carries no static_ip)");
        }
    }
    if (dhcp_probe_v == 1) write_file_atomic(APP_DIR "/dhcp_probe", "1\n", 0600);
    else if (dhcp_probe_v == 0) unlink(APP_DIR "/dhcp_probe");

    /* Keep a private copy for the UI / later use. */
    char copy[8192];
    if (read_file(path, copy, sizeof(copy)) > 0)
        write_file_atomic(WIFI_TXT_COPY, copy, 0600);

    /* Read the persisted key back.  A silent mismatch here is exactly what cost a
     * day on the car: the supplicant kept answering "SCOURGE-HUB ... reason=WRONG_KEY"
     * while every import reported success (2026-11-26; the stored key was a stale
     * 10-character one, the file carried the right 11).  The stage's wifi_import_fix
     * repairs config.conf, this line makes the bundle prove the result. */
    {
        char saved[8192] = "";
        char want[200] = "";
        snprintf(want, sizeof(want), "psk=%s", g_cfg.psk);
        if (read_file(CONFIG_PATH, saved, sizeof(saved)) > 0 && want[0])
            log_msg("import: key persisted %s (ssid=%s, %d byte key)", strstr(saved, want) ? "ok" : "MISMATCH",
                    g_cfg.ssid, (int)strlen(g_cfg.psk));
        /* The supplicant's file is the one that decides the handshake: say whether it
         * carries the same key (lengths only - never the secret). */
        char conf[8192] = "";
        if (read_file(WPA_CONF, conf, sizeof(conf)) > 0) {
            bool same = strstr(conf, g_cfg.psk) != NULL;
            log_msg("import: supplicant conf key %s (conf %d byte file, key %d bytes)",
                    same ? "matches" : "DIFFERS", (int)strlen(conf), (int)strlen(g_cfg.psk));
        } else {
            log_msg("import: supplicant conf unreadable");
        }
    }

    set_msg("imported WiFi config from %s (ssid=%s, %d network%s)",
            path, g_cfg.ssid, g_cfg.net_count,
            g_cfg.net_count == 1 ? "" : "s");
    return true;
}

static bool import_wifi_path(const char *path)
{
    return parse_wifi_txt(path);
}

static bool import_wifi(void)
{
    char path[512];
    if (!find_usb_file("wifi.txt", path, sizeof(path))) {
        set_msg("wifi.txt not found on USB");
        return false;
    }
    return parse_wifi_txt(path);
}

static bool import_authorized_keys(void)
{
    char path[512];
    if (!find_usb_file("authorized_keys", path, sizeof(path))) {
        set_msg("authorized_keys not found on USB");
        return false;
    }
    char buf[16384];
    if (read_file(path, buf, sizeof(buf)) <= 0) {
        set_msg("cannot read %s", path);
        return false;
    }
    mkdir(SSH_DIR, 0700);
    if (write_file_atomic(SSH_KEYS, buf, 0600) != 0) {
        set_msg("cannot write %s", SSH_KEYS);
        return false;
    }
    set_msg("imported SSH keys from %s", path);
    return true;
}

/* ------------------------------------------------------------------ */
/* Wi-Fi / ConnMan                                                     */
/* ------------------------------------------------------------------ */

static void stop_oem_wifi(void)
{
    sh("systemctl stop supplicantmanager.path 2>/dev/null");
    sh("systemctl stop supplicantmanager.service 2>/dev/null");
    sh("rm -f /tmp/no_unece");

    int pid = pid_by_executable("supplicantmanager");
    if (pid > 0) kill_pid(pid);

    pid = pid_by_cmdline("/rw_data/wifi/entropy.bin");
    if (pid > 0) kill_pid(pid);
}

static bool ensure_connman(void)
{
    if (sh("systemctl is-active --quiet connman.service 2>/dev/null") == 0)
        return true;
    sh("systemctl start connman.service 2>/dev/null");
    for (int i = 0; i < 10; i++) {
        if (sh("systemctl is-active --quiet connman.service 2>/dev/null") == 0)
            return true;
        usleep(300000);
    }
    return false;
}

static bool load_driver(void)
{
    if (iface_present()) return true;

    sh("modprobe cfg80211 2>/dev/null");
    sh("modprobe bcmdhd firmware_path=/lib/firmware/bcmdhd/rtecdc.bin "
       "nvram_path=/lib/firmware/bcmdhd/nvram.txt iface_name=wlan0 2>/dev/null");
    for (int i = 0; i < 10; i++) {
        if (iface_present()) return true;
        usleep(300000);
    }

    sh("insmod " BCMDHD_KO " firmware_path=/lib/firmware/bcmdhd/rtecdc.bin "
       "nvram_path=/lib/firmware/bcmdhd/nvram.txt iface_name=wlan0 2>/dev/null");
    for (int i = 0; i < 10; i++) {
        if (iface_present()) return true;
        usleep(300000);
    }
    return iface_present();
}

/* ------------------------------------------------------------------ */
/* WiFi supplicant                                                     */
/* ------------------------------------------------------------------ */

static bool wpa_ping(void)
{
    if (sh("wpa_cli -p " WPA_CTRL_DIR " -i wlan0 ping 2>/dev/null | grep -q PONG") == 0)
        return true;

    /* A running supplicant with a missing socket is expected while ConnMan
     * removes/recreates wlan0 for AP mode: the per-interface socket is
     * unlinked during teardown and recreated with -O.  Log the socket state
     * (at most once a minute) so the reason is in the console and log bundle;
     * distinguish ENOENT from a permission error in the listing. */
    static int64_t last_log;
    int64_t now = now_ms();
    if (now - last_log > 60000) {
        last_log = now;
        char ls[1024] = "";
        sh_out(ls, sizeof(ls), "ls -la " WPA_CTRL_DIR " 2>&1");
        log_msg("wpa_cli ping failed; ctrl dir: %s", trim(ls));
    }
    return false;
}

/* Process health only: is a supplicant process alive at all?  This is the
 * signal that matters for "do we restart the stack"; a missing per-interface
 * socket on a live process is a transition, not a crash. */
static bool wpa_process_alive(void)
{
#ifdef WIFI_TEST
    if (test_owned_wpa >= 0) return test_owned_wpa != 0;
#endif
    return owned_wpa_pid() > 0;
}

static bool proc_alive(int pid)
{
    char path[64], state[1024];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    if (read_file(path, state, sizeof(state)) <= 0) return false;
    char *end = strrchr(state, ')');
    return end && end[1] == ' ' && end[2] != 'Z' && end[2] != 'X';
}
static bool supplicant_start_ready(int pid, bool child_alive, bool control_pong)
{
    return pid > 1 && child_alive && control_pong;
}

static void close_child_fds(int keep)
{
    DIR *d = opendir("/proc/self/fd");
    if (!d) {
        for (int fd = 3; fd < 1024; fd++) if (fd != keep) close(fd);
        return;
    }
    struct dirent *de;
    int own = dirfd(d);
    while ((de = readdir(d))) {
        int fd = atoi(de->d_name);
        if (fd >= 3 && fd != own && fd != keep) close(fd);
    }
    closedir(d);
}

/* Signal a supplicant and wait for it to exit; escalate to SIGKILL after a
 * bounded timeout.  Only the owner verified by /proc/<pid>/comm is signaled. */
static void stop_wpa_supplicant(void)
{
    int pid = -1;
    char buf[64];
    if (read_file(WPA_PIDFILE, buf, sizeof(buf)) > 0) {
        int p = atoi(trim(buf));
        if (p > 1) {
            char path[64], comm[64];
            snprintf(path, sizeof(path), "/proc/%d/comm", p);
            if (read_file(path, comm, sizeof(comm)) > 0 &&
                !strcmp(trim(comm), "wpa_supplicant") &&
                pid_has_argument(p, "-c" WPA_CONF) && pid_has_argument(p, "-O" WPA_CTRL_DIR))
                pid = p;
        }
    }
    if (pid <= 0) {
        int p = owned_wpa_pid();
        if (p > 0) pid = p;
    }

    if (pid > 0) {
        if (pid_has_argument(pid, "-c" WPA_CONF)) kill(pid, SIGTERM);
        for (int i = 0; i < 20 && proc_alive(pid); i++)
            usleep(100000);
        if (proc_alive(pid)) {
            log_msg("wpa_supplicant pid %d ignored SIGTERM; SIGKILL", pid);
            if (pid_has_argument(pid, "-c" WPA_CONF)) kill(pid, SIGKILL);
            for (int i = 0; i < 10 && proc_alive(pid); i++)
                usleep(100000);
        }
    }
    /* Remove stale endpoints only after the owner is gone, so a replacement
     * instance cannot race a still-shutting-down predecessor. */
    if (pid <= 0 || !proc_alive(pid)) {
        if (pid > 0) waitpid(pid, NULL, WNOHANG);
        sh("rm -f " WPA_CTRL_DIR "/wlan0 2>/dev/null");
        unlink(WPA_PIDFILE);
    }
}

static void ensure_wpa_conf(void)
{
    /* The supplicant is our association owner (ConnMan has no wifi technology
     * here: supplicantmanager is masked, so `connmanctl technologies` lists
     * cellular only).  That means the network blocks have to live in this file,
     * rendered from the same config the UI edits.  Rewrite only when the content
     * changes: a needless write makes the supplicant reload and drop the link. */
    char want[4096] = "";
    size_t at = (size_t)0;
    int n = snprintf(want, sizeof(want),
                     "# SCOURGE generated - do not edit\n"
                     "ctrl_interface=/var/run/wpa_supplicant\n"
                     "ctrl_interface_group=0\n"
                     "update_config=0\n"
                     "ap_scan=1\n");
    if (n < 0) return;
    at = (size_t)n;
    /* Every mode writes the network blocks.  The old rule ("ConnMan owns the
     * networks in client mode, so the file must stay empty") is what kept WiFi
     * dead on this unit: supplicantmanager is masked, so ConnMan has no wifi
     * technology and never adds a network.  The supplicant then associated and
     * immediately dropped the link itself - unit live log 2026-11-23:
     *   wlan0: State: INACTIVE -> ASSOCIATED
     *   wlan0: No network configuration found for the current AP
     *   wlan0: Request to deauthenticate - bssid=... reason=3 locally_generated=1
     * We are the association owner here, so the blocks have to be in this file. */
    for (int i = 0; i < net_total() && at + 320 < sizeof(want); i++) {
        const char *ssid = net_ssid(i);
        const char *psk = net_psk(i);
        if (!ssid[0]) continue;
        bool hex = strlen(psk) == 64;
        for (const char *p = psk; hex && *p; p++)
            if (!isxdigit((unsigned char)*p)) hex = false;
        char esc[256];
        size_t e = 0;
        for (const char *p = ssid; *p && e + 3 < sizeof(esc); p++) {
            if (*p == '"' || *p == '\\') esc[e++] = '\\';
            esc[e++] = *p;
        }
        esc[e] = 0;
        /* Explicit scan_ssid allows a hidden configured network to be discovered
         * by the normal ap_scan=1 scan path.  This is not the unsupported ap_scan=2
         * fixed-BSSID join mode. */
        const char *ssidopt = "\tscan_ssid=1\n";
        if (!psk[0])
            n = snprintf(want + at, sizeof(want) - at,
                         "network={\n\tssid=\"%s\"\n%s\tkey_mgmt=NONE\n\tpriority=%d\n}\n",
                         esc, ssidopt, 10 - i);
        else if (hex)
            n = snprintf(want + at, sizeof(want) - at,
                         "network={\n\tssid=\"%s\"\n%s\tpsk=%s\n\tkey_mgmt=WPA-PSK\n\tpriority=%d\n}\n",
                         esc, ssidopt, psk, 10 - i);
        else
            n = snprintf(want + at, sizeof(want) - at,
                         "network={\n\tssid=\"%s\"\n%s\tpsk=\"%s\"\n\tkey_mgmt=WPA-PSK\n\tpriority=%d\n}\n",
                         esc, ssidopt, psk, 10 - i);
        if (n < 0) break;
        at += (size_t)n;
    }
    char cur[4096] = "";
    read_file(WPA_CONF, cur, sizeof(cur));
    if (strcmp(cur, want) != 0)
        write_file_atomic(WPA_CONF, want, 0600);
}

static bool supplicant_try(const char *driver)
{
    /* One supplicant owns wlan0.  A role change must replace the client's
     * instance before asking nl80211 for another mode; otherwise the second
     * process loses the switch with "Could not configure driver mode" (2026-11-29
     * car log).  Station-to-station retries keep a healthy instance. */
    if (wpa_process_alive() && g_ap_conf_active) {
        log_msg("supplicant handoff: stopping the existing %s instance before launch",
                g_ap_conf_active ? "static-ap" : "client");
        stop_wpa_supplicant();
    }
    /* The static AP writes a mode=2 config; the client list must not replace it. */
    if (!g_ap_conf_active) ensure_wpa_conf();
    sh("mkdir -p /var/run/wpa_supplicant /run/wpa_supplicant 2>/dev/null");
    sh("chmod 755 /var/run/wpa_supplicant 2>/dev/null");
    /* This build has no CONFIG_DEBUG_FILE: -f is rejected.  Do not use -B:
     * daemon(0,0) would redirect output to /dev/null and the log would stay
     * empty, and -P only writes the pid file on the -B daemonize path, so a
     * foreground launch would leave a stale pid file.  Background via the
     * shell and capture $! ourselves.  Do not pass -e /rw_data/wifi/entropy.bin:
     * the OEM supplicant is identified by that cmdline argument in
     * stop_oem_wifi, and our own instance would be killed by mistake.
     *
     * -O is essential: ConnMan removes and recreates wlan0 over D-Bus when
     * switching to AP mode, and the recreated interface gets no config file
     * (conf 'N/A' ctrl_interface 'N/A').  -O overrides ctrl_interface for
     * every new interface, so the control socket survives the transition
     * instead of disappearing with the removed interface. */
    if (g_stop) return false;
    int prior_pid = owned_wpa_pid();
    bool prior_alive = prior_pid > 1 && proc_alive(prior_pid);
    bool prior_control = wpa_ping();
    log_msg("supplicant launch: role=%s driver=%s prior_pid=%d prior_alive=%d prior_control=%s",
            g_ap_conf_active ? "static-ap" : "client",
            driver && *driver ? driver : "default", prior_pid,
            prior_alive ? 1 : 0, prior_control ? "PONG" : "none");
    /* setsid, unlike nohup, removes the persistent radio service from the
     * disposable apply group. Its exact config argument is our ownership
     * marker even if cancellation happens before its PID file is written. */
    pid_t pid = fork();
    if (pid == 0) {
        if (setsid() < 0) _exit(126);
        signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL);
        signal(SIGHUP, SIG_IGN);
        log_cap(WPA_LOG);
        int log = open(WPA_LOG, O_WRONLY | O_CREAT | O_APPEND, 0600);
        int nul = open("/dev/null", O_RDONLY);
        if (log < 0 || nul < 0) _exit(126);
        fchmod(log, 0600);
        dup2(nul, STDIN_FILENO); dup2(log, STDOUT_FILENO); dup2(log, STDERR_FILENO);
        close(log); close(nul);
        char drv[64]; snprintf(drv, sizeof(drv), "-D%s", driver ? driver : "");
        /* -u ONLY in client mode.  There it is the whole point: ConnMan finds the
         * supplicant on D-Bus, powers the wifi technology through it and runs its
         * built-in DHCP - the vendor model, and the only way this unit gets a
         * lease (there is no udhcpc/dhcpcd/dhclient on it at all).  In AP mode we
         * keep the D-Bus handle out: ConnMan would otherwise grab the AP
         * interface and disconnect it. */
        /* No -u, not even in client mode.  The old rule ("ConnMan drives the
         * association in client mode") assumed a ConnMan wifi technology that this
         * unit does not have: supplicantmanager is masked, so ConnMan can add
         * nothing - but with -u it does own the handle, and the 2026-11-26 11:06
         * log shows exactly what it does with it:
         *   GROUP_HANDSHAKE -> COMPLETED
         *   CTRL-EVENT-CONNECTED - Connection to 98:af:65:7a:34:8d completed
         *   [ Disconnect ] wpas_dbus_handler_disconnect
         *   CTRL-EVENT-DISCONNECTED reason=3 locally_generated=1
         * The link was up and ConnMan tore it down a moment later, over and over, so
         * no lease could ever be taken.  Without -u nobody else can disconnect us and
         * our own dhcp_client/statically configured address takes the lease. */
        const char *dbusarg = NULL;
        if (driver && *driver) {
            if (dbusarg)
                execl("/usr/sbin/wpa_supplicant", "wpa_supplicant", dbusarg, drv,
                      "-iwlan0", "-c" WPA_CONF, "-O" WPA_CTRL_DIR, (char *)NULL);
            else
                execl("/usr/sbin/wpa_supplicant", "wpa_supplicant", drv,
                      "-iwlan0", "-c" WPA_CONF, "-O" WPA_CTRL_DIR, (char *)NULL);
        } else {
            if (dbusarg)
                execl("/usr/sbin/wpa_supplicant", "wpa_supplicant", dbusarg,
                      "-iwlan0", "-c" WPA_CONF, "-O" WPA_CTRL_DIR, (char *)NULL);
            else
                execl("/usr/sbin/wpa_supplicant", "wpa_supplicant",
                      "-iwlan0", "-c" WPA_CONF, "-O" WPA_CTRL_DIR, (char *)NULL);
        }
        _exit(127);
    }
    char pidbuf[64]; snprintf(pidbuf, sizeof(pidbuf), "%d\n", (int)pid);
    if (pid <= 0) return false;
    if (pid > 1)
        write_file_atomic(WPA_PIDFILE, pidbuf, 0644);
    log_msg("started wpa_supplicant pid=%d role=%s driver=%s -O%s",
            pid, g_ap_conf_active ? "static-ap" : "client",
            driver ? driver : "default", WPA_CTRL_DIR);

    for (int i = 0; i < 32; i++) {
        bool child_alive = pid > 1 && proc_alive((int)pid);
        bool control_pong = wpa_ping();
        if (supplicant_start_ready((int)pid, child_alive, control_pong)) {
            log_msg("supplicant launch: role=%s requested_pid=%d child_alive=1 control=PONG",
                    g_ap_conf_active ? "static-ap" : "client", (int)pid);
            return true;
        }
        if (!child_alive) {
            if (control_pong)
                log_msg("supplicant launch: child pid=%d exited; ignoring stale control PONG", (int)pid);
            else
                log_msg("supplicant launch: child pid=%d exited before control became ready", (int)pid);
            break;
        }
        usleep(250000);
    }
    log_msg("supplicant launch: role=%s requested_pid=%d child_alive=%d control=none",
            g_ap_conf_active ? "static-ap" : "client", (int)pid,
            pid > 1 && proc_alive((int)pid) ? 1 : 0);
    return false;
}

/* Start the supplicant, and if the D-Bus name is already taken, start it again
 * without -u.  Evidence (unit live log, 2026-11-23): every start died with
 * "dbus: Could not request service name: already registered" /
 * "Failed to initialize wpa_supplicant", so the control socket was never made,
 * wpa_cli could not talk to it and the watchdog restarted it forever - the
 * client never associated in a way that survived.  Without -u we keep the
 * socket and take the lease ourselves (dhcp_acquire), which exists for exactly
 * the case where ConnMan does not hand us one. */
static bool start_wpa_supplicant_args(const char *driver)
{
    g_supp_no_dbus = false;
    if (supplicant_try(driver)) return true;
    char tail[600] = "";
    log_tail(WPA_LOG, tail, sizeof(tail));
    if (!strstr(tail, "already registered") &&
        !strstr(tail, "Failed to initialize wpa_supplicant"))
        return false;
    log_msg("supplicant: the D-Bus name is already taken by another owner; retrying without -u "
            "(ConnMan cannot drive this instance, our own DHCP takes the lease)");
    stop_wpa_supplicant();
    g_supp_no_dbus = true;
    if (!supplicant_try(driver)) return false;
    set_msg("client mode: supplicant runs without the D-Bus name");
    dhcp_acquire();
    return true;
}

static bool ensure_wpa_supplicant(void)
{
    /* A mode=2 AP process may be alive while its old station socket is gone.
     * The AP readiness probe owns that interface; do not let the generic socket
     * grace loop turn an AP attempt back into a station restart. */
    if (g_ap_conf_active && wpa_process_alive()) return true;
    if (wpa_process_alive() && wpa_ping()) return true;
    if (!iface_present()) return false;
    if (!wpa_process_alive() && pid_by_executable("wpa_supplicant") > 0) {
        set_msg("WiFi has a foreign supplicant owner; refusing a second instance");
        return false;
    }

    /* A live process with a missing socket is usually a ConnMan interface
     * transition (AP remove/recreate).  Give the socket a grace period to
     * reappear (the -O override recreates it) before deciding the process is
     * stale; only a dead process or a socket still missing after the grace
     * period justifies a restart. */
    if (wpa_process_alive()) {
        log_msg("wpa_supplicant alive but control socket missing; "
                "waiting for interface recreation");
        for (int i = 0; i < 40; i++) {
            if (wpa_ping()) return true;
            if (!wpa_process_alive()) break;
            usleep(250000);
        }
        if (!wpa_process_alive()) {
            log_msg("wpa_supplicant exited during interface transition");
        } else if (!wpa_ping()) {
            log_msg("control socket still missing after grace; restarting supplicant");
            stop_wpa_supplicant();
            usleep(500000);
        } else {
            return true;
        }
    }

    /* One start with the driver list: wpa_supplicant falls back from
     * nl80211 to wext internally. */
    if (start_wpa_supplicant_args("nl80211,wext")) return true;
    stop_wpa_supplicant();
    log_msg("wpa_supplicant nl80211,wext failed; trying compiled-in default");
    if (start_wpa_supplicant_args(NULL)) return true;

    char tail[256];
    log_tail(WPA_LOG, tail, sizeof(tail));
    if (tail[0])
        set_msg("wpa_supplicant failed: %s", tail);
    else
        set_msg("wpa_supplicant failed to start (no output; see wpa_supplicant.log)");
    return false;
}

/* -1 means unknown/unavailable, not a verified powered-off technology. */
static int wifi_power_state(void)
{
    char buf[8192];
    if (sh_out(buf, sizeof(buf), "connmanctl technologies 2>/dev/null") != 0)
        return -1;
    bool in_wifi = false;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        char *p = trim(line);
        if (!strncmp(p, "/net/connman/technology/", 24)) {
            in_wifi = !strcmp(p + 24, "wifi");
            continue;
        }
        if (!in_wifi) continue;
        if (!strncmp(p, "Powered = ", 10)) {
            if (!strcmp(trim(p + 10), "True")) return 1;
            if (!strcmp(trim(p + 10), "False")) return 0;
            return -1;
        }
    }
    return -1;
}

/* Load the driver, evict the OEM manager, and leave a supplicant under our
 * control.  Used by scan, client connect and CarPlay AP start. */
/* Client mode: ConnMan owns association and DHCP (client_connman_agent feeds it
 * the PSK), so our own supplicant must NOT run.  Two supplicants on one
 * interface is exactly what the unit showed: ConnMan's plugin disconnects the
 * foreign one ("[ Disconnect ] wpas_dbus_handler_disconnect", locally_generated)
 * while ours leaves its control socket dead, so the next status read sees no
 * association and the watchdog re-applies in a loop.  Load the driver, unblock
 * the radio, hand the technology to ConnMan and stop there. */
static bool ensure_station_ready(void)
{
    if (!iface_present() && !load_driver()) {
        set_msg("bcmdhd/wlan0 not available");
        return false;
    }
    sh("rfkill unblock all 2>/dev/null");
    if (g_cfg.mode == MODE_CLIENT) {
        /* OURS owns the interface in client mode.  The vendor pair cannot: this
         * unit's ConnMan has no wifi technology at all ("Method SetProperty ...
         * doesn't exist"), so supplicantmanager's instance associates nothing -
         * but it does take /var/run/wpa_supplicant/wlan0 and kills our supplicant,
         * which the UI log showed as an endless "watchdog: supplicant process gone;
         * re-applying (backoff=15s)" (2026-11-26), with the link never settling.
         * Mask the manager before our supplicant starts, so the fight cannot
         * happen; the PSK comes from wifi.txt and the address from our own
         * dhcp_client / static_ip, so nothing here needs ConnMan. */
        sh("systemctl stop supplicantmanager.path supplicantmanager.service 2>/dev/null");
        sh("systemctl mask supplicantmanager.path supplicantmanager.service 2>/dev/null");
        sh("systemctl daemon-reload 2>/dev/null");
        stop_oem_wifi();
        iface_up();
        log_msg("client: vendor supplicantmanager masked; our supplicant owns wlan0");
        /* ... but "owns" needs an owner: masking the vendor pair leaves NOBODY
         * associated unless our own instance runs.  It was never started here, so
         * from the 2026-11-26 payload on the client had no supplicant at all:
         * /usr/sbin/wpa_supplicant present, pid -1, /var/run/wpa_supplicant empty,
         * wpa_cli blind, every apply ending in "none of the configured network
         * visible" (10:59 run: the diagnostic said exactly that).  Same rule as the
         * AP path: without a control socket there is no client. */
        if (!ensure_wpa_supplicant()) {
            log_msg("client: our supplicant could not be started; the radio stays unowned");
            return false;
        }
        return true;
    }
    stop_oem_wifi();
    if (!ensure_connman())
        log_msg("connman not active; continuing");
    iface_up();
    sh("connmanctl enable wifi 2>/dev/null");
    return true;
}

static bool ensure_wifi_ready(void)
{
    if (!iface_present() && !load_driver()) {
        set_msg("bcmdhd/wlan0 not available");
        return false;
    }
    sh("rfkill unblock all 2>/dev/null");
    if (g_cfg.mode == MODE_CLIENT) {
        /* One owner only: the station path masks the vendor supplicantmanager
         * and starts our own supplicant.  Unmasking the vendor pair here undid
         * that mask and left wpa_cli with an empty control directory. */
        return ensure_station_ready();
    }
    stop_oem_wifi();
    if (!ensure_connman())
        log_msg("connman not active; continuing");
    iface_up();
    /* The static AP launcher starts its own mode=2 supplicant after the vendor
     * channel prime.  Starting a station supplicant here makes two owners compete
     * for wlan0's role switch; the 2026-11-29 car trace ended with "Could not
     * configure driver mode".  Client/scan callers still get the check below. */
    if (g_cfg.mode != MODE_CARPLAY && !ensure_wpa_supplicant())
        return false;
    /* ConnMan has no wifi technology on this unit (the OEM supplicantmanager is
     * masked, so `connmanctl technologies` lists cellular only): waiting for
     * Powered=True could only ever time out, which is the "WiFi technology did
     * not power on" loop the UI showed.  The radio being up is the requirement
     * here; client/scan paths additionally need their own live supplicant. */
    sh("connmanctl enable wifi 2>/dev/null");
    int st = wifi_power_state();
    if (st == 1) {
        if (g_cfg.mode == MODE_CARPLAY) {
            char type[64] = "";
            return iface_type(type, sizeof(type)) && !strcmp(type, "managed");
      }
        sh("wpa_cli -p " WPA_CTRL_DIR " -i wlan0 reconfigure >/dev/null 2>&1");
        return wpa_ping();
    }
    if (st == 0) {
        /* The technology exists and ConnMan refuses to power it: a real failure. */
        set_msg("WiFi technology did not power on");
        return false;
    }
    /* st == -1: there is no wifi technology at all on this unit (the OEM
     * supplicantmanager is masked and ConnMan never creates one).  Waiting for
     * Powered=True here could only time out.  Client/scan paths need a live
     * supplicant; the AP launcher needs only the radio before channel priming. */
    log_msg("connman reports no wifi technology; continuing without it");
    if (g_cfg.mode == MODE_CARPLAY) {
        char type[64] = "";
        if (iface_type(type, sizeof(type)) && !strcmp(type, "managed"))
            return true;
        set_msg("Static AP requires a managed interface before channel priming");
        return false;
    }
    return wpa_ping();
}

static bool decode_control_ssid(char *out, size_t n, const char *value)
{
    size_t at = 0;
    for (const unsigned char *p = (const unsigned char *)value; *p; p++) {
        unsigned char c = *p;
        if (c == '\\') {
            p++;
            if (!*p) return false;
            if (*p == 'x' && p[1] && p[2] && isxdigit(p[1]) && isxdigit(p[2])) {
                char hex[3] = {(char)p[1], (char)p[2], 0};
                c = (unsigned char)strtol(hex, NULL, 16); p += 2;
            } else if (*p == 'n') c = '\n';
            else if (*p == 'r') c = '\r';
            else if (*p == 't') c = '\t';
            else if (*p == '\\' || *p == '"') c = *p;
            else return false;
        }
        if (!c || at + 1 >= n) return false;
        out[at++] = (char)c;
    }
    out[at] = 0;
    return true;
}

static int client_station_net(void)
{
    char buf[2048];
    if (sh_out(buf, sizeof(buf), "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 status 2>/dev/null") != 0)
        return -1;
    bool completed = false, station = false;
    int net = -1;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        if (!strcmp(line, "wpa_state=COMPLETED")) completed = true;
        else if (!strcmp(line, "mode=station")) station = true;
        else if (!strncmp(line, "ssid=", 5)) {
            char actual[80];
            if (decode_control_ssid(actual, sizeof(actual), line + 5)) {
                for (int i = 0; i < WIFI_NETS_MAX; i++)
                    if (net_ssid(i)[0] && !strcmp(actual, net_ssid(i))) { net = i; break; }
            }
        }
    }
    return completed && station ? net : -1;
}

static bool wpa_state_completed(void) { return client_station_net() >= 0; }

/* Visibility/priority chooses a new connection. Health checks must instead
 * inspect the network actually associated, including a lower-priority one. */
static bool find_connected_service(const char *services, char *service, size_t n)
{
    int net = client_station_net();
    return net >= 0 && find_service_psk(services, net_ssid(net),
                                       net_psk(net)[0] ? "_psk" : "_none", service, n);
}

static int channel_to_freq(void)
{
    if (g_cfg.cp_band == 1) {
        int ch = g_cfg.cp_channel;
        if (ch < 1 || ch > 13) ch = 6;
        return 2407 + ch * 5;
    }
    int ch = g_cfg.cp_channel;
    if (!valid_wifi_channel(ch)) ch = 149;
    return 5000 + ch * 5;
}

/* Read-only, shared by startup, teardown, observation, SSH and scanning.
 * A failed command is unknown. Neither a stored identifier nor an IPv4
 * address on its own establishes that wlan0 is broadcasting our AP. */
/* Did the AA probe measure the vendor SDP/RFCOMM exports, and what did it find?
 * The file is shell-style key=value ("sdp_api=true rfcomm_api=true"); accepting the
 * JSON spelling too keeps it usable if that ever changes.  Missing file = not
 * measured, which is different from "measured, absent". */
static void aa_bt_api(bool *sdp, bool *rfcomm, bool *measured)
{
    char json[2048] = "";
    *measured = read_file(AA_BT_API, json, sizeof(json)) > 0;
    *sdp = *measured &&
           (strstr(json, "sdp_api=true") != NULL ||
            strstr(json, "\"sdp_api\":true") != NULL ||
            strstr(json, "\"sdp_api\": true") != NULL);
    *rfcomm = *measured &&
              (strstr(json, "rfcomm_api=true") != NULL ||
               strstr(json, "\"rfcomm_api\":true") != NULL ||
               strstr(json, "\"rfcomm_api\": true") != NULL);
}

/* The static AP's own address.  Defined up here because ap_probe() needs it to
 * tell "the interface still holds the station address" from "the AP owns it". */
/* Owner's country for the regulatory hint: ETSI, so the 5 GHz ranges match the
 * vendor's own ccode=GB and the unit's MICOM country (EU). */
#define WIFI_COUNTRY          "HU"

/* Our own DHCP client (packages/wifi/src/dhcp_client.c, installed by the stage):
 * this image has no udhcpc/dhcpcd/dhclient at all and the busybox has no udhcpc
 * applet, so client mode could only ever use the static fallback. */
#define DHCP_CLIENT_BIN       APP_DIR "/bin/dhcp_client"
/* mDNS advert for _ssh._tcp + <host>.local, so the unit is reachable by name. */
#define MDNS_ADV_BIN          APP_DIR "/bin/mdns_adv"
#define MDNS_ADV_PID          APP_DIR "/mdns_adv.pid"

#define AP_DHCP_IP            "10.42.0.1"

static void ap_probe(ap_probe_t *p)
{
    memset(p, 0, sizeof(*p));
    p->sampled_ms = now_ms();
    p->role = -1;
    p->tether = tethering_state(p->configured_ssid, sizeof(p->configured_ssid));
    char buf[4096], iw_ssid[80] = "", wpa_ssid[80] = "";
    int wpa_role = -1;
    bool completed = false;
    if (!iface_present()) p->role = 0;
    else if (sh_out(buf, sizeof(buf), "iw dev wlan0 info 2>/dev/null") == 0) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            char *s = line;
            while (isspace((unsigned char)*s)) s++;
            if (!strncmp(s, "type ", 5)) {
                const char *type = trim(s + 5);
                p->role = !strcmp(type, "AP") ? 1 : !strcmp(type, "managed") ? 0 : -1;
            }
            if (!strncmp(s, "ssid ", 5) && !decode_control_ssid(iw_ssid, sizeof(iw_ssid), s + 5)) iw_ssid[0] = 0;
        }
    }
    if (sh_out(buf, sizeof(buf), "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 status 2>/dev/null") == 0) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            if (!strcmp(line, "mode=AP")) wpa_role = 1;
            else if (!strcmp(line, "mode=station")) wpa_role = 0;
            else if (!strcmp(line, "wpa_state=COMPLETED")) completed = true;
            else if (!strncmp(line, "ssid=", 5) && !decode_control_ssid(wpa_ssid, sizeof(wpa_ssid), line + 5)) wpa_ssid[0] = 0;
        }
    }
    if ((p->role < 0 || (p->role == 1 && !iw_ssid[0] && wpa_role != 1)) &&
        sh_out(buf, sizeof(buf), "iwconfig wlan0 2>/dev/null") == 0) {
        int role = strstr(buf, "Mode:Master") ? 1 : strstr(buf, "Mode:Managed") ? 0 : -1;
        if (p->role < 0) p->role = role;
        else if (role >= 0 && role != p->role) p->conflict = true;
        char *ssid = strstr(buf, "ESSID:\"");
        if (role == 1 && ssid) {
            ssid += 7;
            char *end = ssid;
            for (; *end; end++) {
                if (*end == '\\' && end[1]) { end++; continue; }
                if (*end == '"') break;
            }
            if (*end == '"') {
                *end = 0;
                if (!decode_control_ssid(iw_ssid, sizeof(iw_ssid), ssid)) iw_ssid[0] = 0;
            }
        }
    }
    p->station = wpa_role == 0 && completed;
    if (p->role < 0 && wpa_role == 1 && completed) p->role = 1;
    p->conflict = p->conflict || (p->role == 1 && p->station) || (p->role == 0 && wpa_role == 1 && completed);
    if (p->role == 1) {
        str_copy(p->ssid, sizeof(p->ssid), iw_ssid[0] ? iw_ssid : wpa_role == 1 ? wpa_ssid : "");
        if (iw_ssid[0] && wpa_role == 1 && wpa_ssid[0] && strcmp(iw_ssid, wpa_ssid)) p->conflict = true;
    }
    if (wlan_ip(p->ip, sizeof(p->ip))) {
        struct in_addr address;
        if (inet_pton(AF_INET, p->ip, &address) != 1 ||
            (ntohl(address.s_addr) >> 24) == 0 || (ntohl(address.s_addr) >> 28) >= 14 ||
            (ntohl(address.s_addr) >> 24) == 127 ||
            (ntohl(address.s_addr) & 0xffff0000U) == 0xa9fe0000U) p->ip[0] = 0;
    } else p->ip[0] = 0;
    char station_ip[64] = "";
    read_file(AP_STATION_IP, station_ip, sizeof(station_ip));
    /* The AP's own address can never be a station address, so a memory file that
     * holds it is poisoned: comparing against it kept a beaconing AP at
     * AP_INTERFACE_UP for ever and the AP was torn down and rebuilt every cycle
     * (2026-11-25 on the car: ap.station-ip = 10.42.0.1, AP up, ssid correct). */
    if (!strcmp(trim(station_ip), AP_DHCP_IP)) station_ip[0] = 0;
    p->state = AP_UNKNOWN;
    if (!p->conflict) {
        /* tether == -1 means "no ConnMan wifi technology to ask" (this unit keeps
         * supplicantmanager masked).  That is not evidence of an AP: with no AP
         * role on the interface the AP is absent, and demanding tether == 0 here
         * left state=AP_UNKNOWN for ever, which blocked every AP start with
         * "station transition/absence not confirmed" (unit log 2026-11-23 19:39:59,
         * state=0 role=0 tether=-1 ip=192.0.2.60). */
        if (p->role == 0 && (p->tether == 0 || p->tether < 0)) p->state = AP_ABSENT;
        else if (p->role == 1) {
            p->state = AP_INTERFACE_UP;
            if (!strcmp(p->ssid, g_cfg.cp_ssid) && p->ip[0] && strcmp(p->ip, trim(station_ip)))
                p->state = AP_READY;
        }
    }
    if (now_ms() - p->sampled_ms > 6000) p->state = AP_UNKNOWN;
}

static void ap_evidence(const char *stage, const ap_probe_t *p)
{
    /* Deliberately do not log raw technologies/status/CLI output (keys). */
    char actual[512], configured[512];
    json_escape(actual, sizeof(actual), p->ssid);
    json_escape(configured, sizeof(configured), p->configured_ssid);
    log_msg("AP stage=%s mono_ms=%lld state=%d role=%d tether=%d actual_ssid=%s configured_ssid=%s ip=%s station=%d conflict=%d",
            stage, (long long)p->sampled_ms, p->state, p->role, p->tether,
            actual, configured, p->ip, p->station, p->conflict);
}

/* Call only for an explicit stop or after actual absence, never as a
 * response to Tethering=False on an otherwise working AP. */
/* True when wlan0 reports a managed station: no AP is running on it.  Used as
 * the teardown proof when ConnMan, which used to own `tether wifi off`, has no
 * wifi technology at all on this unit. */
static bool iw_type_managed(void)
{
    char info[2048];
    return sh_out(info, sizeof(info), "iw dev wlan0 info 2>/dev/null") == 0 &&
           strstr(info, "type managed") != NULL;
}
static bool ap_disable(bool explicit_stop)
{
    if (!explicit_stop) {
        ap_probe_t before;
        ap_probe(&before);
        if (before.role != 0 || before.conflict || now_ms() - before.sampled_ms > 6000) {
            ap_evidence("late-AP-before-teardown", &before);
            return false;
        }
    }
    /* No AP running and wlan0 already a managed station?  Then the interface
     * bounce below must be skipped: it dropped the association on every apply -
     * the link came up between watchdog ticks and was killed again before it
     * could take a lease.  The tether call stays: it is what tells ConnMan to
     * stop offering an AP, and skipping it used to break the AP contract. */
    bool already_ok = false;
    {
        ap_probe_t quick;
        ap_probe(&quick);
        /* ConnMan has no wifi technology on this unit, so the tether field is
         * -1 (unknown) and the probe can never report AP_ABSENT - the teardown
         * then stayed "unconfirmed" forever and the CarPlay AP was refused before
         * it even started (unit live log 2026-11-23 17:28:46: state=0 role=0
         * tether=-1).  Role 0 (no AP role) with a managed station and no
         * configured AP ssid IS the absence proof. */
        already_ok = (quick.state == AP_ABSENT ||
                      (quick.role == 0 && quick.tether < 0 && !quick.configured_ssid[0])) &&
                     iw_type_managed();
    }
    int rc = sh("connmanctl tether wifi off 2>/dev/null");
    /* Our own teardown: with no ConnMan wifi technology, `tether wifi off` is a
     * no-op, so the AP stayed up and client mode reported "AP teardown not
     * confirmed".  Stop the AP daemons and bounce the interface - but only when
     * an AP is actually present (see the fast path above). */
    if (!already_ok) {
        sh("killall hostapd dnsmasq 2>/dev/null");
        sh("ip link set wlan0 down 2>/dev/null");
        usleep(700000);
        sh("ip link set wlan0 up 2>/dev/null");
    }
    int absent = 0;
    int64_t deadline = now_ms() + 6000;
    ap_probe_t p;
    for (int i = 0; i < 14 && !g_stop && now_ms() < deadline; i++) {
        ap_probe(&p);
        /* Proof of absence: the AP probe says gone, or the interface is a
         * managed station again.  ConnMan owns nothing here, so its tether
         * command cannot be the only evidence. */
        if (p.state == AP_ABSENT || iw_type_managed() ||
            (p.role == 0 && p.tether < 0 && !p.configured_ssid[0])) {
            if (++absent >= 2) return true;
        } else absent = 0;
        usleep(500000);
    }
    log_msg("AP teardown unconfirmed (command rc=%d)", rc);
    return false;
}

static bool client_disconnect(void);

static bool ap_remember_station(const ap_probe_t *p)
{
    /* Never remember the AP's own address as "the station address we found before
     * the AP took over": ap_probe() compares the live address against this file to
     * tell "still on the station" from "the AP owns the interface", so recording
     * 10.42.0.1 poisoned it and every later AP looked like a station link
     * (2026-11-25: ap.station-ip held 10.42.0.1, the AP was beaconing with the
     * right SSID and address, and ap_probe still reported AP_INTERFACE_UP, so
     * ap_wait_ready timed out and the AP was torn down again and again). */
    if (!p->station || !p->ip[0]) return true;
    if (!strcmp(p->ip, AP_DHCP_IP)) return true;
    return write_file_atomic(AP_STATION_IP, p->ip, 0600) == 0;
}

typedef enum { AP_WAIT_READY, AP_WAIT_NEVER, AP_WAIT_PENDING, AP_WAIT_LOST, AP_WAIT_UNKNOWN } ap_wait_t;

static ap_wait_t ap_wait_ready(bool seen, ap_probe_t *last)
{
    int ready = 0, absent = 0, lost = 0, station_polls = 0;
    bool reconciled = false;
    int64_t deadline = now_ms() + 30000;
    for (int i = 0; i < 62 && !g_stop && now_ms() < deadline; i++) {
        ap_probe(last);
        if (last->role == 1) seen = true;
        if (last->station) {
            if (!reconciled) {
                if (!ap_remember_station(last) || !client_disconnect()) return AP_WAIT_UNKNOWN;
                reconciled = true;
                log_msg("AP startup: unexpected station association reconciled through ConnMan");
            } else if (++station_polls >= 10) return AP_WAIT_UNKNOWN;
        }
        if (last->state == AP_READY) {
            if (++ready >= 3) {
                if (last->tether == 0) ap_evidence("ready-tether-property-disagreement", last);
                else if (last->tether < 0) ap_evidence("ready-connman-unavailable", last);
                return AP_WAIT_READY;
            }
        } else ready = 0;
        if (last->state == AP_ABSENT) absent++; else absent = 0;
        if (seen && last->role == 0 && !last->conflict) {
            if (++lost >= 3) return AP_WAIT_LOST;
        } else lost = 0;
        usleep(500000);
    }
    if (g_stop) return AP_WAIT_UNKNOWN;
    if (seen) return last->role == 1 ? AP_WAIT_PENDING : AP_WAIT_UNKNOWN;
    return absent >= 2 ? AP_WAIT_NEVER : AP_WAIT_UNKNOWN;
}

/* The vendor refuses the tether request itself ("AP tether request ...
 * rejected=1"), which is not a permission problem and not a frequency
 * problem.  Re-applying the AP every 60 s then only produced an apply loop
 * that never let SSH run: the on-car bundle wifi_logs_20261124210007 showed
 * mode=carplay, aa_ap=true, applying=true, ap_active=false, ssh_active=false
 * and one "watchdog: CarPlay AP down; re-applying (backoff=60s)" per minute,
 * while wlan0 held a station address (192.0.2.60) the whole time.  Remember
 * the refusal, stop demanding the AP for a cooldown, and keep the box
 * reachable as a station. */
static bool tether_rejected_active(void)
{
    return g_tether_rejected && g_tether_rejected_ms &&
           now_ms() - g_tether_rejected_ms < TETHER_REJECT_COOLDOWN_MS;
}

/* ------------------------------------------------------------------ */
/* Static access point: our own DHCP server                            */
/*                                                                     */
/* ConnMan's tether - the only AP route this daemon had - is refused by */
/* the vendor on this unit (rc=0, rejected=1, measured for hours on     */
/* 2026-11-25), so an AP has to be a static wpa_supplicant AP. That     */
/* needs a DHCP server, which packages/common/ap_dhcpd.inc is: the      */
/* behaviour-identical extraction of Wifi1b's proven w2_dhcpd_run().    */
/* ------------------------------------------------------------------ */
/* Defined early: ap_probe() below needs it to tell the AP's own address from a
 * remembered station address. */
#define AP_DHCP_CIDR          "10.42.0.1/24"
#define AP_DHCP_NETMASK       "255.255.255.0"
#define AP_DHCP_BROADCAST     "10.42.0.255"
#define AP_DHCP_POOL_FIRST    10
#define AP_DHCP_POOL_LAST     200
#define AP_DHCP_LEASE_FILE    APP_DIR "/dhcp.leases"
#define AP_DHCP_PID_FILE      APP_DIR "/dhcpd.pid"
#define AP_DHCP_LOG_FILE      APP_DIR "/dhcpd.log"
#define AP_DHCP_PROC_NAME     "wifi_dhcpd"
#include "../../common/ap_dhcpd.inc"

static void apd_ops_log(const char *line) { log_msg("%s", line); }
static int apd_ops_run(const char *cmd) { return sh("%s", cmd); }
static bool apd_ops_stop(void) { return g_stop != 0; }
static const ap_dhcp_ops_t g_apd_ops = { apd_ops_log, apd_ops_run, apd_ops_stop };

/* The AP owns 10.42.0.1/24.  When the mode switches back to client that address can
 * survive on wlan0, and then every "is there an address?" check says yes: the
 * 2026-11-25 test AP left it behind, the client path skipped the static lease, and
 * the box sat on 10.42.0.1 with no route to the home network (SSH lost, the WiFi
 * page showing 10.42.0.1 on the client tab).  A STATION address is any IPv4 on
 * wlan0 that is not the AP's own. */
static bool wlan_ip_station(char *out, size_t n)
{
    char ip[64] = "";
    if (!wlan_ip(ip, sizeof(ip))) return false;
    if (!strcmp(ip, AP_DHCP_IP)) return false;
    if (out && n) snprintf(out, n, "%s", ip);
    return true;
}


static bool ssid_same(const char *a, const char *b);
static bool carplay_fw_open(void);
static void carplay_fw_close(void);

/* Static AP config for the vendor wpa_supplicant: the same shape Wifi1b uses,
 * because that is the proven AP route on this unit.  The extra carplay_* fields
 * are what the patched supplicant advertises; in Android Auto mode the AP is not
 * advertised as CarPlay, so they only carry identity. */
static void conf_quote(char *dst, size_t n, const char *src)
{
    size_t j = 0;
    if (!n) return;
    for (const char *p = src ? src : ""; *p && j + 3 < n; p++) {
        if (*p == '\\' || *p == '"') dst[j++] = '\\';
        dst[j++] = *p;
    }
    dst[j] = 0;
}

/* The AP's BSSID is the wlan0 MAC: a host access point has no upstream BSSID to
 * report, and the phone checks the two against each other in the WPP info
 * response.  Canonical form is uppercase, colon separated. */
static bool wlan_mac_text(char *out, size_t n)
{
    if (out && n) out[0] = 0;
    char raw[64] = "";
    if (read_file("/sys/class/net/wlan0/address", raw, sizeof(raw)) <= 0) return false;
    size_t at = 0;
    for (const char *p = trim(raw); *p && at + 1 < n; p++) {
        char c = *p;
        if (c == '\n' || c == '\r' || c == ' ') break;
        if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 'A');
        out[at++] = c;
    }
    out[at] = 0;
    /* Sanity: 6 groups of 2 hex digits.  A malformed read is not evidence. */
    if (at != 17) { out[0] = 0; return false; }
    for (int i = 0; i < 17; i++) {
        char c = out[i];
        if (i % 3 == 2) { if (c != ':') { out[0] = 0; return false; } continue; }
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) { out[0] = 0; return false; }
    }
    return true;
}

/* Write the endpoint the AA bootstrap announces.  AA role only: a CarPlay or
 * plain AP has no consumer for it, and the file holds the key. */
static bool write_aa_endpoint(void)
{
    if (ap_role() != AP_PURPOSE_AA) {
        unlink(AA_ENDPOINT);
        return false;
    }
    char bssid[32] = "";
    if (!wlan_mac_text(bssid, sizeof(bssid))) {
        log_msg("aa endpoint: wlan0 MAC unavailable; the bootstrap will refuse to start");
        unlink(AA_ENDPOINT);
        return false;
    }
    if (!g_cfg.cp_ssid[0] || !g_cfg.cp_psk[0]) return false;
    char buf[1024];
    int len = snprintf(buf, sizeof(buf),
                       "ssid=%s\nkey=%s\nbssid=%s\naddress=%s\nport=%u\nchannel_mhz=%d\n",
                       g_cfg.cp_ssid, g_cfg.cp_psk, bssid, AP_DHCP_IP,
                       (unsigned)AA_AP_PORT_DEFAULT, channel_to_freq());
    if (len <= 0 || (size_t)len >= sizeof(buf)) return false;
    if (write_file_atomic(AA_ENDPOINT, buf, 0600) != 0) {
        memset(buf, 0, sizeof(buf));
        log_msg("aa endpoint: cannot write %s", AA_ENDPOINT);
        return false;
    }
    memset(buf, 0, sizeof(buf));
    log_msg("aa endpoint: written for %s bssid=%s", g_cfg.cp_ssid, bssid);
    return true;
}

static bool write_ap_conf(void)
{
    char ssid[512], psk[512], name[512];
    conf_quote(ssid, sizeof(ssid), g_cfg.cp_ssid);
    conf_quote(psk, sizeof(psk), g_cfg.cp_psk);
    conf_quote(name, sizeof(name), g_cfg.cp_name[0] ? g_cfg.cp_name : g_cfg.cp_ssid);
    int freq = channel_to_freq();
    /* The AP mode is shared, but the vendor app_info flag is NOT: 1 advertises a
     * CarPlay AP. The Android Auto button used this same config with app_info=1,
     * making the phone/car enter CarPlay even though carplay_ie_off() ran. */
    ap_purpose_t role = ap_role();
    /* app_info=1 marks the AP as CarPlay to the vendor supplicant.  Only the
     * CarPlay role may claim that identity. */
    int app_info = role == AP_PURPOSE_CARPLAY ? 1 : 0;
    log_msg("static AP: config role=%s app_info=%d ssid=%s channel=%d frequency=%d hidden=%d max_sta=%d",
            ap_role_name(role), app_info, g_cfg.cp_ssid,
            g_cfg.cp_channel, freq, g_cfg.cp_hidden ? 1 : 0, g_cfg.cp_max_sta);
    /* An EMPTY value is a parse error for the vendor parser, and it takes the whole
     * config with it: "Line 10: failed to parse 'carplay_id='." then "Failed to read
     * or parse configuration" then "Failed to add interface wlan0" - so the static AP
     * could never start, on any bundle, while the id was unset (2026-11-21..25 logs).
     * Omit the key instead of writing an empty one; the vendor default applies. */
    char id_line[256] = "";
    if (g_cfg.cp_id[0]) snprintf(id_line, sizeof(id_line), "carplay_id=%s\n", g_cfg.cp_id);
    else log_msg("static AP: carplay_id is empty; the key is left out of the config");
    char buf[8192];
    snprintf(buf, sizeof(buf),
             "# wifi_daemon static AP (vendor wpa_supplicant AP mode)\n"
             "ctrl_interface=" WPA_CTRL_DIR "\n"
             "ctrl_interface_group=0\n"
             "update_config=0\n"
             "ap_scan=2\n"
             "beacon_int=100\n"
             "max_num_sta=%d\n"
             "app_info=%d\n"
             "carplay_name=\"%s\"\n"
             "%s"
             "manufacturer=\"%s\"\n"
             "model_name=\"%s\"\n"
             "model_number=\"260128\"\n"
             "device_name=\"%s\"\n"
             "network={\n"
             "    ssid=\"%s\"\n"
             "    mode=2\n"
             "    frequency=%d\n"
             "    key_mgmt=WPA-PSK\n"
             "    proto=RSN\n"
             "    pairwise=CCMP\n"
             "    group=CCMP\n"
             "    psk=\"%s\"\n"
             "    auth_alg=OPEN\n"
             "    ignore_broadcast_ssid=%d\n"
             "}\n",
             g_cfg.cp_max_sta, app_info, name, id_line, g_cfg.cp_manufacturer,
             g_cfg.cp_model, name, ssid, freq, psk, g_cfg.cp_hidden ? 1 : 0);
    mkdir(APP_DIR, 0755);
    if (write_file_atomic(WPA_CONF, buf, 0600) != 0) {
        set_msg("Static AP: cannot write the supplicant config");
        return false;
    }
    return true;
}

/* Static AP: our own wpa_supplicant AP plus our own DHCP server.  The sequence
 * is Wifi1b's, step for step, so the two AP routes cannot drift apart:
 *   validate -> 5 GHz regulatory domain -> AP config -> iface up -> supplicant
 *   -> static address -> readiness -> DHCP -> owned firewall rules.
 * Band policy follows the purpose: an Android Auto bootstrap must be 5 GHz (the
 * phone only joins a 5 GHz AP), SSH does not care and benefits from the 2.4 GHz
 * channel-6 retry. */
static bool ap_dhcpd_ensure(void)
{
#ifdef WIFI_TEST
    if (test_dhcpd_ok >= 0) return test_dhcpd_ok != 0;
#endif
    return apd_dhcpd_start(&g_apd_ops);
}

/* FullMAC firmware refuses to beacon on a 5 GHz channel that cfg80211's regdomain
 * calls world (00): the supplicant's own set-channel fails with
 * "nl80211: Failed to set channel (freq=5180): -22 (Invalid argument)".  The vendor
 * tool has no such problem - measured on the car 2026-11-25 with a second run of the
 * forcing test:
 *   ch149: "wl chanspec 149/20" -> "Chanspec set to 0xd095", then the supplicant
 *          took wlan0 to "type AP" with "ssid SCOURGE-TEST" (beaconing);
 *   ch36 : "wl: Bad Channel" - ch36..48 are NOT in the firmware channel table
 *          (1-13 + 149,153,157,161,165), so that channel cannot be used here at all;
 *   ch6  : works (control).
 * So a 5 GHz AP needs the vendor chanspec set before the supplicant starts, and it
 * must be a channel the firmware knows. */
#define AP_VENDOR_FALLBACK_CHANNEL 149
/* Fill out with the interface type from "iw dev wlan0 info" and say whether it is
 * AP.  Used to log every step of the prime: the 2026-11-25 run showed the chanspec
 * being accepted ("Chanspec set to 0xd095") and the interface still managed right
 * afterwards, so the next bundle has to show WHICH step loses the AP role. */
static bool iface_type(char *out, size_t n)
{
    if (out && n) out[0] = 0;
    char t[256] = "";
    if (sh_out(t, sizeof(t), "iw dev wlan0 info 2>/dev/null") != 0) return false;
    const char *p = strstr(t, "type ");
    if (!p) return false;
    p += 5;
    size_t i = 0;
    while (*p && *p != '\n' && *p != ' ' && *p != '\t' && n && i + 1 < n) out[i++] = *p++;
    if (out && n) out[i] = 0;
    return out && out[0] != 0;
}

static bool iface_type_is_ap(char *out, size_t n)
{
    char type[64] = "";
    if (!iface_type(type, sizeof(type))) return false;
    if (out && n) str_copy(out, n, type);
    return !strcmp(type, "AP");
}

static void prime_step_log(const char *step)
{
    char t[64] = "";
    iface_type_is_ap(t, sizeof(t));
    log_msg("static AP: prime %s -> type %s", step, t[0] ? t : "(unknown)");
}

static int vendor_channel_prime(int channel)
{
    if (channel < 32) return channel;   /* 2.4 GHz needs none of this */
    /* Sequence measured on the car 2026-11-25 (ap5_manual.txt): this exact order
     * makes the interface beacon on 5745 MHz with the daemon's own AP config
     * ("nl80211: Set freq 5745 ... Set beacon (beacon_set=0) ... CTRL-EVENT-CONNECTED").
     * The differences from what the daemon did before are what mattered:
     *   - "wl ap 1" does NOTHING here (rc=0, the type stays managed), so it is gone;
     *   - the channel is set while the interface is DOWN;
     *   - the AP role is taken with "iw ... set type __ap" (the only call that works)
     *     while still down, and only then is the interface brought up.  Setting the
     *     type after the up left the driver in a state where the supplicant's own
     *     AP switch failed and the attempt ended with role=0. */
    char out[256] = "";
    sh("wl -i wlan0 down 2>/dev/null");
    prime_step_log("after down");
    char cmd[160];
    snprintf(cmd, sizeof(cmd), "wl -i wlan0 chanspec %d/20 2>&1", channel);
    int rc = sh_out(out, sizeof(out), cmd);
    if (rc != 0 || strstr(out, "Bad Channel")) {
        log_msg("static AP: vendor refused channel %d (%s); using %d",
                channel, trim(out), AP_VENDOR_FALLBACK_CHANNEL);
        channel = AP_VENDOR_FALLBACK_CHANNEL;
        snprintf(cmd, sizeof(cmd), "wl -i wlan0 chanspec %d/20 2>&1", channel);
        sh_out(out, sizeof(out), cmd);
    }
    log_msg("static AP: vendor chanspec %d -> %s", channel, trim(out));
    prime_step_log("after chanspec");
    sh("iw dev wlan0 set type __ap 2>/dev/null");
    prime_step_log("after iw set type __ap (down)");
    sh("ip link set wlan0 up 2>/dev/null");
    prime_step_log("after up");
    char t[64] = "";
    if (!iface_type_is_ap(t, sizeof(t))) {
        /* Last resort: take the role again on the live interface. */
        sh("iw dev wlan0 set type __ap 2>/dev/null");
        prime_step_log("after iw set type __ap (up)");
    }
    return channel;
}

static bool ap_start_static(void)
{
    if (!g_cfg.cp_ssid[0] || strlen(g_cfg.cp_ssid) > 32 ||
        strlen(g_cfg.cp_psk) < 8 || strlen(g_cfg.cp_psk) > 63) {
        set_msg("Static AP requires a 1-32 byte SSID and an 8-63 character key");
        return false;
    }
    ap_purpose_t role = ap_role();
    bool aa = role == AP_PURPOSE_AA;
    ap_probe_t p;
    ap_probe(&p);
    if (p.state == AP_READY && ssid_same(p.ssid, g_cfg.cp_ssid) && wpa_process_alive()) {
        if (!ap_dhcpd_ensure()) {
            set_msg("Static AP: DHCP server did not start");
            return false;
        }
        if (!carplay_fw_open())
            log_msg("static AP: owned firewall rules could not be installed");
        set_msg("AP running (static, SSID=%s, %d MHz, DHCP %s .%d-.%d)",
                p.ssid, channel_to_freq(), AP_DHCP_IP, AP_DHCP_POOL_FIRST, AP_DHCP_POOL_LAST);
        return true;
    }
    if (!ensure_wifi_ready()) {
        set_msg("Static AP: WiFi stack not ready");
        return false;
    }
    /* 5 GHz needs a regulatory domain: the vendor supplicant config has no
     * country= field, and "country 00" (world) forbids beaconing there.  HU is the
     * owner's country (ETSI, same 5 GHz ranges as the vendor's own ccode=GB).
     *
     * On this unit (kernel 4.1.27) the cfg80211 hint cannot work at all: 4.1 hands
     * the regdomain request to CRDA, a userspace daemon this image does not have,
     * so "iw reg get" stays country 00 however the module parameter is set (the
     * signed regulatory.db is only read from 4.15 on, and it is inert here).  The
     * lever that actually decides the band is the vendor firmware country below:
     * measured 2026-11-25, "wl -i wlan0 country" DE -> HU (HU/0 HUNGARY).  Both are
     * attempted and both answers are logged, so the next bundle says which one the
     * radio obeyed. */
    if (sh("iw reg set " WIFI_COUNTRY " 2>/dev/null") == 0)
        log_msg("static AP: regulatory domain " WIFI_COUNTRY " requested");
    else log_msg("static AP: iw reg set " WIFI_COUNTRY " failed; 5 GHz may be rejected");
    {
        char wl[256] = "";
        int rc = sh_out(wl, sizeof(wl), "wl -i wlan0 country " WIFI_COUNTRY " 2>&1");
        log_msg("static AP: vendor country set rc=%d %s", rc, rc == 0 ? "" : "(wl missing or refused)");
        if (rc == 0) {
            char now[256] = "";
            if (sh_out(now, sizeof(now), "wl -i wlan0 country 2>&1") == 0)
                log_msg("static AP: vendor country now '%s'", trim(now));
        }
    }
    /* Answer the hint we just made.  On 4.1 cfg80211 hands a regulatory request to
     * CRDA - a userspace daemon this image does not have - so "iw reg set" alone
     * leaves the radio on country 00 and the 5 GHz AP cannot beacon.  The bundle
     * installs the stand-in at /rw_data/wifi/regd (same NL80211_CMD_SET_REG CRDA
     * sent) and its service runs after the daemon, but the AP path never called it:
     * the only verdict on record was the install-time one ("set-reg-rejected"), taken
     * before the driver was even loaded.  Call it here, with the wiphy up, and log
     * what cfg80211 answers. */
    if (access(APP_DIR "/regd", X_OK) == 0) {
        char rg[512] = "";
        /* iw reg set above already queued a hint. The default regd --once
         * trigger queues it again, then waits for a uevent that its newly
         * opened listener can miss; that 4 s wait plus netlink readback
         * exceeded sh_out's 8 s command budget on-car. Send the CRDA-shaped
         * SET_REG directly, with bounded netlink waits and room to finish. */
        int rc = sh_out_to(12000, rg, sizeof(rg),
                           APP_DIR "/regd --once --no-trigger --country " WIFI_COUNTRY " --timeout 2000 2>&1");
        log_msg("static AP: regd --once rc=%d %s", rc,
                rc == 0 ? "applied (a CRDA answer, from our own database)" : trim(rg));
    } else {
        log_msg("static AP: no %s/regd on the unit - the CRDA hint stays unanswered, so 5 GHz cannot beacon unless the driver sets its own country", APP_DIR);
    }
    /* Verify it, do not assume it: a FullMAC driver may keep its firmware/NVRAM
     * country and ignore the request.  With "country 00" every 5 GHz range is
     * PASSIVE-SCAN (measured: 5745/5765 MHz at 0.0 dBm), so an AP there cannot
     * beacon and the readiness wait can only time out.  Logging the answer here
     * is what tells the next bundle which of the two happened. */
    {
        char reg[512] = "";
        if (sh_out(reg, sizeof(reg), "iw reg get 2>/dev/null") == 0) {
            char country[64] = "unknown";
            char *line = strstr(reg, "country ");
            if (line) {
                line += 8;
                size_t n = strcspn(line, ":\n");
                if (n >= sizeof(country)) n = sizeof(country) - 1;
                memcpy(country, line, n);
                country[n] = 0;
            }
            log_msg("static AP: regdom after set = '%s' (" WIFI_COUNTRY " expected; 00 = world, no 5 GHz beacons)", country);
        }
    }
    apd_dhcpd_stop();
    apd_iface_flush(&g_apd_ops);
    /* Release the station owner before taking the AP role.  The 2026-11-29
     * trace started the AP supplicant while the station instance still held
     * wlan0; stop here as well as in supplicant_try so the mode prime itself is
     * exclusive and a later fork failure cannot leave the two owners alive. */
    if (wpa_process_alive()) {
        log_msg("static AP: stopping station supplicant before channel prime");
        stop_wpa_supplicant();
    }

    for (int attempt = 0; attempt < (aa ? 1 : 2) && !g_stop; attempt++) {
        if (attempt) {
            g_cfg.cp_band = 1;
            g_cfg.cp_channel = 6;
            config_save();
            log_msg("static AP: retrying on 2.4 GHz channel 6 (%s role)", ap_role_name(role));
        }
        /* The vendor chanspec must be in place IMMEDIATELY before the supplicant
         * starts: set earlier in the sequence it was lost again (measured
         * 2026-11-25, ch149: "vendor chanspec 149 -> Chanspec set to 0xd095" in the
         * log, and the probe still found role=0 - the interface had gone back to
         * managed).  5 GHz also gets nl80211 only: the wext fallback cannot hold an
         * AP role, and the working manual run used -Dnl80211. */
        bool is5 = channel_to_freq() >= 5000;
        if (is5) {
            int primed = vendor_channel_prime(g_cfg.cp_channel);
            if (primed != g_cfg.cp_channel) {
                g_cfg.cp_channel = primed;
                config_save();
                if (!write_ap_conf()) return false;
            }
            char t[128] = "";
            if (sh_out(t, sizeof(t), "iw dev wlan0 info 2>/dev/null | grep -m1 type") == 0)
                log_msg("static AP: iface after prime: %s", trim(t));
        }
        if (!write_ap_conf()) return false;
        g_ap_conf_active = true;
        /* The address goes on BEFORE the supplicant starts.  The manual sequence that
         * provably beacons did it in this order (prime -> ip addr -> supplicant), while
         * the daemon added it afterwards, and its "ip link set wlan0 up" then hit an
         * interface whose type the driver was still switching - the supplicant ended
         * up as a station and the attempt failed with role=0 even though the prime had
         * just reported "type AP" (2026-11-26 06:18 log). */
#ifdef WIFI_TEST
        bool pre_ip_ok = test_static_ip_ok >= 0 ? test_static_ip_ok != 0
                                                : apd_iface_set_static(&g_apd_ops);
#else
        bool pre_ip_ok = apd_iface_set_static(&g_apd_ops);
#endif
        if (!pre_ip_ok) {
            g_ap_conf_active = false;
            set_msg("Static AP: cannot assign " AP_DHCP_IP);
            return false;
        }
        /* Log and, if needed, re-assert the type immediately before the exec: the
         * prime reports "type AP" and the attempt still ends with role=0, so the
         * question is whether the role survives write_ap_conf + the address add.
         * 2026-11-26 07:07: "iface after prime: type AP" then ap_state=1 (absent). */
        {
            char t[64] = "";
            if (!iface_type_is_ap(t, sizeof(t))) {
                log_msg("static AP: type before exec was '%s'; setting __ap again", t[0] ? t : "?");
                sh("iw dev wlan0 set type __ap 2>/dev/null");
                sh("ip link set wlan0 up 2>/dev/null");
            } else {
                log_msg("static AP: type before exec: %s", t);
            }
        }
          /* The fixture bypasses the real fork/exec and controls the launcher
           * outcome. Production always goes through the one-owner handoff. */
          bool started = false;
#ifdef WIFI_TEST
          started = test_supplicant_ok;
#endif
          if (!started)
              started = supplicant_try(is5 ? "nl80211" : "nl80211,wext");
        if (!started) {
            char tail[384] = "";
            /* Last event line, not a key-bearing final line.  copy_event_log's
             * credential filter is deliberately separate; use it here too. */
            log_tail(WPA_LOG, tail, sizeof(tail));
            if (credential_line(tail)) {
                FILE *in = fopen(WPA_LOG, "r");
                char line[1024]; tail[0] = 0;
                if (in) {
                    while (fgets(line, sizeof(line), in)) {
                        if (credential_line(line)) continue;
                        if (strstr(line, "nl80211:") || strstr(line, "Failed") ||
                            strstr(line, "CTRL-EVENT-") || strstr(line, "AP-")) {
                            char *nl = strchr(line, '\n');
                            if (nl) *nl = 0;
                            str_copy(tail, sizeof(tail), line);
                        }
                    }
                    fclose(in);
                }
            }
            char role[64] = "";
            iface_type(role, sizeof(role));
              log_msg("static AP: supplicant start failed; type=%s wpa_log=%s",
                    role[0] ? role : "unknown", tail[0] ? tail : "(empty)");
            g_ap_conf_active = false;
            stop_wpa_supplicant();
            set_msg("Static AP: wpa_supplicant failed to start%s%s",
                    tail[0] ? " - " : "", tail[0] ? tail : "");
            return false;
        }
        /* The address was already assigned before the supplicant start (see above);
         * re-adding it here is a no-op that keeps the "wlan0 is up" invariant. */
        {
            char ipnow[64] = "";
            if (!wlan_ip(ipnow, sizeof(ipnow)) && !apd_iface_set_static(&g_apd_ops)) {
                g_ap_conf_active = false;
                stop_wpa_supplicant();
                set_msg("Static AP: cannot assign " AP_DHCP_IP);
                return false;
            }
        }
        ap_wait_t w = ap_wait_ready(false, &p);
        if (w == AP_WAIT_READY) {
            if (!ap_dhcpd_ensure()) {
                stop_wpa_supplicant();
                apd_iface_flush(&g_apd_ops);
                g_ap_conf_active = false;
                set_msg("Static AP: DHCP server did not start; AP not reported ready");
                return false;
            }
            if (!carplay_fw_open())
                log_msg("static AP: owned firewall rules could not be installed");
            log_msg("static AP: up ssid=%s freq=%d ip=%s leases=%d",
                    p.ssid, channel_to_freq(), p.ip, apd_leases_count());
            set_msg("AP running (static, SSID=%s, %d MHz, DHCP %s .%d-.%d)",
                    p.ssid, channel_to_freq(), AP_DHCP_IP, AP_DHCP_POOL_FIRST, AP_DHCP_POOL_LAST);
            return true;
        }
        ap_evidence("static-start-attempt", &p);
        log_msg("static AP: attempt %d not ready (state=%d ssid='%s' ip='%s')",
                attempt, (int)p.state, p.ssid, p.ip);
        stop_wpa_supplicant();
        apd_iface_flush(&g_apd_ops);
        g_ap_conf_active = false;
    }
    if (role == AP_PURPOSE_AA)
        set_msg("Android Auto AP needs 5 GHz and did not come up (SSID=%s); "
                "no silent band change - the phone only joins a 5 GHz AP", g_cfg.cp_ssid);
    else
        set_msg("%s AP failed to start (static, SSID=%s)",
                role == AP_PURPOSE_CARPLAY ? "CarPlay" : "Plain", g_cfg.cp_ssid);
    return false;
}

static bool ap_start(void)
{
    if (g_cfg.ap_method == AP_METHOD_STATIC) return ap_start_static();
    if (!g_cfg.cp_ssid[0] || strlen(g_cfg.cp_ssid) > 32 ||
        strlen(g_cfg.cp_psk) < 8 || strlen(g_cfg.cp_psk) > 63) {
        set_msg("CarPlay AP requires a 1-32 byte SSID and an 8-63 character key");
        return false;
    }
    ap_probe_t p;
    ap_probe(&p);
    if (p.role != 1 && (p.role < 0 || p.conflict || now_ms() - p.sampled_ms > 6000)) {
        ap_evidence("initial-state-unknown", &p);
        set_msg("CarPlay AP initial state unknown; stack left unchanged");
        return false;
    }
    if (!ap_remember_station(&p)) {
        set_msg("CarPlay AP cannot record previous station address");
        return false;
    }
    if (p.role == 1) {
        /* Reuse an existing AP, or let pending DHCP settle. Do not toggle a
         * functioning radio just because ConnMan's property disagrees. */
        ap_wait_t result = ap_wait_ready(true, &p);
        if (result == AP_WAIT_READY) return true;
        ap_evidence(result == AP_WAIT_LOST ? "enabled_then_lost" : "existing-unready", &p);
        set_msg("CarPlay AP existing interface %s; stop AP before retrying/changing SSID",
                result == AP_WAIT_LOST ? "enabled_then_lost" : "not ready/unknown");
        return false;
    }
    char ssid_q[256], psk_q[256];
    shq(ssid_q, sizeof(ssid_q), g_cfg.cp_ssid);
    shq(psk_q, sizeof(psk_q), g_cfg.cp_psk);
    int freq = channel_to_freq();

    if (!ensure_wifi_ready()) {
        set_msg("CarPlay AP: WiFi stack not ready");
        return false;
    }

    /* Recheck after stack/power setup; an in-flight AP may have appeared. */
    ap_probe(&p);
    if (!ap_remember_station(&p)) {
        set_msg("CarPlay AP cannot record station transition address");
        return false;
    }
    if (p.role == 1) {
        if (ap_wait_ready(true, &p) == AP_WAIT_READY) return true;
        set_msg("CarPlay AP pending interface did not become ready");
        return false;
    }
    if (p.role != 0 || p.conflict || (p.tether != 0 && !ap_disable(false))) {
        ap_evidence("pre-start-unknown", &p);
        set_msg("CarPlay AP previous teardown/absence not confirmed");
        return false;
    }
    if (!client_disconnect()) {
        set_msg("CarPlay AP station disconnect could not be confirmed");
        return false;
    }
    int64_t station_deadline = now_ms() + 6000;
    for (int i = 0; i < 12 && !g_stop && now_ms() < station_deadline; i++) {
        ap_probe(&p);
        if (!ap_remember_station(&p)) {
            set_msg("CarPlay AP cannot record station transition address");
            return false;
        }
        if (!p.station && !p.conflict) break;
        usleep(500000);
    }
    if (p.station || p.conflict || p.state != AP_ABSENT || g_stop) {
        ap_evidence("station-transition-unconfirmed", &p);
        set_msg("CarPlay AP station transition/absence not confirmed");
        return false;
    }
    sh("connmanctl tether_carplay_ie wifi off 2>/dev/null");
    g_carplay_ie = false;

    /* This vendor connmanctl parses tether options, not positionals.
     * Verified by executing the car binary with its own loader:
     *   tether wifi on <ssid> <psk> --hidden no --frequency 5180 --maxsta 2
     *            --appinfo 1
     * Positional "<hidden> <frequency> <maxsta>" yields
     * "unknown option [?][no]" and "unknown option [?][5180]" - the exact
     * errors in the on-car log.  --appinfo 1 marks the AP as CarPlay; AA uses 0
     * and the UI explicitly selects the static neutral AP path instead. */
    for (int attempt = 0; attempt < 2 && !g_stop; attempt++) {
        ap_probe(&p);
        if (p.role == 1) {
            if (ap_wait_ready(true, &p) == AP_WAIT_READY) return true;
            set_msg("CarPlay AP appeared before enable but is not ready; no new tether request");
            return false;
        }
        if (p.state != AP_ABSENT || p.station) {
            set_msg("CarPlay AP absence not confirmed immediately before enable");
            return false;
        }
        char out[4096] = "";
        int app_info = ap_role() == AP_PURPOSE_CARPLAY ? 1 : 0;
        int rc = sh_out(out, sizeof(out),
                    "connmanctl tether wifi on %s %s --hidden %s "
                    "--frequency %d --maxsta %d --appinfo %d 2>&1",
                    ssid_q, psk_q, g_cfg.cp_hidden ? "yes" : "no", freq,
                    g_cfg.cp_max_sta, app_info);
        log_msg("AP tether profile: purpose=%s appinfo=%d",
                app_info ? "carplay" : "android-auto-ap", app_info);
        bool denied = strstr(out, "Permission denied") != NULL;
        bool rejected = rc != 0 || denied || strstr(out, "Error ") != NULL;
        log_msg("AP tether request frequency=%d rc=%d rejected=%d permission_denied=%d", freq, rc, rejected, denied);
        /* Name the reason.  connmanctl prints "set_tethering_options Error: ..."
         * and still exits 0, so the boolean above is all we knew from the car:
         * the vendor connman (1.29, OSS drop IAH1483SKDG) refuses tethering with
         * -EACCES (technology disabled), -EINVAL (no SSID/passphrase),
         * -EOPNOTSUPP (no tethering bridge / driver refused) or because its LG
         * extension already marked the AP WIFI_AP_NOT_SUPPORTED this boot. */
        if (rejected) {
            char why[200] = "";
            char *line_out = out, *save_out = NULL;
            for (char *l = strtok_r(line_out, "\n", &save_out); l; l = strtok_r(NULL, "\n", &save_out)) {
                if (!strstr(l, "Error") && !strstr(l, "error")) continue;
                str_copy(why, sizeof(why), trim(l));
                break;
            }
            if (why[0]) redact_secret(why, g_cfg.cp_psk);
            log_msg("AP tether refusal: %s", why[0] ? why : "(no error line in the output)");
        }
        if (rejected && !denied) {
            g_tether_rejected = true;
            g_tether_rejected_ms = now_ms();
            log_msg("AP tether refused by the vendor (rc=%d); no AP retry for %d s", rc,
                    (int)(TETHER_REJECT_COOLDOWN_MS / 1000));
        }
        ap_wait_t result = ap_wait_ready(false, &p);
        if (result == AP_WAIT_READY) {
            g_tether_rejected = false;
            g_tether_rejected_ms = 0;
            if (attempt) {
                g_cfg.cp_band = 1;
                g_cfg.cp_channel = 6;
                log_msg("CarPlay AP fell back to 2.4 GHz channel 6");
            }
            return true;
        }
        ap_evidence(result == AP_WAIT_LOST ? "enabled_then_lost" : result == AP_WAIT_NEVER ? "never_enabled" : "pending_or_unknown", &p);
        /* A refused tether request is not a band problem: retrying on 2.4 GHz
         * would only repeat the refusal.  Neither is an Android Auto bootstrap:
         * the phone only joins a 5 GHz AP, so a silent band change would look
         * like success and connect nothing. */
        bool aa_target = ap_role() == AP_PURPOSE_AA;
        if (result != AP_WAIT_NEVER || attempt || freq < 5000 || rejected || aa_target) {
            set_msg("CarPlay AP %s%s (rc=%d)",
                    result == AP_WAIT_LOST ? "enabled_then_lost" :
                    result == AP_WAIT_PENDING ? "interface up; SSID/address not ready" :
                    result == AP_WAIT_NEVER ? "never enabled" : "state unknown; no destructive retry",
                    denied ? "; tether permission denied" : "", rc);
            return false;
        }
        /* Only a never-observed AP with confirmed absence may change band.
         * A second enable while teardown is pending is not a fallback. */
        if (!ap_disable(false)) {
            set_msg("CarPlay AP teardown did not finish; fallback aborted");
            return false;
        }
        if (!ensure_wifi_ready()) return false;
        if (!client_disconnect()) {
            set_msg("CarPlay AP fallback station reconciliation failed");
            return false;
        }
        ap_probe(&p);
        if (p.state != AP_ABSENT || p.station) {
            set_msg("CarPlay AP fallback absence/station transition not confirmed");
            return false;
        }
        freq = 2437;
    }
    set_msg("CarPlay AP canceled");
    return false;
}

static void carplay_fw_close(void);

static bool ap_stop(void)
{
    g_carplay_ie = false;
    /* No AP, no bootstrap endpoint: the key must not outlive the AP. */
    unlink(AA_ENDPOINT);
    carplay_fw_close();
    sh("connmanctl tether_carplay_ie wifi off 2>/dev/null");
    /* Static AP teardown: our DHCP server and the address we put on wlan0.  Both
     * are idempotent, so this is safe on the tether path too. */
    apd_dhcpd_stop();
    if (g_ap_conf_active || g_cfg.ap_method == AP_METHOD_STATIC) {
        g_ap_conf_active = false;
        apd_iface_flush(&g_apd_ops);
    }
    return ap_disable(true);
}

static bool json_get_string_value(const char *path, const char *key,
                                  char *out, size_t n);

/* ------------------------------------------------------------------ */
/* Bluetooth (vendor vbtd, CommonAPI on the session bus)               */
/* ------------------------------------------------------------------ */

/* Dbuslaunch has shipped both shell-quoted (`ADDRESS='unix:...';`) and
 * bare (`ADDRESS=unix:...`) forms.  Normalise before handing the string to
 * dbus-send/dbus-monitor. */
static void sanitize_bus_address(char *s)
{
    if (!s) return;
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\'' || *p == '"') p++;
    char *e = p + strlen(p);
    while (e > p &&
           (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' ||
            e[-1] == '\r' || e[-1] == '\'' || e[-1] == '"' ||
            e[-1] == ';'))
        *--e = 0;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
}

static bool session_bus_address(char *out, size_t n)
{
    if (out && n) out[0] = 0;
    char buf[4096];

    if (read_file(SESSION_ENV, buf, sizeof(buf)) > 0) {
        char *p = strstr(buf, "DBUS_SESSION_BUS_ADDRESS=");
        if (p) {
            p += strlen("DBUS_SESSION_BUS_ADDRESS=");
            char *e = p;
            while (*e && *e != '\n' && *e != '\r') e++;
            size_t len = (size_t)(e - p);
            if (len >= n) len = n - 1;
            memcpy(out, p, len);
            out[len] = 0;
            sanitize_bus_address(out);
            if (out[0]) return true;
        }
    }
    if (read_file(SESSION_ADDR, buf, sizeof(buf)) > 0) {
        char *v = trim(buf);
        if (*v) {
            str_copy(out, n, v);
            sanitize_bus_address(out);
            return true;
        }
    }

    /* Last resort: the AppLauncher environment (same session bus). */
    int pid = pid_by_comm("AppLauncher");
    if (pid > 1) {
        char path[64];
        snprintf(path, sizeof(path), "/proc/%d/environ", pid);
        int len = read_file(path, buf, sizeof(buf));
        if (len > 0) {
            for (int i = 0; i < len; i++)
                if (buf[i] == 0) buf[i] = '\n';
            char *p = strstr(buf, "DBUS_SESSION_BUS_ADDRESS=");
            if (p) {
                p += strlen("DBUS_SESSION_BUS_ADDRESS=");
                char *e = p;
                while (*e && *e != '\n') e++;
                size_t l = (size_t)(e - p);
                if (l >= n) l = n - 1;
                memcpy(out, p, l);
                out[l] = 0;
            }
        }
    }
    return out && out[0];
}

/* ------------------------------------------------------------------ */
/* Home/Star watcher (session bus)                                     */
/*                                                                    */
/* The steering-wheel Home/Star key never reaches QML: the app        */
/* manager delivers NotifyRequestHomeScreen (method call) or          */
/* custom_key_value (signal) on the session bus.  Tail dbus-monitor   */
/* and expose home_seq so the overlay can close itself.  This is the  */
/* same proven pattern as the Battery daemon.                          */
/* ------------------------------------------------------------------ */

static void home_state_write(void)
{
    char buf[192];
    snprintf(buf, sizeof(buf),
             "{\"seq\":%d,\"epoch\":%ld,\"source\":\"%s\","
             "\"last_app_key\":%d,\"monitor\":%s}\n",
             g_home_seq, g_home_epoch, g_home_source, g_home_last_key,
             g_home_monitor ? "true" : "false");
    write_file_atomic(HOME_STATE, buf, 0644);
}

static void home_monitor_line(const char *line)
{
    if (strstr(line, "member=custom_key_value")) {
        snprintf(g_home_member, sizeof(g_home_member), "custom_key_value");
        return;
    }
    if (strstr(line, "member=NotifyRequestHomeScreen")) {
        g_home_seq++;
        snprintf(g_home_source, sizeof(g_home_source), "home");
        g_home_member[0] = 0;
        home_state_write();
        return;
    }
    if (g_home_member[0]) {
        int v;
        /* dbus-monitor prints the argument on its own line, indented by a
         * space.  Do not rely on the exact indentation: trim, then match. */
        const char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (sscanf(p, "int32 %d", &v) == 1) {
            g_home_last_key = v;
            g_home_seq++;
            snprintf(g_home_source, sizeof(g_home_source), "star");
            home_state_write();
        }
        g_home_member[0] = 0;
    }
}

static void home_monitor_start(void)
{
    if (g_home_fd >= 0) return;
    if (g_home_pid > 0) {
        if (waitpid(g_home_pid, NULL, WNOHANG) == 0) { kill(g_home_pid, SIGKILL); return; }
        g_home_pid = -1;
    }

    char addr[1024];
    if (!session_bus_address(addr, sizeof(addr)))
        return;   /* Dbuslaunch has not written the address yet; retry. */

    /* A stale guid in the address file would make libdbus refuse the
     * connection after a bus restart; the path alone identifies the bus. */
    char *guid = strstr(addr, ",guid=");
    if (guid) *guid = 0;

    int fds[2];
    if (pipe(fds) < 0) return;
    pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return; }
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) { dup2(nul, STDIN_FILENO); close(nul); }
        execl(DBUS_MONITOR, "dbus-monitor", "--address", addr,
              "type='signal',interface='com.lge.avn.appmanager.info',"
              "member='custom_key_value'",
              "type='method_call',interface='com.lge.hkmc.avn.appfunc.appInterface',"
              "member='NotifyRequestHomeScreen'",
              (char *)NULL);
        _exit(127);
    }
    close(fds[1]);
    int fl = fcntl(fds[0], F_GETFL, 0);
    if (fl >= 0) fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    g_home_fd = fds[0];
    g_home_pid = pid;
    g_home_monitor = true;
    g_home_line_len = 0;
    g_home_member[0] = 0;
    home_state_write();
    log_msg("home monitor: watching %s", addr);
}

static void home_monitor_tick(void)
{
    if (g_home_fd < 0) {
        int64_t now = now_ms();
        if (now >= g_home_retry_ms) {
            g_home_retry_ms = now + 5000;
            home_monitor_start();
        }
        return;
    }

    char buf[1024];
    for (;;) {
        ssize_t n = read(g_home_fd, buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                char c = buf[i];
                if (c == '\n' || c == '\r') {
                    if (g_home_line_len > 0) {
                        g_home_line[g_home_line_len] = 0;
                        home_monitor_line(g_home_line);
                        g_home_line_len = 0;
                    }
                } else if (g_home_line_len + 1 < sizeof(g_home_line)) {
                    g_home_line[g_home_line_len++] = c;
                }
            }
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
        /* EOF or real error: the monitor died (bus shutdown); retry later. */
        close(g_home_fd);
        g_home_fd = -1;
        g_home_monitor = false;
        home_state_write();
        return;
    }
}

static void home_monitor_cleanup(void)
{
    if (g_home_fd >= 0) { close(g_home_fd); g_home_fd = -1; }
    if (g_home_pid > 0) {
        kill(g_home_pid, SIGTERM);
        waitpid(g_home_pid, NULL, WNOHANG);
        g_home_pid = -1;
    }
    g_home_monitor = false;
}

static int session_dbus(char *out, size_t n, const char *dest, const char *path,
                        const char *iface, const char *method, const char *arg)
{
    char addr[1024];
    if (!session_bus_address(addr, sizeof(addr))) {
        if (out && n) snprintf(out, n, "no session bus address");
        return -1;
    }
    char addr_q[1200], dest_q[256], path_q[256], iface_q[256];
    shq(addr_q, sizeof(addr_q), addr);
    shq(dest_q, sizeof(dest_q), dest);
    shq(path_q, sizeof(path_q), path);
    shq(iface_q, sizeof(iface_q), iface);

    if (arg && arg[0])
        return sh_out(out, n,
                      "DBUS_SESSION_BUS_ADDRESS=%s dbus-send --session --print-reply --reply-timeout=1200 "
                      "--dest=%s %s %s.%s %s 2>&1",
                      addr_q, dest_q, path_q, iface_q, method, arg);
    return sh_out(out, n,
                  "DBUS_SESSION_BUS_ADDRESS=%s dbus-send --session --print-reply --reply-timeout=1200 "
                  "--dest=%s %s %s.%s 2>&1",
                  addr_q, dest_q, path_q, iface_q, method);
}

static const char *BT_DESTS[] = {
    "org.bluez.Adapter.Adapter.v2_0",
    "org.bluez.Adapter.Adapter.v2_0_lge1",
    "org.bluez.Adapter.Adapter",
    "org.bluez",
    NULL
};
static const char *BT_PATHS[] = {
    "/org/bluez/Adapter/Adapter/v2_0",
    "/org/bluez/Adapter/Adapter",
    "/org/bluez/hci0",
    NULL
};
static const char *BT_IFACES[] = {
    "org.bluez.Adapter.Adapter.v2_0",
    "org.bluez.Adapter.Adapter.v2_0_lge1",
    "org.bluez.Adapter.Adapter",
    "org.bluez.Adapter1",
    NULL
};
static char g_bt_dest[128];
static char g_bt_path[128];
static char g_bt_iface[128];

static bool bt_reply_ok(const char *out, int rc)
{
    if (rc != 0) return false;
    if (!out) return true;
    if (strstr(out, "Error") || strstr(out, "error")) return false;
    if (strstr(out, "Unknown") || strstr(out, "does not exist")) return false;
    if (strstr(out, "No such") || strstr(out, "not found")) return false;
    return true;
}

static bool bt_try_combo(const char *dest, const char *path, const char *iface,
                         const char *method, const char *arg,
                         char *out, size_t n)
{
    int rc = session_dbus(out, n, dest, path, iface, method, arg);
    return bt_reply_ok(out, rc);
}

static bool bt_call(const char *method, const char *arg, char *out, size_t n)
{
    if (!g_bt_dest[0] && g_bt_fail_ms &&
        now_ms() - g_bt_fail_ms < 30000) {
        if (out && n) snprintf(out, n, "bluetooth D-Bus unavailable (retry later)");
        return false;
    }
    if (g_bt_dest[0] &&
        bt_try_combo(g_bt_dest, g_bt_path, g_bt_iface, method, arg, out, n))
        return true;
    g_bt_dest[0] = 0;

    for (int d = 0; BT_DESTS[d]; d++) {
        for (int p = 0; BT_PATHS[p]; p++) {
            for (int i = 0; BT_IFACES[i]; i++) {
                if (bt_try_combo(BT_DESTS[d], BT_PATHS[p], BT_IFACES[i],
                                 method, arg, out, n)) {
                    str_copy(g_bt_dest, sizeof(g_bt_dest), BT_DESTS[d]);
                    str_copy(g_bt_path, sizeof(g_bt_path), BT_PATHS[p]);
                    str_copy(g_bt_iface, sizeof(g_bt_iface), BT_IFACES[i]);
                    log_msg("bluetooth interface: %s %s %s",
                            g_bt_dest, g_bt_path, g_bt_iface);
                    return true;
                }
            }
        }
    }
    g_bt_fail_ms = now_ms();
    return false;
}

static bool bt_props_set(const char *name, bool value)
{
    char arg[512], out[4096];
    snprintf(arg, sizeof(arg),
             "string:org.bluez.Adapter1 string:%s variant:boolean:%s",
             name, value ? "true" : "false");
    int rc = session_dbus(out, sizeof(out), "org.bluez", "/org/bluez/hci0",
                          "org.freedesktop.DBus.Properties", "Set", arg);
    return bt_reply_ok(out, rc);
}

static bool bt_props_get(const char *name, char *out, size_t n)
{
    char arg[256];
    snprintf(arg, sizeof(arg), "string:org.bluez.Adapter1 string:%s", name);
    return session_dbus(out, n, "org.bluez", "/org/bluez/hci0",
                        "org.freedesktop.DBus.Properties", "Get", arg) == 0;
}

static bool bt_set_prop(const char *name, bool value)
{
    char method[64], arg[32], out[4096];
    snprintf(method, sizeof(method), "set%sAttribute", name);
    snprintf(arg, sizeof(arg), "boolean:%s", value ? "true" : "false");
    if (bt_call(method, arg, out, sizeof(out))) return true;
    snprintf(method, sizeof(method), "set%s", name);
    if (bt_call(method, arg, out, sizeof(out))) return true;
    return bt_props_set(name, value);
}

static bool bt_parse_string(const char *buf, char *out, size_t n)
{
    if (out && n) out[0] = 0;
    const char *p = strstr(buf, "string \"");
    if (!p) return false;
    p = strchr(p, '"');
    if (!p) return false;
    p++;
    const char *e = strchr(p, '"');
    if (!e) return false;
    size_t len = (size_t)(e - p);
    if (len >= n) len = n - 1;
    memcpy(out, p, len);
    out[len] = 0;
    return out[0] != 0;
}

static bool bt_get_address(char *out, size_t n)
{
    char buf[4096];
    if (bt_call("getAddressAttribute", NULL, buf, sizeof(buf)) &&
        bt_parse_string(buf, out, n))
        return true;
    if (bt_call("getAddress", NULL, buf, sizeof(buf)) &&
        bt_parse_string(buf, out, n))
        return true;
    if (bt_props_get("Address", buf, sizeof(buf)) &&
        bt_parse_string(buf, out, n))
        return true;
    if (read_file("/sys/class/bluetooth/hci0/address", buf, sizeof(buf)) > 0) {
        char *nl = strchr(buf, '\n');
        if (nl) *nl = 0;
        str_copy(out, n, trim(buf));
        return out[0] != 0;
    }
    return false;
}

static bool bt_fetch_address(void)
{
    if (g_cfg.cp_btaddr[0]) return true;
    char addr[64];
    if (!bt_get_address(addr, sizeof(addr))) return false;
    str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), addr);
    config_save();
    return true;
}

static void bt_state_save(void)
{
    if (g_in_child) return; /* generation-checked result is the only handoff */
    char buf[768];
    snprintf(buf, sizeof(buf),
             "discoverable=%d\npairable=%d\naddress=%s\nmessage=%s\n",
             g_bt_discoverable ? 1 : 0, g_bt_pairable ? 1 : 0,
             g_cfg.cp_btaddr, g_pair_msg);
    write_file_atomic(BT_STATE, buf, 0600);
}

/* Read back a boolean property; falls back to the intended value when the
 * vendor adapter does not expose a getter. */
static bool bt_get_prop_bool(const char *name, bool fallback)
{
    char out[4096] = "";
    if (bt_props_get(name, out, sizeof(out))) {
        if (strstr(out, "true")) return true;
        if (strstr(out, "false")) return false;
    }
    return fallback;
}

static bool bt_set_pairing(bool on)
{
    bool powered = on ? bt_set_prop("Powered", true) : true;
    bool disc_set = bt_set_prop("Discoverable", on);
    bool pair_set = bt_set_prop("Pairable", on);
    if (on && (!disc_set || !pair_set)) {
        usleep(1000000);
        if (!disc_set) disc_set = bt_set_prop("Discoverable", true);
        if (!pair_set) pair_set = bt_set_prop("Pairable", true);
    }
    (void)powered;
    /* Record the resulting state, not the setter's success: setting
     * Discoverable=false successfully must not be reported as "on". */
    g_bt_discoverable = bt_get_prop_bool("Discoverable", disc_set ? on : g_bt_discoverable);
    g_bt_pairable = bt_get_prop_bool("Pairable", pair_set ? on : g_bt_pairable);

    if (on) {
        bt_fetch_address();
        /* The readback races the vendor pairing window: on a successful
         * pairing vbtd closes the window immediately (Discoverable ->
         * false), so an all-false readback right after the SETs were
         * accepted usually means "a device paired", not "control
         * unavailable" (observed on-car 2026-11-10 11:47: the iPhone
         * paired at :25 and the readback at :46 reported unavailable). */
        if (g_bt_discoverable || g_bt_pairable)
            snprintf(g_pair_msg, sizeof(g_pair_msg),
                     "Pairing on - %s - discoverable %s - pairable %s",
                     g_cfg.cp_btaddr[0] ? g_cfg.cp_btaddr : "BT address unknown",
                     g_bt_discoverable ? "yes" : "no",
                     g_bt_pairable ? "yes" : "no");
        else if (disc_set && pair_set)
            snprintf(g_pair_msg, sizeof(g_pair_msg),
                     "Pairing window closed - a device may have paired; check Settings > Bluetooth");
        else
            snprintf(g_pair_msg, sizeof(g_pair_msg),
                     "Bluetooth control unavailable; use Settings > Bluetooth on the car");
    } else {
        snprintf(g_pair_msg, sizeof(g_pair_msg), "%s",
                 (!disc_set || !pair_set || g_bt_discoverable || g_bt_pairable) ?
                 "Pairing stop not confirmed" : "Pairing stopped");
    }
    set_msg("%s", g_pair_msg);
    bt_state_save();
    /* Turning pairing on invalidates a previous "stopped" verdict: without this a
     * later bt_pair_stop() would think the window was already closed and skip. */
    if (on) g_pair_stop_confirmed = false;
    else g_pair_stop_confirmed = disc_set && pair_set && !g_bt_discoverable && !g_bt_pairable;
    return on ? (g_bt_discoverable || g_bt_pairable || (disc_set && pair_set)) : g_pair_stop_confirmed;
}

static bool carplay_ie_on(void)
{
    char mfg[160], model[160], name[160], id[160], bt[96];
    if (!g_cfg.cp_btaddr[0])
        bt_fetch_address();
    shq(mfg, sizeof(mfg), g_cfg.cp_manufacturer);
    shq(model, sizeof(model), g_cfg.cp_model);
    shq(name, sizeof(name), g_cfg.cp_name);
    shq(id, sizeof(id), g_cfg.cp_id);
    shq(bt, sizeof(bt), g_cfg.cp_btaddr);

    if (!g_cfg.cp_id[0]) {
        char buf[256];
        if (read_file("/app/data/AppProjection/USBSerial.txt", buf, sizeof(buf)) > 0 ||
            read_file("/rw_data/app_data/AppProjection/USBSerial.txt", buf, sizeof(buf)) > 0) {
            char *nl = strchr(buf, '\n');
            if (nl) *nl = 0;
            str_copy(g_cfg.cp_id, sizeof(g_cfg.cp_id), trim(buf));
        } else if (json_get_string_value("/app/data/vbt/VBTConfig.json",
                                         "CarPlayDeviceId", buf, sizeof(buf)) ||
                   json_get_string_value("/rw_data/app_data/vbt/VBTConfig.json",
                                         "CarPlayDeviceId", buf, sizeof(buf))) {
            str_copy(g_cfg.cp_id, sizeof(g_cfg.cp_id), buf);
        }
        if (!g_cfg.cp_id[0])
            str_copy(g_cfg.cp_id, sizeof(g_cfg.cp_id), "IONIQ5-260128");
        shq(id, sizeof(id), g_cfg.cp_id);
    }
    if (!g_cfg.cp_btaddr[0]) {
        char buf[256];
        if (read_file("/sys/class/bluetooth/hci0/address", buf, sizeof(buf)) > 0) {
            char *nl = strchr(buf, '\n');
            if (nl) *nl = 0;
            str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), trim(buf));
        } else if (json_get_string_value("/app/data/vbt/VBTConfig.json",
                                         "DeviceAddress", buf, sizeof(buf)) ||
                   json_get_string_value("/rw_data/app_data/vbt/VBTConfig.json",
                                         "DeviceAddress", buf, sizeof(buf))) {
            str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), buf);
        } else {
            char out[4096];
            if (sh_out(out, sizeof(out), "hcitool dev 2>/dev/null") == 0) {
                char *p = strstr(out, "hci0");
                if (p) {
                    p += 4;
                    while (*p && isspace((unsigned char)*p)) p++;
                    char *e = p;
                    while (*e && !isspace((unsigned char)*e)) e++;
                    if (e > p) {
                        *e = 0;
                        str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), p);
                    }
                }
            }
        }
        shq(bt, sizeof(bt), g_cfg.cp_btaddr);
    }

    if (!g_cfg.cp_btaddr[0]) {
        /* An empty CarPlayBluetoothAddr makes connmand reject the IE.  The
         * pairing path powers Bluetooth and fills this in; tell the user
         * instead of sending a command that cannot succeed. */
        log_msg("CarPlay IE skipped: Bluetooth address unknown");
        set_msg("CarPlay IE not set: Bluetooth address unknown; use Start CarPlay pairing");
        return false;
    }

    char out[2048] = "";
    int rc = sh_out(out, sizeof(out),
                    "connmanctl tether_carplay_ie wifi on %s %s %s %s %s 2>&1",
                    mfg, model, name, id, bt);
    /* The vendor connmanctl can print an asynchronous D-Bus error on stderr
     * and still exit 0, so rc alone is not success.  Treat an error string
     * in the captured output as failure too. */
    bool text_err = strstr(out, "Error") || strstr(out, "error") ||
                    strstr(out, "failed");
    if (rc != 0 || text_err) {
        log_msg("CarPlay IE rc=%d out=%s", rc, trim(out));
        set_msg("CarPlay IE command failed: %s",
                trim(out)[0] ? trim(out) : "see daemon log");
        return false;
    }
    set_msg("CarPlay IE enabled");
    return true;
}

static void carplay_ie_off(void)
{
    sh("connmanctl tether_carplay_ie wifi off 2>/dev/null");
    g_carplay_ie = false;
}

static void ensure_carplay_services(void)
{
    /* The vendor carplay_mdnsd.service is RemainAfterExit=true: after the
     * process dies the unit still reports "active", so is-active cannot
     * detect a dead mdnsd (observed on-car: BonjourBrowser
     * kDNSServiceErr_ServiceNotRunning).  Check the process itself and
     * restart the unit when it is gone. */
    if (pid_by_executable("mdnsd") <= 0) {
        log_msg("mdnsd not running; restarting carplay_mdnsd.service");
        sh("systemctl restart carplay_mdnsd.service 2>/dev/null");
    }
    if (sh("systemctl is-active --quiet carplay_iAP2.service 2>/dev/null") != 0)
        sh("systemctl start carplay_iAP2.service 2>/dev/null");
}

/* Patch /app/data/vbt/VBTConfig.json ENABLE_WIRELESS_CARPLAY. */
static bool json_get_string_value(const char *path, const char *key,
                                  char *out, size_t n)
{
    if (out && n) out[0] = 0;
    char text[65536];
    if (read_file(path, text, sizeof(text)) <= 0) return false;
    char needle[128];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    char *p = strstr(text, needle);
    if (!p) return false;
    char *colon = strchr(p + strlen(needle), ':');
    if (!colon) return false;
    char *v = colon + 1;
    while (*v && isspace((unsigned char)*v)) v++;
    if (*v != '"') {
        /* accept a bare number/string until comma/brace */
        char *e = v;
        while (*e && *e != ',' && *e != '}' && *e != '\n' && !isspace((unsigned char)*e)) e++;
        char saved = *e;
        *e = 0;
        str_copy(out, n, v);
        *e = saved;
        return out[0] != 0;
    }
    v++;
    char *e = strchr(v, '"');
    if (!e) return false;
    size_t len = (size_t)(e - v);
    if (len >= n) len = n - 1;
    memcpy(out, v, len);
    out[len] = 0;
    return true;
}

static bool json_set_bool_in_text(char *text, const char *key, bool value)
{
    char needle[128];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    char *p = strstr(text, needle);
    if (p) {
        char *colon = strchr(p + strlen(needle), ':');
        if (!colon) return false;
        char *v = colon + 1;
        while (*v && isspace((unsigned char)*v)) v++;
        char *end = v;
        while (*end && *end != ',' && *end != '}' && *end != '\n') end++;

        char out[65536];
        snprintf(out, sizeof(out), "%.*s%s%s",
                 (int)(v - text), text, value ? "true" : "false", end);
        size_t len = strlen(out);
        if (len >= 65536) return false;
        memcpy(text, out, len + 1);
        return true;
    }

    /* Insert before the last closing brace. */
    char *last = strrchr(text, '}');
    if (!last) return false;
    size_t pos = (size_t)(last - text);
    char out[65536];
    snprintf(out, sizeof(out), "%.*s,\n  \"%s\": %s\n%s",
             (int)pos, text, key, value ? "true" : "false", last);
    size_t len = strlen(out);
    if (len >= 65536) return false;
    memcpy(text, out, len + 1);
    return true;
}

static bool vbt_set_wireless_carplay(bool value, bool *changed)
{
    if (changed) *changed = false;
    const char *paths[] = {
        "/app/data/vbt/VBTConfig.json",
        "/rw_data/app_data/vbt/VBTConfig.json",
        NULL
    };
    bool found = false;
    bool ok = false;

    /* /app is normally read-only at runtime.  Keep going to the writable
     * /rw_data copy instead of stopping at the first failure. */
    for (int i = 0; paths[i]; i++) {
        if (!file_exists(paths[i])) continue;
        found = true;

        char text[65536];
        if (read_file(paths[i], text, sizeof(text)) <= 0) continue;

        char before[65536];
        str_copy(before, sizeof(before), text);
        if (!json_set_bool_in_text(text, "ENABLE_WIRELESS_CARPLAY", value))
            continue;

        if (!strcmp(before, text)) {
            log_msg("VBTConfig already has ENABLE_WIRELESS_CARPLAY=%s in %s",
                    value ? "true" : "false", paths[i]);
            ok = true;
            continue;
        }

        mkdir(VBT_BAK_DIR, 0755);
        char bak[512];
        snprintf(bak, sizeof(bak), VBT_BAK_DIR "/vbt-%s.original", i == 0 ? "app" : "rw");
        if (!file_exists(bak) && write_file_atomic(bak, before, 0600) != 0) {
            log_msg("cannot preserve VBT baseline for %s", paths[i]);
            continue;
        }
        if (write_file_atomic(paths[i], text, 0644) != 0) {
            log_msg("cannot write %s (continuing to next VBT path)", paths[i]);
            continue;
        }
        if (changed) *changed = true;
        char applied[512];
        snprintf(applied, sizeof(applied), VBT_BAK_DIR "/vbt-%s.applied", i == 0 ? "app" : "rw");
        write_file_atomic(applied, text, 0600);
        ok = true;
        log_msg("patched %s ENABLE_WIRELESS_CARPLAY=%s",
                paths[i], value ? "true" : "false");
    }

    if (!found)
        set_msg("VBTConfig.json not found");
    else if (ok)
        set_msg("VBTConfig ENABLE_WIRELESS_CARPLAY=%s", value ? "true" : "false");
    else
        set_msg("VBTConfig.json could not be updated");
    return ok;
}

/* A changed ENABLE_WIRELESS_CARPLAY only takes effect when vbtd next starts, and
 * the value is persistent, so a reboot applies it.  Restarting the running stack is
 * NOT an option: it destroys the BluetoothHMI/controller state and, after repeated
 * attempts, exhausts the stack's connection blocks - "SDP - no spare CCB for orig"
 * plus HFP/A2DP failures (measured by an independent project on the same build,
 * reported 2026-11-26; a vendor unit restarted this way also deadlocked shutdown).
 * So the daemon never restarts vbtd; it only records that a reboot is needed. */
static void vbt_flag_needs_reboot(bool changed)
{
    if (!changed) return;
    g_vbt_needs_reboot = true;
    log_msg("vbt: ENABLE_WIRELESS_CARPLAY changed; a reboot applies it (Bluetooth stack left alone)");
    set_msg("VBT flag changed; reboot the head unit to apply (Bluetooth stack not restarted)");
}

static bool bt_pair_start(void)
{
    bool changed = false;
    g_bt_fail_ms = 0;
    vbt_set_wireless_carplay(true, &changed);
    vbt_flag_needs_reboot(changed);
    usleep(500000);

    bool ok = bt_set_pairing(true);
    for (int i = 0; i < 6 && !g_cfg.cp_btaddr[0]; i++) {
        usleep(500000);
        bt_fetch_address();
    }
    bt_state_save();
    if (!ok && !g_bt_discoverable) {
        snprintf(g_pair_msg, sizeof(g_pair_msg),
                 "Bluetooth discoverability could not be enabled; use Settings > Bluetooth");
        set_msg("%s", g_pair_msg);
    }
    return ok;
}

static bool g_pair_stop_attempted;   /* one pairing decision per apply */

static void bt_pair_stop(void)
{
    /* One apply can request stop from both its mode branch and an explicit request.
     * Attempt once: bt_set_pairing() publishes the result itself, and failed stops
     * are retried on the next apply. */
    if (g_pair_stop_confirmed || g_pair_stop_attempted) return;
    g_pair_stop_attempted = true;
    bt_set_pairing(false);
}

static bool client_disconnect(void)
{
    char out[16384];
    if (sh_out(out, sizeof(out), "connmanctl services 2>/dev/null") != 0) return false;
    bool ok = true;
    int count = 0;
    char *save = NULL;
    for (char *line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *token = NULL;
        for (char *s = line; (s = strstr(s, "wifi_")); s += 5)
            if (s == line || isspace((unsigned char)s[-1])) token = s;
        if (!token) {
            if (!strncmp(trim(line), "Error", 5)) return false;
            continue;
        }
        size_t len = strcspn(token, " \t\r");
        token[len] = 0;
        if (!len || strspn(token, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != len)
            continue;
        if (++count > 32) return false;
        char detail[8192];
        if (sh_out(detail, sizeof(detail), "connmanctl services %s 2>/dev/null", token) != 0) {
            ok = false;
            continue;
        }
        bool active = false, known = false;
        char *d_save = NULL;
        for (char *d = strtok_r(detail, "\n", &d_save); d; d = strtok_r(NULL, "\n", &d_save)) {
            d = trim(d);
            if (strncmp(d, "State = ", 8)) continue;
            known = true;
            const char *state = trim(d + 8);
            active = !strcmp(state, "association") || !strcmp(state, "configuration") ||
                     !strcmp(state, "ready") || !strcmp(state, "online");
        }
        if (!known) ok = false;
        if (active) {
            /* No cellular/ethernet changes, saved-profile deletion, or
             * persistent AutoConnect changes. Read back radio state later. */
            log_msg("station reconciliation: disconnecting active WiFi service");
            if (sh("connmanctl disconnect %s 2>/dev/null", token) != 0) ok = false;
        }
    }
    return ok;
}

static void write_status(void);
static void mdns_adv_ensure(int ssh_port);
static void mdns_adv_stop(void);

/* In client mode an address alone is not proof of connection: a leftover AP
 * address (10.42.0.1) or another interface's address must not count.  Require
 * an actual 4-way-handshake-complete association via the supplicant. */
/* Nobody hands us a lease: ConnMan has no wifi technology here.  busybox
 * udhcpc needs a script to apply the result, so generate one next to the
 * config and try the other clients before giving up. */
/* Which interface currently owns the metric-less default route ("" = none). */
static bool default_route_iface(char *out, size_t n)
{
    if (out && n) out[0] = 0;
    char text[4096];
    if (read_file("/proc/net/route", text, sizeof(text)) <= 0) return false;
    char *save = NULL;
    for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        /* "iface destination ..." - the destination is column 2, hex, host order. */
        char *sp = strchr(line, ' ');
        while (sp && *sp == ' ') sp++;
        if (!sp) continue;
        char *end = sp;
        while (*end && *end != ' ' && *end != '\t') end++;
        size_t dl = (size_t)(end - sp);
        if (dl != 8 || strncmp(sp, "00000000", 8)) continue;
        size_t il = (size_t)(strcspn(line, " \t"));
        if (il >= n) il = n ? n - 1 : 0;
        if (out && n) { memcpy(out, line, il); out[il] = 0; }
        return true;
    }
    return false;
}

/* The configured static address, if any (plain files: the daemon rewrites
 * config.conf from its own struct, which dropped these keys before). */
static bool static_ip_configured(char *cidr, size_t n, char *gw, size_t gn)
{
    if (cidr && n) cidr[0] = 0;
    if (gw && gn) gw[0] = 0;
    char ipcfg[64] = "", gwv[64] = "";
    read_file(APP_DIR "/static_ip", ipcfg, sizeof(ipcfg));
    read_file(APP_DIR "/static_gw", gwv, sizeof(gwv));
    char *tp;
    for (tp = ipcfg; *tp && *tp != ' ' && *tp != '\n' && *tp != '\r'; tp++) ;
    *tp = 0;
    for (tp = gwv; *tp && *tp != ' ' && *tp != '\n' && *tp != '\r'; tp++) ;
    *tp = 0;
    if (!ipcfg[0] || !strchr(ipcfg, '/')) return false;
    if (cidr && n) snprintf(cidr, n, "%s", ipcfg);
    if (gw && gn) snprintf(gw, gn, "%s", gwv);
    return true;
}

static bool static_ip_apply(const char *cidr, const char *gw, char *ip, size_t n)
{
    sh("ip addr flush dev wlan0 2>/dev/null");
    int rc = sh("ip addr add %s dev wlan0", cidr);
    if (rc == 0 && gw && gw[0]) sh("ip route replace default via %s dev wlan0", gw);
    if (wlan_ip(ip, n)) {
        log_msg("dhcp: static wlan0 address %s (gw=%s)", cidr, gw && gw[0] ? gw : "none");
        return true;
    }
    log_msg("dhcp: static %s failed rc=%d", cidr, rc);
    return false;
}

static bool dhcp_acquire(void)
{
    /* Before asking anyone for a lease: the reply has to be able to come back. */
    fw_open_dhcp();
    char ip[64];
    if (wlan_ip(ip, sizeof(ip))) {
        /* An address without a link is exactly what makes the unit look reachable
         * ("ip" in status.json, dropbear up) while nothing can route to it: the
         * static fallback ran without an association (2026-11-26). */
        if (!iw_link_any_configured())
            log_msg("dhcp: wlan0 carries %s but has no station link - the address is dangling (static applied without an association)", ip);
        return true;
    }
    /* A configured static address WINS over DHCP: the owner told us what the unit's
     * address is, and this image has no DHCP client at all unless we ship ours.
     * The DHCP query stays available as a pure INFOrmational probe
     * (APP_DIR "/dhcp_probe") so the bundle can still say what a lease would have
     * been - it never configures the interface. */
    {
        char cidr[64] = "", gw[64] = "";
        if (static_ip_configured(cidr, sizeof(cidr), gw, sizeof(gw))) {
            if (file_exists(APP_DIR "/dhcp_probe") && file_exists(DHCP_CLIENT_BIN)) {
                char probe[512] = "";
                if (sh_out(probe, sizeof(probe),
                           DHCP_CLIENT_BIN " -i wlan0 -t 2 --no-config --quiet 2>&1") == 0) {
                    log_msg("dhcp: probe (informational only, static %s kept): %s", cidr, trim(probe));
                    /* Say it out loud when the fixed address is on another subnet than
                     * the lease: that unit is reachable from nowhere except its own
                     * /24, and nothing else in the log would explain it. */
                    char lease[32] = "";
                    if (sscanf(probe, "%31[0-9.]", lease) == 1 && strchr(cidr, '.')) {
                        char a[32], b[32];
                        str_copy(a, sizeof(a), cidr);
                        char *d1 = strrchr(a, '.');
                        if (d1) *d1 = 0;
                        str_copy(b, sizeof(b), lease);
                        char *d2 = strrchr(b, '.');
                        if (d2) *d2 = 0;
                        if (a[0] && b[0] && strcmp(a, b) != 0)
                            log_msg("dhcp: WARNING the fixed address %s is not in the lease subnet (%s.x) - this unit will be unreachable on this network; clear static_ip or match the router", cidr, b);
                    }
                }
                else
                    log_msg("dhcp: probe found no lease (static %s kept)", cidr);
            }
            if (static_ip_apply(cidr, gw, ip, sizeof(ip))) return true;
            log_msg("dhcp: configured static %s did not apply; falling back to DHCP", cidr);
        }
    }
    /* /tmp, not /rw_data: a script in /rw_data needs the right SMACK exec label
     * and busybox udhcpc refuses to run it otherwise (silent, exit 1). */
    write_file_atomic("/tmp/scourge-udhcpc.sh",
                      "#!/bin/sh\n"
                      "case \"$1\" in\n"
                      "  bound|renew)\n"
                        "    ip addr flush dev \"$interface\" 2>/dev/null || ifconfig \"$interface\" 0.0.0.0\n"
                      "    ip addr add \"$ip/$mask\" dev \"$interface\" 2>/dev/null || ifconfig \"$interface\" \"$ip\" netmask \"$mask\"\n"
                      "    [ -n \"$router\" ] && { ip route replace default via \"${router%% *}\" dev \"$interface\" 2>/dev/null || route add default gw \"${router%% *}\" dev \"$interface\"; }\n"
                      "    ;;\n"
                      "esac\n", 0755);
    chmod("/tmp/scourge-udhcpc.sh", 0755);
    /* Our own client first: this image ships none of the others (measured
     * 2026-11-26: no udhcpc/dhcpcd/dhclient, and the busybox has no udhcpc applet),
     * so the chain below is only ever the fallback for a future image.
     * Exit codes: 0 lease applied, 2 no answer, 3 apply error. */
    char own_dhcp_cmd[256];
    snprintf(own_dhcp_cmd, sizeof(own_dhcp_cmd), "%s -i wlan0 -t 4", DHCP_CLIENT_BIN);
    const char *tools[] = {
        own_dhcp_cmd,
        "udhcpc -i wlan0 -s /tmp/scourge-udhcpc.sh -q -n -t 5 -T 3",
        "busybox udhcpc -i wlan0 -s /tmp/scourge-udhcpc.sh -q -n -t 5 -T 3",
        "dhcpcd -4 -t 10 -1 wlan0",
        "dhclient -1 -4 wlan0",
    };
    {
        char have[256], tmp[512];
        int rc0 = sh_out(tmp, sizeof(tmp), "command -v udhcpc dhcpcd dhclient busybox 2>&1");
        snprintf(have, sizeof(have), "%s", tmp);
        for (char *p = have; *p; p++) if (*p == '\n') *p = ' ';
        log_msg("dhcp: clients rc=%d %s", rc0, have);
    }
    for (size_t i = 0; i < sizeof(tools) / sizeof(tools[0]); i++) {
        /* 45 s: our client's own -t 4 plus the DISCOVER/OFFER/REQUEST/ACK exchange,
         * or the busybox fallback's -t 5 -T 3, all fit; the 8 s default did not. */
        int rc = sh_to(45000, "%s >/tmp/dhcp.log 2>&1", tools[i]);
        if (wlan_ip(ip, sizeof(ip))) {
            /* AA/AP mode keeps cellular as the internet path, so a default route
             * through wlan0 must never replace the modem's.  SIOCADDRT (what our
             * client uses) cannot add a second metric-less default, so the kernel
             * refuses it with EEXIST when the modem already has one - verify that
             * instead of assuming it, and say so in the log the bundle carries. */
            {
                char dev[32] = "";
                if (default_route_iface(dev, sizeof(dev)) && strcmp(dev, "wlan0")) {
                    log_msg("dhcp: lease %s, default route stays on %s (modem path intact)", ip, dev);
                } else if (!dev[0]) {
                    log_msg("dhcp: lease %s, no default route at all (cellular down?)", ip);
                }
            }
            log_msg("dhcp: wlan0 lease %s via %s", ip, tools[i]);
            return true;
        }
        char tail[200];
        log_tail("/tmp/dhcp.log", tail, sizeof(tail));
        log_msg("dhcp: %s failed rc=%d %s", tools[i], rc, tail);
    }
    /* Last resort: a static address from config.conf (static_ip, optionally
     * static_gw).  This build has no dhcpcd at all, so without it the unit can
     * associate and still be unreachable. */
    /* Plain files, not config keys: the daemon REWRITES config.conf from its own
     * struct on every save, which silently dropped static_ip/static_gw before
     * they could ever be applied. */
    char ipcfg[64] = "", gw[64] = "";
    if (static_ip_configured(ipcfg, sizeof(ipcfg), gw, sizeof(gw)) &&
        static_ip_apply(ipcfg, gw, ip, sizeof(ip)))
        return true;
    log_msg("dhcp: no lease on wlan0 (tools present: see daemon.log)");
    return false;
}

/* Radio-level truth: `iw dev wlan0 link` reports the association even when our
 * supplicant is not the owner of the link.  On this unit that happened - the
 * status showed ssid/signal while wpa_state stayed DISCONNECTED - which made
 * the daemon believe none of the configured networks were visible and tear the
 * link down again and again. */
static bool iw_link_ssid(char *out, size_t n)
{
    char buf[4096];
    if (sh_out(buf, sizeof(buf), "iw dev wlan0 link 2>/dev/null") != 0) return false;
    const char *p = strstr(buf, "SSID: ");
    if (!p) return false;
    p += 6;
    size_t i = 0;
    while (*p && *p != '\n' && i + 1 < n) out[i++] = *p++;
    out[i] = 0;
    while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\r')) out[--i] = 0;
    return i > 0;
}

/* SSID compare that tolerates the whitespace an imported wifi.txt can carry:
 * the association was up ("iw dev wlan0 link" showed SSID example-net) while
 * the daemon insisted none of the configured networks was visible, because the
 * configured value had a trailing space/CR. */
static bool ssid_same(const char *a, const char *b)
{
    while (*a == ' ' || *a == '\t') a++;
    while (*b == ' ' || *b == '\t') b++;
    size_t la = strlen(a), lb = strlen(b);
    while (la && (a[la - 1] == ' ' || a[la - 1] == '\t' || a[la - 1] == '\r')) la--;
    while (lb && (b[lb - 1] == ' ' || b[lb - 1] == '\t' || b[lb - 1] == '\r')) lb--;
    return la == lb && la > 0 && !memcmp(a, b, la);
}

static bool iw_link_any_configured(void)
{
    char ssid[160];
    if (!iw_link_ssid(ssid, sizeof(ssid))) return false;
    for (int i = 0; i < WIFI_NETS_MAX; i++)
        if (net_ssid(i)[0] && ssid_same(ssid, net_ssid(i))) return true;
    return false;
}

static bool client_associated(void)
{
    /* The supplicant state alone is not authoritative: another owner can hold
     * the link while our control socket reports DISCONNECTED. */
    return wpa_state_completed() || iw_link_any_configured();
}

static bool client_service_ready(const char *service, const char *ip)
{
    char out[8192], compact[8192];
    if (sh_out(out, sizeof(out), "connmanctl services %s 2>/dev/null", service) != 0) return false;
    size_t at = 0;
    for (const char *p = out; *p && at + 1 < sizeof(compact); p++)
        if (!isspace((unsigned char)*p)) compact[at++] = *p;
    compact[at] = 0;
    if (!strstr(compact, "State=ready") && !strstr(compact, "State=online")) return false;
    char address[96]; snprintf(address, sizeof(address), "Address=%s", ip);
    const char *hit = strstr(compact, address);
    if (!hit) return false;
    char next = hit[strlen(address)];
    return next == ',' || next == ']' || next == '\0';
}

static bool client_wait_ip(const char *service, int attempts)
{
    for (int i = 0; i < attempts; i++) {
        char ip[64];
        if (wlan_ip(ip, sizeof(ip)) && client_station_net() == g_client_net && client_service_ready(service, ip)) {
            set_msg("client connected to '%s' (%s)", net_ssid(g_client_net), ip);
            return true;
        }
        if (g_stop) return false;
        /* Keep the UI live during the wait. */
        if ((i % 4) == 3) write_status();
        usleep(500000);
    }
    return false;
}

static bool client_connman_find(char *service, size_t service_n)
{
    char out[32768];
    for (int i = 0; i < 16; i++) {
        if (sh_out(out, sizeof(out), "connmanctl services 2>/dev/null") == 0) {
            int net = find_service_any(out, service, service_n, NULL, 0);
            if (net >= 0) {
                g_client_net = net;
                return true;
            }
        }
        usleep(500000);
    }
    return false;
}

typedef struct { bool registered, secret_sent, connected, failed; } agent_state_t;

/* This is deliberately driven by received prompts, not elapsed sleeps. It
 * also gives the tests the exact credential-interaction state machine. */
static bool agent_reply(agent_state_t *s, const char *received,
                        const char *service, char *reply, size_t n)
{
    reply[0] = 0;
    if (strstr(received, "Error") || strstr(received, "connect-failed") ||
        strstr(received, "cancelled") || strstr(received, "Retry (yes/no)")) {
        s->failed = true;
        return false;
    }
    if (!s->registered && strstr(received, "Agent registered")) {
        s->registered = true;
        snprintf(reply, n, "connect %s\n", service);
    } else if (s->registered && strstr(received, "Passphrase?")) {
        const char *psk = net_psk(g_client_net);
        if (s->secret_sent || !psk[0]) { s->failed = true; return false; }
        s->secret_sent = true;
        snprintf(reply, n, "%s\n", psk);
    } else if (s->registered && (strstr(received, "Connected ") ||
                                strstr(received, "Connection successful"))) {
        s->connected = true;
    }
    return true;
}

/* Keep ConnMan as the sole association/DHCP owner. Credentials travel only
 * over the child's stdin after RequestInput; never a script, argv or log. */
static bool client_connman_agent(const char *service)
{
    const char *psk = net_psk(g_client_net);
    if (strchr(psk, '\n') || strchr(psk, '\r')) {
        log_msg("client: passphrase contains a newline; refusing agent flow");
        return false;
    }

    int in[2], out[2];
    if (pipe2(in, O_CLOEXEC) != 0) return false;
    if (pipe2(out, O_CLOEXEC) != 0) { close(in[0]); close(in[1]); return false; }
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL);
        dup2(in[0], STDIN_FILENO);
        dup2(out[1], STDOUT_FILENO); dup2(out[1], STDERR_FILENO);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        execlp("connmanctl", "connmanctl", (char *)NULL);
        _exit(127);
    }
    close(in[0]); close(out[1]);
    if (pid < 0) { close(in[1]); close(out[0]); return false; }
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    agent_state_t state = {0};
    char received[8192] = "";
    size_t used = 0;
    bool reaped = false;
    int st = 0;
    (void)write(in[1], "agent on\n", 9);
    int64_t deadline = now_ms() + 45000;
    while (!g_stop && now_ms() < deadline && !state.failed && !state.connected) {
        char chunk[512];
        ssize_t nr = read(out[0], chunk, sizeof(chunk));
        if (nr > 0) {
            if (used + (size_t)nr >= sizeof(received)) { state.failed = true; break; }
            memcpy(received + used, chunk, (size_t)nr); used += (size_t)nr;
            received[used] = 0;
            char reply[512];
            agent_reply(&state, received, service, reply, sizeof(reply));
            if (reply[0]) {
                size_t len = strlen(reply);
                if (write(in[1], reply, len) != (ssize_t)len) state.failed = true;
                memset(reply, 0, sizeof(reply));
                used = 0; received[0] = 0;
            }
        } else if (nr == 0) { break; }
        if (waitpid(pid, &st, WNOHANG) == pid) { reaped = true; break; }
        struct pollfd pfd = {.fd = out[0], .events = POLLIN};
        poll(&pfd, 1, 100);
    }
    /* No raw interactive transcript: it may echo credentials or cached keys. */
    log_msg("ConnMan agent: registered=%d requested_key=%d connected=%d failed=%d",
            state.registered, state.secret_sent, state.connected, state.failed);
    close(in[1]); close(out[0]);
    if (!reaped) {
        kill(pid, SIGKILL);
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    }
    return !g_stop && state.connected && !state.failed;
}

/* Match a scan_results row against a configured SSID.  wpa_cli prints the SSID
 * as the final tab-separated column; a plain substring could match a suffix. */
static bool scan_contains_ssid(const char *scan, const char *ssid)
{
    if (!scan || !ssid || !ssid[0]) return false;
    size_t want = strlen(ssid);
    for (const char *line = scan; *line;) {
        const char *end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) : strlen(line);
        const char *field = line + len;
        while (field > line && (field[-1] == '\t' || field[-1] == ' ')) field--;
        const char *start = field;
        while (start > line && start[-1] != '\t') start--;
        while (start < field && (*start == ' ' || *start == '\t')) start++;
        if ((size_t)(field - start) == want && !memcmp(start, ssid, want)) return true;
        if (!end) break;
        line = end + 1;
    }
    return false;
}

static bool client_connect(void)
{
    if (net_total() == 0) {
        set_msg("no client SSID imported (use wifi.txt)");
        return false;
    }
    /* Validate every configured network's key up front: the connect target
     * is chosen by scan visibility, so a bad key must fail before the
     * 20-60s stack bring-up, not after it. */
    for (int i = 0; i < WIFI_NETS_MAX; i++) {
        const char *ssid = net_ssid(i);
        if (!ssid[0]) continue;
        size_t keylen = strlen(net_psk(i));
        if (keylen && (keylen < 8 || keylen > 64 ||
            (keylen == 64 && strspn(net_psk(i), "0123456789abcdefABCDEF") != 64))) {
            set_msg("client: WPA key for '%s' must be 8-63 characters or 64 hexadecimal digits", ssid);
            return false;
        }
    }
    /* Already associated? Then leave the link alone and just take an address.
     * The teardown path below bounces wlan0 and would drop a working link - that
     * is what kept the association flapping every watchdog tick. */
    {
        char ip[64] = "";
        if (client_associated()) {
            if (wlan_ip_station(ip, sizeof(ip))) {
                set_msg("client connected to '%s' (%s)", net_ssid(g_client_net), ip);
                return true;
            }
            if (dhcp_acquire()) {
                wlan_ip(ip, sizeof(ip));
                set_msg("client connected to '%s' (%s)", net_ssid(g_client_net), ip);
                return true;
            }
            log_msg("client: link is up but no address yet; continuing without teardown");
        }
    }
    if (!ensure_station_ready()) {
        set_msg("client: WiFi stack not ready");
        return false;
    }

    iface_up();
    bool station = false;
    for (int i = 0; i < 20 && !g_stop; i++) {
        char info[2048];
        if (sh_out(info, sizeof(info), "iw dev wlan0 info 2>/dev/null") == 0 && strstr(info, "type managed")) {
            station = true; break;
        }
        usleep(250000);
    }
    if (!station) {
        set_msg("client: AP teardown did not yield a managed station interface");
        return false;
    }
    /* Without a control socket the daemon is blind: wpa_cli answers "Failed to
     * connect to non-global ctrl_ifname", client_associated() stays false and every
     * apply ends with "none of the configured network visible" - which reads like a
     * missing hotspot but is really a missing supplicant socket (2026-11-26 10:47
     * run: the directory existed and was EMPTY).  Say it plainly, with the two facts
     * that tell the two causes apart. */
    if (!wpa_ping()) {
        char who[320];
        snprintf(who, sizeof(who),
                 "no supplicant control socket in " WPA_CTRL_DIR
                 " (supplicant pid=%d, /usr/sbin/wpa_supplicant=%s)",
                 pid_by_executable("wpa_supplicant"),
                 file_exists("/usr/sbin/wpa_supplicant") ? "present" : "MISSING");
        log_msg("client: %s - wpa_cli cannot see or steer the radio", who);
        set_msg("client: %s", who);
    }
    sh("connmanctl scan wifi 2>/dev/null");

    char service[256];
    bool found = client_connman_find(service, sizeof(service));
    if (!found) {
        /* No ConnMan wifi technology on this unit: the profiles live in our own
         * supplicant config (ensure_wpa_conf), so wait for the association there
         * and take the lease ourselves. */
        /* One window is not enough: on 2026-11-30 12:43-12:45 the same radio
         * joined in ~35 s on the THIRD attempt after two attempts that each gave
         * up within 28-32 s (one of them was cancelled by the installer's own
         * apply), and the UI then looked like "wifi will not come back" until a
         * manual reconnect.  Retry the join with an explicit reassociate, so a
         * hotspot/key verdict needs several expired windows. */
        bool assoc = false;
        for (int attempt = 0; attempt < CLIENT_JOIN_ATTEMPTS && !g_stop && !assoc; attempt++) {
            if (attempt > 0) {
                log_msg("client: join attempt %d/%d (no association in the previous %d s window)",
                        attempt + 1, CLIENT_JOIN_ATTEMPTS, CLIENT_JOIN_WINDOW_S);
                sh("wpa_cli -p " WPA_CTRL_DIR " -i wlan0 reassociate >/dev/null 2>&1");
            }
            for (int i = 0; i < CLIENT_JOIN_WINDOW_S * 2 && !g_stop; i++) {
                if (client_associated()) { assoc = true; break; }
                usleep(500000);
            }
            /* The link can appear at the very end of a window (the log shows the
             * SSIDs matching only then), so re-check the radio instead of
             * trusting the loop result. */
            if (!assoc && iw_link_any_configured()) assoc = true;
        }
        /* A newer request (the installer's apply, a restart, a mode change)
         * cancels the join.  That is not a hotspot/key failure, so it must not
         * be reported as one. */
        if (g_stop) {
            log_msg("client: join cancelled by a newer request; the radio is left to the next apply");
            return false;
        }
        if (assoc && dhcp_acquire()) {
            char ip[64] = "";
            wlan_ip(ip, sizeof(ip));
            set_msg("client connected to '%s' (%s)", net_ssid(g_client_net), ip);
            return true;
        }
        /* Say what the radio actually sees, so the mismatch is readable from the
         * log instead of guessed. */
        {
            char live[160] = "";
            if (iw_link_ssid(live, sizeof(live)) && live[0])
                log_msg("client: iw link SSID '%s' vs configured '%s' (match=%d)",
                        live, net_ssid(0), ssid_same(live, net_ssid(0)));
            else
                log_msg("client: no iw link and no supplicant completion; configured '%s'",
                        net_ssid(0));
        }
        log_msg("client: this join used the supported ap_scan=1 scan path");
        char scan_results[2048] = "";
          bool have_scan = sh_out(scan_results, sizeof(scan_results),
                                 "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 scan_results 2>/dev/null") == 0;
        int visible = 0;
          if (have_scan) {
              for (int i = 0; i < WIFI_NETS_MAX; i++)
                  if (scan_contains_ssid(scan_results, net_ssid(i))) visible++;
              log_msg("client: scan readback configured_visible=%d of %d", visible, net_total());
          }
          if (iw_link_any_configured())
              set_msg("client: associated to '%s' but no address (DHCP/static address unavailable)",
                    net_ssid(g_client_net));
          else if (have_scan)
              set_msg("client: no association after scan (%d of %d configured networks visible); check hotspot/key and daemon log",
                    visible, net_total());
          else
              set_msg("client: no association and scan readback unavailable; check hotspot/key and daemon log");
        return false;
    }
    if (client_associated() && client_wait_ip(service, 2)) return true;
    /* Radio truth first.  On this unit the supplicant completes the association
     * (CTRL-EVENT-CONNECTED) while ConnMan has no service for our SSID, so asking
     * ConnMan first burned the whole agent timeout (~30 s) and then reported
     * "expected station association/address not ready" on a link that was up
     * (2026-11-24 strong-repeat log).  The reverse order costs one iw call. */
    if (client_associated() || iw_link_any_configured()) {
        char ipr[64] = "";
        if (dhcp_acquire() || (wlan_ip(ipr, sizeof(ipr)) && ipr[0])) {
            if (!ipr[0]) wlan_ip(ipr, sizeof(ipr));
            set_msg("client connected to '%s' (%s) via the radio (no ConnMan service)",
                    net_ssid(g_client_net), ipr);
            return true;
        }
    }
    /* When our own supplicant owns the interface (it started without -u, because
     * the D-Bus name was taken), ConnMan cannot drive it, so the agent below can
     * only time out - and it did that BEFORE the radio was consulted: 2026-11-25
     * daemon.log shows "ConnMan agent: registered=1 requested_key=1 connected=0
     * failed=1" followed 42 s later by "expected station association/address not
     * ready (agent failed or timed out)", while the link came up seconds after the
     * window and the stage reported FAIL (3 beeps).  Wait for the radio first, in the
     * same budget, when we are the supplicant's owner. */
    if (g_supp_no_dbus) {
        /* 60 s, not 20: on this unit the association landed ~35-40 s after the
         * supplicant start (2026-11-25: started 17:10:51, agent still saw no link at
         * 17:11:07, and the link was up by 17:11:4x).  A 20 s window gave up just
         * before the link appeared and handed an unusable agent 85 s. */
        for (int i = 0; i < 120 && !g_stop; i++) {
            if (client_associated() || iw_link_any_configured()) {
                char ip[64] = "";
                if (dhcp_acquire() || (wlan_ip(ip, sizeof(ip)) && ip[0])) {
                    if (!ip[0]) wlan_ip(ip, sizeof(ip));
                    set_msg("client connected to '%s' (%s) via the radio (own supplicant)",
                            net_ssid(g_client_net), ip);
                    return true;
                }
            }
            usleep(500000);
        }
        log_msg("client: own supplicant did not associate within 60 s; trying the ConnMan agent");
    }
    bool agent_ok = client_connman_agent(service);
    /* A cached connection can finish between the precheck and connect reply
     * (including an AlreadyConnected error). Actual identity/DHCP readback is
     * authoritative, not the CLI's wording or exit code. */
    if (client_wait_ip(service, 40)) return true;

    /* This unit lists a wifi technology in ConnMan but never a service for our
     * SSID (supplicantmanager is masked), so the ConnMan path can never complete
     * even when the radio IS associated.  Treating that as a failure made the
     * daemon deauthenticate a working link (CTRL-EVENT-DISCONNECTED reason=3,
     * locally_generated=1) and retry forever - the 2026-11-24 daemon.log loop
     * "expected station association/address not ready".  Fall back to the
     * radio-level truth and take the lease ourselves. */
    if (client_associated() || iw_link_any_configured()) {
        char ip[64] = "";
        if (dhcp_acquire() || (wlan_ip(ip, sizeof(ip)) && ip[0])) {
            if (!ip[0]) wlan_ip(ip, sizeof(ip));
            set_msg("client connected to '%s' (%s) via the radio (no ConnMan service)",
                    net_ssid(g_client_net), ip);
            return true;
        }
        set_msg("client: associated to '%s' but no address (no DHCP client on this unit; set static_ip)",
                net_ssid(g_client_net));
        return false;
    }

    char st[2048];
    sh_out(st, sizeof(st), "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 status 2>/dev/null");
    set_msg("client: expected station association/address not ready for '%s'%s",
            net_ssid(g_client_net), agent_ok ? "" : " (agent failed or timed out)");
    return false;
}

/* ------------------------------------------------------------------ */
/* SSH                                                                 */
/* ------------------------------------------------------------------ */

static void fw_tool(char *out, size_t n)
{
    if (file_exists("/usr/sbin/iptables")) {
        str_copy(out, n, "/usr/sbin/iptables");
        return;
    }
    if (file_exists("/sbin/iptables")) {
        str_copy(out, n, "/sbin/iptables");
        return;
    }
    const char *multi = "/usr/sbin/xtables-multi";
    if (file_exists(multi)) {
        mkdir(APP_DIR "/bin", 0755);
        unlink(APP_DIR "/bin/iptables");
        if (symlink(multi, APP_DIR "/bin/iptables") == 0) {
            str_copy(out, n, APP_DIR "/bin/iptables");
            return;
        }
        str_copy(out, n, multi);
        return;
    }
    str_copy(out, n, "iptables");
}

/* Dedicated chains make cleanup independent of a cancelled child's port
 * handoff, and never remove an identical vendor/owner INPUT accept rule.
 * The chain is hooked into INPUT (inbound CarPlay/mDNS/SSH) and OUTPUT
 * (outbound mDNS announcements): the vendor HARDEN_LOUT chain silently
 * drops all multicast (224.0.0.0/4 and ff00::/8) unless a rule accepts
 * it first, and the stock rules only do that for ncm0 — without the
 * OUTPUT hook the phone can never see the car's _airplay._tcp records
 * even with the AP up. */
static bool fw_chain_ensure(const char *tool, const char *chain)
{
    sh("%s -N %s 2>/dev/null", tool, chain);
    if (sh("%s -C INPUT -i wlan0 -j %s 2>/dev/null", tool, chain) != 0 &&
        sh("%s -I INPUT -i wlan0 -j %s 2>/dev/null", tool, chain) != 0) {
        log_msg("cannot install owned firewall chain %s (INPUT)", chain);
        return false;
    }
    if (sh("%s -C OUTPUT -o wlan0 -j %s 2>/dev/null", tool, chain) != 0 &&
        sh("%s -I OUTPUT -o wlan0 -j %s 2>/dev/null", tool, chain) != 0) {
        log_msg("cannot install owned firewall chain %s (OUTPUT)", chain);
        return false;
    }
    return true;
}

/* Client mode asked the radio for a lease and got none - on every DHCP client, with
 * the same "DISCOVER sent" and no OFFER (2026-11-26 11:58 run: our client, the
 * busybox fallback and the vendor's own DHCP helper all repeated it).  The unit's
 * firewall explains it: INPUT policy is DROP, HARDEN only accepts
 * RELATED,ESTABLISHED (DHCP has no connection state, so a broadcast reply is NEW)
 * and the only udp/67 accept lives in CARPLAY_IN, which is reached from ncm0, not
 * from wlan0.  The OFFER to udp/68 was therefore dropped before any client could
 * see it.  Open exactly that hole, in our own chain, and only for wlan0. */
static bool fw_open_dhcp(void)
{
    char tool[256];
    fw_tool(tool, sizeof(tool));
    if (!fw_chain_ensure(tool, "WIFI_APP_DHCP")) return false;
    if (sh("%s -C WIFI_APP_DHCP -i wlan0 -p udp --dport 68 -j ACCEPT 2>/dev/null", tool) != 0 &&
        sh("%s -A WIFI_APP_DHCP -i wlan0 -p udp --dport 68 -j ACCEPT 2>/dev/null", tool) != 0) {
        log_msg("dhcp: cannot open udp/68 for wlan0 in WIFI_APP_DHCP");
        return false;
    }
    /* The DHCP server's answer comes from udp/67; keep that direction explicit so a
     * stricter INPUT policy later cannot silently kill the lease again. */
    if (sh("%s -C WIFI_APP_DHCP -i wlan0 -p udp --sport 67 -j ACCEPT 2>/dev/null", tool) != 0 &&
        sh("%s -A WIFI_APP_DHCP -i wlan0 -p udp --sport 67 -j ACCEPT 2>/dev/null", tool) != 0) {
        log_msg("dhcp: cannot open udp/67 for wlan0 in WIFI_APP_DHCP");
        return false;
    }
    return true;
}

static void fw_chain_close(const char *tool, const char *chain)
{
    for (int i = 0; i < 4 && sh("%s -C INPUT -i wlan0 -j %s 2>/dev/null", tool, chain) == 0; i++)
        sh("%s -D INPUT -i wlan0 -j %s 2>/dev/null", tool, chain);
    for (int i = 0; i < 4 && sh("%s -C OUTPUT -o wlan0 -j %s 2>/dev/null", tool, chain) == 0; i++)
        sh("%s -D OUTPUT -o wlan0 -j %s 2>/dev/null", tool, chain);
    sh("%s -F %s 2>/dev/null", tool, chain);
    sh("%s -X %s 2>/dev/null", tool, chain);
}

/* 260820 adds a persistent "offline firewall" mode.  Its only writer is
 * iptables-manager.sh (the factory/MP test apps can call it), the flag lives on
 * /rw_data so it survives every update, and mode=1 flushes ALL chains - including
 * the WIFI_APP_CP/WIFI_APP_SSH hooks this daemon relies on - then loads a whitelist
 * limited to rmnet_usb0 (DNS, 5200/5201, ICMP).  Result: no DHCP to AP clients, no
 * SSH on 2222, no mDNS, and no other symptom.  We cannot clear someone else's
 * firewall policy, but we must not report a healthy AP over it. */
static int firewall_offline(void)
{
    char buf[16] = "";
    if (read_file("/rw_data/firewall/firewall_mode", buf, sizeof(buf)) <= 0) return 0;
    return atoi(buf) == 1;
}

static bool fw_open(int port)
{
    char tool[256];
    fw_tool(tool, sizeof(tool));
    if (firewall_offline())
        log_msg("firewall: offline mode is set (/rw_data/firewall/firewall_mode=1) - its flush removes the WIFI_APP_SSH hook and the rmnet_usb0-only whitelist blocks SSH/DHCP/mDNS; clear it with 'iptables-manager.sh offline 0'");
    if (!fw_chain_ensure(tool, "WIFI_APP_SSH")) return false;
    return sh("%s -C WIFI_APP_SSH -p tcp --dport %d -j ACCEPT 2>/dev/null", tool, port) == 0 ||
           sh("%s -I WIFI_APP_SSH -p tcp --dport %d -j ACCEPT 2>/dev/null", tool, port) == 0;
}

static void fw_close(int port)
{
    char tool[256];
    fw_tool(tool, sizeof(tool));
    sh("%s -D WIFI_APP_SSH -p tcp --dport %d -j ACCEPT 2>/dev/null",
       tool, port);
}

static void fw6_tool(char *out, size_t n)
{
    if (file_exists("/usr/sbin/ip6tables")) {
        str_copy(out, n, "/usr/sbin/ip6tables");
        return;
    }
    if (file_exists("/sbin/ip6tables")) {
        str_copy(out, n, "/sbin/ip6tables");
        return;
    }
    const char *multi = "/usr/sbin/xtables-multi";
    if (file_exists(multi)) {
        mkdir(APP_DIR "/bin", 0755);
        unlink(APP_DIR "/bin/ip6tables");
        if (symlink(multi, APP_DIR "/bin/ip6tables") == 0) {
            str_copy(out, n, APP_DIR "/bin/ip6tables");
            return;
        }
        str_copy(out, n, multi);
        return;
    }
    str_copy(out, n, "ip6tables");
}

static bool fw6_port_add(const char *proto, int port)
{
    char tool[256];
    fw6_tool(tool, sizeof(tool));
    if (!fw_chain_ensure(tool, "WIFI_APP_CP")) return false;
    return sh("%s -C WIFI_APP_CP -p %s --dport %d -j ACCEPT 2>/dev/null", tool, proto, port) == 0 ||
           sh("%s -I WIFI_APP_CP -p %s --dport %d -j ACCEPT 2>/dev/null", tool, proto, port) == 0;
}

static bool fw_port_add(const char *proto, int port)
{
    char tool[256];
    fw_tool(tool, sizeof(tool));
    if (!fw_chain_ensure(tool, "WIFI_APP_CP")) return false;
    return sh("%s -C WIFI_APP_CP -p %s --dport %d -j ACCEPT 2>/dev/null", tool, proto, port) == 0 ||
           sh("%s -I WIFI_APP_CP -p %s --dport %d -j ACCEPT 2>/dev/null", tool, proto, port) == 0;
}

static bool carplay_fw_open(void)
{
    /* AirPlay / CarPlay / DHCP / mDNS on the AP interface.  The stock
     * firewall only opens these on ncm0 (USB CarPlay); wireless needs
     * its own wlan0 rules. */
    bool ok = true;
    const int udp[] = {67, 5353, 5020, 6000, 6003, 6011};
    const int tcp[] = {5000, 5001, 6030, 7000};
    for (size_t i = 0; i < sizeof(udp)/sizeof(udp[0]); i++) if (!fw_port_add("udp", udp[i])) ok = false;
    for (size_t i = 0; i < sizeof(tcp)/sizeof(tcp[0]); i++) if (!fw_port_add("tcp", tcp[i])) ok = false;

    /* mDNS and AirPlay also arrive over IPv6 link-local. */
    const int udp6[] = {5353, 6000, 6003, 6011};
    const int tcp6[] = {5000, 5001, 7000};
    for (size_t i = 0; i < sizeof(udp6)/sizeof(udp6[0]); i++) if (!fw6_port_add("udp", udp6[i])) ok = false;
    for (size_t i = 0; i < sizeof(tcp6)/sizeof(tcp6[0]); i++) if (!fw6_port_add("tcp", tcp6[i])) ok = false;
    return ok;
}

static void carplay_fw_close(void)
{
    char tool[256];
    fw_tool(tool, sizeof(tool)); fw_chain_close(tool, "WIFI_APP_CP");
    fw6_tool(tool, sizeof(tool)); fw_chain_close(tool, "WIFI_APP_CP");
}

static bool line_prefix_present(const char *path, const char *prefix)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    size_t n = strlen(prefix);
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, prefix, n)) {
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

static int append_line(const char *path, const char *line)
{
    /* Open read+write: pread() on an O_WRONLY descriptor fails, which used
     * to concatenate a new account entry onto a file lacking a final \n. */
    int fd = open(path, O_RDWR | O_CREAT | O_APPEND, 0644);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) == 0 && st.st_size > 0) {
        char last = 0;
        if (pread(fd, &last, 1, st.st_size - 1) == 1 && last != '\n')
            (void)write(fd, "\n", 1);
    }
    (void)write(fd, line, strlen(line));
    (void)write(fd, "\n", 1);
    close(fd);
    return 0;
}

static bool ensure_line(const char *path, const char *prefix, const char *line)
{
    if (line_prefix_present(path, prefix)) return true;
    char marker[512] = "";
    if (!strcmp(prefix, "car:")) {
        mkdir(VBT_BAK_DIR, 0700);
        mkdir(VBT_BAK_DIR "/accounts", 0700);
        const char *base = strrchr(path, '/');
        snprintf(marker, sizeof(marker), VBT_BAK_DIR "/accounts/%s", base ? base + 1 : path);
        if (write_file_atomic(marker, line, 0600) != 0) return false;
    }
    bool ok = append_line(path, line) == 0;
    if (!ok && marker[0]) unlink(marker);
    return ok;
}

/*
 * /etc/passwd is a symlink to /tmp/passwd on this firmware.  esinit
 * rewrites /tmp/passwd from /etc/passwd.legacy or /etc/passwd.secure on
 * every boot, so the user must live in those templates too.  This guard
 * covers the current boot and any template the installer missed.
 */
static bool ensure_car_user(void)
{
#ifdef WIFI_TEST
    return true; /* never touch host accounts from the unit-test binary */
#endif
    bool ok = true;

    if (!ensure_line("/etc/passwd", "car:", CAR_PASSWD_LINE))
        ok = false;

    const char *pw_templates[] = {
        "/etc/passwd.legacy",
        "/etc/passwd.secure",
        NULL
    };
    for (int i = 0; pw_templates[i]; i++) {
        if (file_exists(pw_templates[i]))
            (void)ensure_line(pw_templates[i], "car:", CAR_PASSWD_LINE);
    }

    const char *shadow = file_exists("/etc/shadow.Global")
                         ? "/etc/shadow.Global" : "/etc/shadow";
    if (!ensure_line(shadow, "car:", CAR_SHADOW_LINE))
        ok = false;
    if (strcmp(shadow, "/etc/shadow") && file_exists("/etc/shadow"))
        (void)ensure_line("/etc/shadow", "car:", CAR_SHADOW_LINE);

    if (file_exists("/tmp/shells"))
        (void)ensure_line("/tmp/shells", "/bin/sh", "/bin/sh");

    if (!ok)
        log_msg("ensure_car_user: could not persist car user");
    else
        log_msg("ensure_car_user: car user present");
    return ok;
}

static bool port_listening(int port)
{
    const char *files[] = { "/proc/net/tcp", "/proc/net/tcp6", NULL };
    for (int i = 0; files[i]; i++) {
        FILE *f = fopen(files[i], "r");
        if (!f) continue;
        char line[512];
        if (!fgets(line, sizeof(line), f)) {
            fclose(f);
            continue;
        }
        while (fgets(line, sizeof(line), f)) {
            char local[128], remote[128];
            unsigned st = 0;
            if (sscanf(line, " %*d: %127s %127s %x", local, remote, &st) != 3)
                continue;
            char *colon = strrchr(local, ':');
            if (!colon) continue;
            int p = (int)strtol(colon + 1, NULL, 16);
            if (p == port && st == 0x0A) {
                fclose(f);
                return true;
            }
        }
        fclose(f);
    }
    return false;
}

static int choose_ssh_port(int desired)
{
    if (desired <= 0 || desired > 65535) desired = SSH_DEFAULT_PORT;
    if (!port_listening(desired)) return desired;
    for (int p = SSH_DEFAULT_PORT; p <= SSH_FALLBACK_LAST; p++) {
        if (p == desired) continue;
        if (!port_listening(p)) return p;
    }
    return 0;
}

static bool pid_is_our_dropbear(int pid)
{
    if (pid <= 1) return false;
    char path[64], cmd[2048];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int n = read_file(path, cmd, sizeof(cmd));
    if (n <= 0) return false;
    /* argv[0], not arbitrary shell text or dropbearkey arguments. */
    return !strcmp(cmd, DROPBEAR_BIN) || !strcmp(cmd, DROPBEAR_MULTI);
}

static int owned_dropbear_pid(void)
{
    DIR *d = opendir("/proc");
    if (!d) return -1;
    struct dirent *de;
    int pid = -1;
    while ((de = readdir(d))) {
        if (isdigit((unsigned char)de->d_name[0]) && pid_is_our_dropbear(atoi(de->d_name))) {
            pid = atoi(de->d_name); break;
        }
    }
    closedir(d);
    return pid;
}

/* Is anything LISTENing on this port?  /proc/net/tcp is always present (ss may
 * not be), and state 0A is LISTEN.  Used to notice a listener somebody else
 * started, so an apply does not kill a working SSH session to replace it. */
static bool ssh_listening(int port)
{
    char hexport[8];
    snprintf(hexport, sizeof(hexport), ":%04X", port & 0xffff);
    const char *files[] = { "/proc/net/tcp", "/proc/net/tcp6" };
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(files[i], "r");
        if (!f) continue;
        char line[512];
        if (!fgets(line, sizeof(line), f)) { fclose(f); continue; }  /* header */
        while (fgets(line, sizeof(line), f)) {
            char local[128], remote[128], st[16];
            if (sscanf(line, " %*d: %127s %127s %15s", local, remote, st) != 3) continue;
            if (!strcmp(st, "0A") && strstr(local, hexport)) { fclose(f); return true; }
        }
        fclose(f);
    }
    return false;
}

static bool ssh_running(void)
{
    char buf[64];
    if (read_file(SSH_PID, buf, sizeof(buf)) > 0) {
        int pid = atoi(buf);
        if (pid_is_our_dropbear(pid)) return true;
    }
    return owned_dropbear_pid() > 0;
}

static void ssh_stop(void)
{
    char buf[64];
    if (read_file(SSH_PID, buf, sizeof(buf)) > 0) {
        int pid = atoi(buf);
        if (pid_is_our_dropbear(pid))
            kill_pid(pid);
    }
    DIR *d = opendir("/proc");
    if (d) {
        struct dirent *de;
        while ((de = readdir(d))) {
            int pid = atoi(de->d_name);
            if (pid_is_our_dropbear(pid)) kill_pid(pid);
        }
        closedir(d);
    }
    for (int i = 0; i < 10; i++) {
        int pid = owned_dropbear_pid();
        if (pid <= 0) break;
        if (i == 9 && pid_is_our_dropbear(pid)) kill(pid, SIGKILL);
        usleep(50000);
    }
    char tool[256]; fw_tool(tool, sizeof(tool));
    fw_chain_close(tool, "WIFI_APP_SSH");
    g_ssh_active_port = 0;
    g_ssh_port_fallback = false;
    g_ssh_bound_ip[0] = 0;
    unlink(SSH_PID);
    unlink(SSH_BOUND);
}

/* Every IPv4 address the WiFi interface has, as dropbear -p arguments.
 *
 * One address is not enough: in AP mode the tether address and, right after a
 * role change, the old station address can both be relevant, and dropbear
 * keeps listening on whatever it was started with.  On 2026-11-30 the AP was up
 * on the tether address and handed out a DHCP lease, but dropbear was still
 * bound to the station address - every port was closed from the AP side, so the
 * owner could not SSH in until the role was switched back.  Bind to all of the
 * interface addresses instead; rmnet (cellular) is never included. */
static void wlan_listen_specs(const char *iface, int port, const char *fallback,
                              char *out, size_t n)
{
    out[0] = 0;
    char cmd[160], text[1024];
    snprintf(cmd, sizeof(cmd), "ip -4 -o addr show dev %s 2>/dev/null", iface);
    if (sh_out(text, sizeof(text), cmd) == 0) {
        char *line = text;
        while (line && *line) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = 0;
            char *inet = strstr(line, "inet ");
            if (inet) {
                inet += 5;
                char addr[64];
                size_t i = 0;
                while (inet[i] && inet[i] != '/' && inet[i] != ' ' && i < sizeof(addr) - 1) {
                    addr[i] = inet[i];
                    i++;
                }
                addr[i] = 0;
                /* link-local autoconf addresses are noise for a listener */
                if (i > 0 && strncmp(addr, "169.254.", 8) != 0) {
                    char one[96];
                    snprintf(one, sizeof(one), "-p %s:%d", addr, port);
                    if (out[0]) strncat(out, " ", n - strlen(out) - 1);
                    strncat(out, one, n - strlen(out) - 1);
                }
            }
            line = nl ? nl + 1 : NULL;
        }
    }
    if (!out[0] && fallback && *fallback)
        snprintf(out, n, "-p %s:%d", fallback, port);
}

static bool ssh_start(void)
{
    char ip[64] = "";
    bool ready = false;
    int ap_state = AP_UNKNOWN;
    if (g_cfg.wlan_on && g_cfg.mode == MODE_CARPLAY) {
        ap_probe_t p;
        ap_probe(&p);
        ap_state = (int)p.state;
        ready = p.state == AP_READY;
        if (ready) str_copy(ip, sizeof(ip), p.ip);
        /* There is no AP address to listen on when the vendor refused the
         * tether.  A station address on the same interface serves SSH just as
         * well and is the only way to reach the box during the cooldown. */
        else if (p.state == AP_ABSENT && (g_ap_station_fallback || tether_rejected_active()) &&
                 wlan_ip_station(ip, sizeof(ip))) {
            log_msg("ssh: AP unavailable; listening on fallback station address %s", ip);
            ready = true;
        }
    } else if (g_cfg.wlan_on && wlan_ip_station(ip, sizeof(ip))) {
        /* Any IPv4 on wlan0 is enough to listen on, in every mode.  Keying this on
         * MODE_CLIENT left SSH "Stopped" while the unit was in AP mode even though
         * the interface had an address (2026-11-24 WiFi page screenshot: mode
         * Android Auto AP, SSH Stopped).  The AP branch above still wins when the
         * access point really reports an address. */
        /* An IPv4 address on wlan0 is enough to start listening: requiring the
         * association as well left SSH deferred on units where the link is up but
         * the stack cannot report it (and a static address works without it).
         * The log says which of the two was missing. */
        if (!client_associated())
            log_msg("ssh: wlan0 has %s but the association is unconfirmed", ip);
        /* An associated link with an IPv4 address IS the ready state here.
         * The old extra check demanded that ConnMan report the service ready -
         * but this unit has no wifi technology at all (supplicantmanager is
         * masked), so its service list never contains our network and SSH stayed
         * deferred forever with "requested WLAN role/address not ready". */
        ready = true;
    }
    if (!ready) {
        /* Name the reason and the worker phase: "SSH deferred" alone left the
         * on-car bundle unable to say whether the mode, the AP or a running
         * apply was responsible. */
        log_msg("ssh deferred: mode=%s wlan_on=%d ap_state=%d applying=%d worker_pid=%d",
                g_cfg.mode == MODE_CARPLAY ? "carplay" : g_cfg.mode == MODE_CLIENT ? "client" : "off",
                g_cfg.wlan_on, ap_state, g_apply_pid > 0 || g_work_pending, (int)g_apply_pid);
        ssh_stop();
        set_msg("SSH deferred: requested WLAN role/address not ready");
        return false;
    }
    if (!file_exists(DROPBEAR_BIN) && !file_exists(DROPBEAR_MULTI)) {
        set_msg("dropbear binary missing");
        return false;
    }
    if (ssh_running()) {
        ensure_car_user();
        /* Rebind when the set of addresses changed (a role switch adds or drops
         * one), not only when the ready-check address changed. */
        char want[192];
        wlan_listen_specs("wlan0", g_cfg.ssh_port, ip, want, sizeof(want));
        if (g_ssh_bound_ip[0] && !strcmp(g_ssh_bound_ip, want))
            return true;
        /* The stage starts dropbear itself when the apply cannot get a window
         * (2e8b474, wifi_logs_20261124210007).  That listener is started from
         * the same binary but with its own pid file, so ssh_stop() below used to
         * kill the very session the user was working through, a minute after it
         * came up.  Adopt a listener that is already up on our port: SSH keeps
         * running and the daemon simply records which address it belongs to. */
        if (!g_ssh_bound_ip[0] && ssh_listening(g_cfg.ssh_port)) {
            str_copy(g_ssh_bound_ip, sizeof(g_ssh_bound_ip), want);
            write_file_atomic(SSH_BOUND, want, 0600);
            g_ssh_active_port = g_cfg.ssh_port;
            log_msg("ssh: adopted the existing listener on port %d instead of restarting it", g_cfg.ssh_port);
            set_msg("SSH running on port %d (existing listener adopted)", g_cfg.ssh_port);
            return true;
        }
        /* The WLAN address changed, or the daemon restarted; rebind. */
        ssh_stop();
    }
    ensure_car_user();

    int chosen = choose_ssh_port(g_cfg.ssh_port);
    if (!chosen) {
        set_msg("SSH failed: no free port");
        return false;
    }
    if (chosen != g_cfg.ssh_port) {
        set_msg("SSH port %d busy; using %d", g_cfg.ssh_port, chosen);
        g_cfg.ssh_port = chosen;
        g_ssh_port_fallback = true;
        config_save();
    }

    mkdir(SSH_DIR, 0700);
    mkdir(SSH_HOME, 0700);
    mkdir(SSH_HOME "/.ssh", 0700);

    /* Replace (not append to) the effective authorized_keys: importing a new
     * key set must revoke the previous one.  write_file_atomic renames, so
     * dropbear never sees a half-written file. */
    if (file_exists(SSH_KEYS)) {
        char keys[16384];
        if (read_file(SSH_KEYS, keys, sizeof(keys)) > 0) {
            char eff[512];
            snprintf(eff, sizeof(eff), SSH_HOME "/.ssh/authorized_keys");
            if (write_file_atomic(eff, keys, 0600) != 0) {
                log_msg("cannot write effective authorized_keys: %s", strerror(errno));
                set_msg("SSH not started: effective key replacement failed");
                return false;
            }
        } else {
            set_msg("SSH not started: imported keys are empty or unreadable");
            return false;
        }
    } else {
        unlink(SSH_HOME "/.ssh/authorized_keys");
    }

    g_ssh_active_port = g_cfg.ssh_port;
    if (!fw_open(g_ssh_active_port)) {
        set_msg("SSH not started: owned firewall rule could not be installed");
        g_ssh_active_port = 0;
        return false;
    }

    const char *bin = file_exists(DROPBEAR_BIN) ? DROPBEAR_BIN : DROPBEAR_MULTI;
    const char *keygen = file_exists(DROPBEAR_KEY) ? DROPBEAR_KEY : NULL;
    char edkey[512], rsakey[512];
    snprintf(edkey, sizeof(edkey), SSH_DIR "/dropbear_ed25519_host_key");
    snprintf(rsakey, sizeof(rsakey), SSH_DIR "/dropbear_rsa_host_key");

    if (keygen) {
        if (!file_exists(edkey))
            sh("%s -t ed25519 -f %s >> " APP_DIR "/ssh.log 2>&1", keygen, edkey);
        if (!file_exists(rsakey))
            sh("%s -t rsa -s 2048 -f %s >> " APP_DIR "/ssh.log 2>&1", keygen, rsakey);
    }

    /* Listen on every address the interface has, not just the one that made the
     * ready check pass: see wlan_listen_specs(). */
    char specs[192];
    wlan_listen_specs("wlan0", g_cfg.ssh_port, ip, specs, sizeof(specs));
    if (file_exists(edkey) && file_exists(rsakey)) {
        sh("%s -r %s -r %s %s -P %s >> " APP_DIR "/ssh.log 2>&1 &",
           bin, edkey, rsakey, specs, SSH_PID);
    } else {
        /* Fallback: let dropbear create its default host keys. */
        sh("%s -R %s -P %s >> " APP_DIR "/ssh.log 2>&1 &",
           bin, specs, SSH_PID);
    }
    usleep(400000);
    if (ssh_running()) {
        str_copy(g_ssh_bound_ip, sizeof(g_ssh_bound_ip), specs);
        write_file_atomic(SSH_BOUND, specs, 0600);
        set_msg("SSH started on port %d (user car)", g_cfg.ssh_port);
        log_msg("ssh: listening on %s", specs);
        mdns_adv_ensure(g_cfg.ssh_port);
        return true;
    }
    fw_close(g_ssh_active_port);
    g_ssh_active_port = 0;
    set_msg("SSH failed to start on port %d", g_cfg.ssh_port);
    return false;
}

/* ------------------------------------------------------------------ */
/* mode application                                                    */
/* ------------------------------------------------------------------ */

/* mDNS advert: "ssh car@scourge-xxxx.local -p 2222" instead of an IP.  Purely a
 * convenience layer - AP mode, client isolation or a router that drops multicast
 * all defeat it - so the address stays authoritative.  The binary re-reads the
 * interface address before every announcement, so a lease change needs no restart;
 * --ssh-port must be the port actually bound (the fallback can move it). */
static void mdns_adv_stop(void)
{
    char pid[32] = "";
    if (read_file(MDNS_ADV_PID, pid, sizeof(pid)) <= 0) return;
    int p = atoi(pid);
    if (p > 1) kill(p, SIGTERM);
    unlink(MDNS_ADV_PID);
}

static void mdns_adv_ensure(int ssh_port)
{
    if (!file_exists(MDNS_ADV_BIN) || ssh_port <= 0) return;
    char pid[32] = "";
    if (read_file(MDNS_ADV_PID, pid, sizeof(pid)) > 0) {
        int p = atoi(pid);
        if (p > 1 && proc_alive(p)) return;      /* already advertising */
    }
    sh("setsid %s -i wlan0 --ssh-port %d --http-port 8090 --interval 60"
       " >> " APP_DIR "/mdns.log 2>&1 & echo $! > " MDNS_ADV_PID, MDNS_ADV_BIN, ssh_port);
    log_msg("mdns: advertising _ssh._tcp on port %d (hostname scourge-<mac>.local)", ssh_port);
}

static void stop_all(void)
{
    g_carplay_ie = false;
    mdns_adv_stop();
    ssh_stop();
    ap_stop();
    client_disconnect();
    sh("connmanctl disable wifi 2>/dev/null");
    stop_wpa_supplicant();
    iface_down();
}

static const char *mode_name(void);

/* Nobody can be using the radio unless it exists and is administratively
 * up. The old check demanded an AP-absent probe plus a ConnMan power state;
 * both are unprovable on a downed interface, so a genuine Off could never be
 * confirmed and the radio reservation stuck forever (observed on-car). */
static bool iface_confirmed_down(void)
{
    if (!iface_present()) return true;
    char flags[64] = "", *end = NULL;
    if (read_file("/sys/class/net/wlan0/flags", flags, sizeof(flags)) <= 0)
        return false;
    unsigned long value = strtoul(flags, &end, 0);
    return end != flags && !*trim(end) && !(value & 1);  /* IFF_UP clear */
}

/* Runs in the apply child.  All slow network work lives here so the HTTP
 * loop and status polling stay responsive.  The child never writes the
 * config: it reports observed adjustments (band fallback, chosen SSH port)
 * as "set key=value" lines and the parent alone persists them, so a canceled
 * or stale child cannot save a config it did not apply. */
static bool aa_radio_guarded(void)
{
    return file_exists(AA_RADIO_GUARD);
}

static bool apply_mode_work(bool pair)
{
    if (aa_radio_guarded()) {
        set_msg("Restore Wireless AA test runtime before changing or restarting Wi-Fi mode");
        return false;
    }
    g_ap_station_fallback = false;
    bool active = g_cfg.wlan_on && g_cfg.mode != MODE_OFF;
    /* Tag every transition: the on-car log could show "Applying mode..." and a
     * stage-level failure, but never WHERE the worker was when it stalled. */
    log_msg("apply: phase=start mode=%s wlan_on=%d ssh=%d pair=%d",
            g_cfg.mode == MODE_CARPLAY ? "carplay" : g_cfg.mode == MODE_CLIENT ? "client" : "off",
            g_cfg.wlan_on, g_cfg.ssh_enabled, pair);
    int ownership = radio_begin("wifi_daemon", active);
    if (ownership <= 0) {
        set_msg("%s", ownership == 0 ? "WLAN off; radio left untouched" :
                "Radio busy/reserved; turn the owning WiFi app Off first");
        return ownership == 0;
    }
    if (!g_cfg.wlan_on || g_cfg.mode == MODE_OFF) {
        log_msg("apply: phase=stop_all");
        stop_oem_wifi();
        stop_all();
        bt_pair_stop();
        ap_probe_t p;
        ap_probe(&p);
        bool off = !wpa_process_alive() && !ssh_running() && iface_confirmed_down();
        set_msg("%s", off ? "WLAN off" : "WLAN-off cleanup could not be confirmed; recovery will retry");
        return off && radio_release();
    }

    if (g_cfg.mode == MODE_CLIENT) {
        bt_pair_stop();
        log_msg("apply: phase=supplicant_start (client)");
        /* Our own 5 GHz AP prime takes the interface with "iw set type __ap", and
         * the driver does not fall back to station on its own: after /ap/stop the
         * unit stayed without any association (measured 2026-11-26, three times in
         * a row) even though the supplicant was running and had the credentials.
         * Put the station type back before the client stack starts; both commands
         * are idempotent in station mode. */
        {
            char t[64] = "";
            bool was_ap = iface_type_is_ap(t, sizeof(t));
            if (was_ap) sh("iw dev wlan0 set type managed 2>/dev/null");
            sh("ip link set wlan0 up 2>/dev/null");
            if (was_ap) log_msg("client: interface was in AP type (%s); reset to managed", t);
        }
        /* The AP's own address must not survive into client mode: "there is an
         * IPv4" then looks like a working station link and the static lease never
         * runs (2026-11-25: the test AP left 10.42.0.1/24 behind). */
        {
            char cur[64] = "";
            if (wlan_ip(cur, sizeof(cur)) && !strcmp(cur, AP_DHCP_IP)) {
                log_msg("apply: flushing the leftover AP address %s before client mode", cur);
                apd_iface_flush(&g_apd_ops);
            }
        }
        /* Stop an AP-owned supplicant before starting the station owner.  A
           * failed static AP leaves g_ap_conf_active cleared in the worker, so
           * role=AP (not that flag) is the durable signal across daemon restarts. */
          {
              char owner_type[64] = "";
              if (wpa_process_alive() &&
                  (g_ap_conf_active || iface_type_is_ap(owner_type, sizeof(owner_type)) ||
                 !wpa_ping())) {
                log_msg("client: stopping AP/stale supplicant before station startup");
                stop_wpa_supplicant();
            }
          }
          if (!ensure_wifi_ready()) { ssh_stop(); return false; }
          /* Only tear the AP down when one is actually up.  Calling ap_stop() on
         * every retry killed the supplicant that also serves the client link, so
         * each cycle started from zero: "watchdog: supplicant process gone;
         * re-applying" then a fresh association that never finished (2026-11-24). */
        ap_probe_t apnow;
        ap_probe(&apnow);
        if (apnow.state != AP_ABSENT && apnow.state != AP_UNKNOWN && !ap_stop()) {
            ssh_stop();
            set_msg("Client mode blocked: AP teardown not confirmed");
            return false;
        }
        carplay_ie_off();
        bool ok = client_connect();
        /* Capture the real association/DHCP error before ssh_start() can
         * replace g_last_msg with "SSH deferred: no WLAN IP".  That
         * overwrite made every client failure look like an SSH problem in
         * the on-car log. */
        char why[256] = "";
        if (!ok) str_copy(why, sizeof(why), g_last_msg);
        if (ok && g_cfg.ssh_enabled) ssh_start();
        else ssh_stop();
        if (ok) set_msg("client mode: %s", g_cfg.ssid);
        else set_msg("client mode failed: %s", why);
        return ok;
    }

    /* MODE_CARPLAY */
    if (g_ap_restart_requested) {
        ssh_stop();
        /* An explicit restart is user intent: retry the tether once, even after
         * the vendor refused it inside the cooldown window. */
        g_tether_rejected = false;
        g_tether_rejected_ms = 0;
        if (!ap_stop()) {
            set_msg("CarPlay explicit restart blocked: AP teardown not confirmed");
            return false;
        }
    }
    if (g_cfg.ap_method == AP_METHOD_TETHER && tether_rejected_active()) {
        /* Do not tear a working station down for an AP the vendor has already
         * refused.  The cooldown ends the 60 s re-apply loop and keeps the box
         * reachable; wlan0 keeps whatever address it holds.  The static method
         * never asks the vendor, so this whole path is tether-only. */
        ap_probe_t refused;
        ap_probe(&refused);
        ap_evidence("tether-rejected", &refused);
        if (pair) bt_pair_start();
        else if (g_pairing_stop_requested) bt_pair_stop();
        long left = (long)((TETHER_REJECT_COOLDOWN_MS - (now_ms() - g_tether_rejected_ms)) / 1000);
        if (left < 0) left = 0;
        log_msg("apply: phase=station_fallback (AP tether refused; retry in %ld s)", left);
        bool cok = client_connect();
        g_ap_station_fallback = cok;
        if (cok && g_cfg.ssh_enabled) ssh_start();
        else if (!cok) ssh_stop();
        set_msg(cok ? "AP refused by the vendor; running as a station (AP retry in %ld s)"
                    : "AP refused by the vendor; station fallback also failed", left);
        return cok;
    }
    /* Take wlan0 off the client before the AP can own it.  Skipping this left the
     * client supplicant (and any lease) on the interface, so hostapd could not
     * take it over and ap_start() died with "station transition/absence not
     * confirmed" (2026-11-24).  Idempotent: re-applying while the AP is up just
     * brings the interface back up and ap_start() binds again. */
    client_disconnect();
    stop_wpa_supplicant();
    iface_down();
    iface_up();
    if (pair)
        bt_pair_start();
    else if (g_pairing_stop_requested)
        bt_pair_stop();
    log_msg("apply: phase=ap_start role=%s freq=%d channel=%d",
            ap_role_name(ap_role()), channel_to_freq(), g_cfg.cp_channel);
    if (!ap_start()) {
        /* ap_start() already recorded the stage-specific failure; do not
         * replace it with a generic message. */
        char why[256] = "";
        str_copy(why, sizeof(why), g_last_msg);
        {
            /* Append the supplicant's own verdict, so the reason on the screen
             * says *why* (driver mode, EINVAL, unsupported) and not just that it
             * failed.  Keeps the stage-specific message in front. */
            char sup[256];
            supplicant_last_error(sup, sizeof(sup));
            if (sup[0]) {
                char combined[512];
                snprintf(combined, sizeof(combined), "%s; supplicant: %s", why, sup);
                str_copy(why, sizeof(why), combined);
                set_msg("%s", combined);
            }
        }
        ssh_stop();
        ap_probe_t failure;
        ap_probe(&failure);
        ap_evidence("apply-failed", &failure);
        char scan[128];
        int rc = sh_out(scan, sizeof(scan), "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 get ap_scan 2>/dev/null");
        char *value = trim(scan);
        log_msg("AP failure: get ap_scan rc=%d value=%s (vendor support unverified)", rc,
                !strcmp(value, "0") || !strcmp(value, "1") || !strcmp(value, "2") ? value : "unknown/unsupported");
        /* Put the station back.  Everything above already took the client role
         * away (client_disconnect + supplicant stop + iface down/up), so a failed
         * AP start left wlan0 with NO role at all: no address, no SSH, and from
         * the network side nothing left to recover with - the 2026-11-25 /ap/start
         * test on the car did exactly that and the box had to be recovered by
         * hand (ARP INCOMPLETE until a power cycle).  The tether-refused path
         * above already falls back; this one now does too. */
        bool cok = client_connect();
        g_ap_station_fallback = cok;
        if (cok && g_cfg.ssh_enabled) ssh_start();
        else if (!cok) ssh_stop();
        set_msg("CarPlay AP failed to start (SSID=%s): %s%s", g_cfg.cp_ssid, why,
                cok ? " - running as a station" : " - station fallback also failed");
        return false;
    }
    ap_purpose_t role = ap_role();
    log_msg("apply: phase=ap_services role=%s", ap_role_name(role));
    /* The firewall bundle is the AP's own DHCP/SSH rule set; it is needed for
     * every role, not only CarPlay. */
    bool fw_ok = carplay_fw_open();
    bool ie_ok = false;
    bool services_ok = true;
    bool vbt_ok = true;
    if (role == AP_PURPOSE_CARPLAY) {
        ie_ok = carplay_ie_on();
        g_carplay_ie = ie_ok;
        ensure_carplay_services();
        bool vbt_changed = false;
        vbt_ok = vbt_set_wireless_carplay(true, &vbt_changed);
        vbt_flag_needs_reboot(vbt_changed);
    } else {
        /* AA and plain AP own the same radio role but must not advertise
         * CarPlay: otherwise the car announced CarPlay (IE + iAP2 + mDNS + VBT)
         * while the user pressed Android Auto (2026-11-24), or a plain SSH AP
         * started an unused CarPlay transport. */
        carplay_ie_off();
    }

    log_msg("apply: phase=ssh_service ssh=%d", g_cfg.ssh_enabled);
    if (g_cfg.ssh_enabled) ssh_start();
    else ssh_stop();
    ap_probe_t p;
    ap_probe(&p);
    if (p.state != AP_READY) {
        ssh_stop();
        ap_evidence("lost-during-service-setup", &p);
        /* Same stranded-state rule as a failed ap_start(): the AP is gone, so the
         * box must not be left with no radio role at all. */
        bool cok = client_connect();
        g_ap_station_fallback = cok;
        if (cok && g_cfg.ssh_enabled) ssh_start();
        set_msg("CarPlay AP lost readiness during service setup%s",
                cok ? " - running as a station" : "");
        return false;
    }
    if (role == AP_PURPOSE_CARPLAY) {
        set_msg("CarPlay AP running (SSID=%s, %d MHz)%s",
                p.ssid, channel_to_freq(), ie_ok ? "" : " - CarPlay IE not set");
        services_ok = sh("systemctl is-active --quiet carplay_iAP2.service 2>/dev/null") == 0 &&
                      sh("systemctl is-active --quiet carplay_mdnsd.service 2>/dev/null") == 0;
        if (!services_ok) set_msg("CarPlay AP up, but transport services are not ready");
        if (!vbt_ok) set_msg("CarPlay AP up, but wireless CarPlay configuration could not be confirmed");
        if (!fw_ok) set_msg("CarPlay AP up, but owned firewall rules could not be installed");
        return ie_ok && services_ok && vbt_ok && fw_ok;
    }
    /* AA and plain AP: the CarPlay half is deliberately off, so only the AP
     * itself and its own firewall rules have to be healthy here. */
    if (role == AP_PURPOSE_AA) {
        /* The bootstrap needs the endpoint (SSID, key, BSSID, address, port) and
         * the BSSID is the wlan0 MAC, readable only once the AP is up. */
        if (!write_aa_endpoint())
            log_msg("aa endpoint: not written; the Bluetooth bootstrap will refuse to start");
        set_msg("Android Auto AP running (SSID=%s, %d MHz, 5 GHz only)", p.ssid, channel_to_freq());
    } else {
        unlink(AA_ENDPOINT);
        set_msg("Plain AP running (SSID=%s, %d MHz, SSH only)", p.ssid, channel_to_freq());
    }
    if (!fw_ok) set_msg("AP up, but owned firewall rules could not be installed");
    return fw_ok;
}

/* Cancel an in-flight apply: the newest user intent wins.  The child runs in
 * its own process group so shell/connmanctl descendants are signaled too,
 * not just the worker PID. */
static void apply_cancel(void)
{
    if (g_apply_pid <= 0) return;
    g_apply_cancelled = true;
    g_cancel_ms = now_ms();
    kill(-g_apply_pid, SIGTERM);
    kill(g_apply_pid, SIGTERM);
}

static bool dump_logs_to_usb(bool verbose);
static void scan_networks(char *out, size_t n);
static void start_pending_work(void);

/* Entire result must belong to the current generation before any mutation,
 * including messages, success flags, Bluetooth or SSH observations. */
static bool accept_apply_result(char *buf)
{
    char *save = NULL;
    char *l1 = strtok_r(buf, "\n", &save), *msg = strtok_r(NULL, "\n", &save);
    int gen = -1, ok = -1;
    char extra;
    if (!l1 || !msg || sscanf(l1, "%d %d %c", &gen, &ok, &extra) != 2 ||
        (ok != 0 && ok != 1) || gen != g_apply_gen) return false;
    char *line;
    while ((line = strtok_r(NULL, "\n", &save))) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq++ = 0;
        int v = atoi(eq);
        if (!strcmp(line, "cp_band") && v >= 0 && v <= 2) g_cfg.cp_band = v;
        else if (!strcmp(line, "cp_channel") && v > 0 && v <= 165) g_cfg.cp_channel = v;
        else if (!strcmp(line, "ssh_port") && v > 0 && v <= 65535) g_cfg.ssh_port = v;
        else if (!strcmp(line, "carplay_ie")) g_carplay_ie = v == 1;
        else if (!strcmp(line, "ssh_active_port")) g_ssh_active_port = v;
        else if (!strcmp(line, "ssh_fallback")) g_ssh_port_fallback = v == 1;
        else if (!strcmp(line, "ap_station_fallback")) g_ap_station_fallback = v == 1;
        else if (!strcmp(line, "bt_discoverable")) g_bt_discoverable = v == 1;
        else if (!strcmp(line, "bt_pairable")) g_bt_pairable = v == 1;
        else if (!strcmp(line, "pair_stop_ok") && v == 1) g_pairing_stop_requested = false;
        else if (!strcmp(line, "bt_address")) str_copy(g_cfg.cp_btaddr, sizeof(g_cfg.cp_btaddr), eq);
        else if (!strcmp(line, "cp_id")) str_copy(g_cfg.cp_id, sizeof(g_cfg.cp_id), eq);
        else if (!strcmp(line, "pair_message")) str_copy(g_pair_msg, sizeof(g_pair_msg), eq);
        else if (!strcmp(line, "tether_rejected")) {
            g_tether_rejected = v == 1;
            if (!g_tether_rejected) g_tether_rejected_ms = 0;
        } else if (!strcmp(line, "tether_rejected_ms")) {
            long long ms = strtoll(eq, NULL, 10);
            if (ms > 0) g_tether_rejected_ms = (int64_t)ms;
        }
    }
    g_apply_failed = !ok;
    if (g_work_kind == WORK_MODE) g_network_failed = !ok;
    /* The worker already logged its final set_msg(); re-log only if the parent
     * also calls set_msg(), which duplicates every accepted worker result. */
    str_copy(g_last_msg, sizeof(g_last_msg), msg);
    if (!config_save()) {
        g_apply_failed = true;
        set_msg("State applied, but preferences could not be saved; they may revert at reboot");
    }
    bt_state_save();
    return true;
}

static void request_work(work_t kind, bool pair)
{
    if (!g_cfg.wlan_on || g_cfg.mode != MODE_CARPLAY) g_ap_restart_requested = false;
    /* Explicit client -> AP/Off requests cancel a long station join instead of
     * waiting through every retry window. The successor still performs the normal
     * disconnect/supplicant/interface cleanup before taking the AP role. Other mode
     * transitions stay serialized because cancelling AP bring-up left wlan0 partial. */
    if (kind == WORK_MODE && g_apply_pid > 0 && g_work_kind == WORK_MODE &&
        g_apply_mode == MODE_CLIENT && g_cfg.mode != MODE_CLIENT) {
        g_pending_kind = kind;
        g_pending_pair = pair;
        g_work_pending = true;
        g_apply_gen++;
        g_last_apply_ms = now_ms();
        g_last_mode_ms = g_last_apply_ms;
        g_apply_failed = false;
        g_network_failed = false;
        g_apply_fail_reason[0] = 0;
        (void)config_save();
        set_msg("Switching from client join to %s",
                g_cfg.mode == MODE_OFF ? "WiFi off" : "AP");
        log_msg("apply: preempting client-mode worker for target=%s purpose=%s",
                g_cfg.mode == MODE_OFF ? "off" : "ap", ap_role_name(ap_role()));
        if (!g_apply_cancelled)
            apply_cancel();
        write_status();
        return;
    }

    if (kind == WORK_DUMP && (g_apply_pid > 0 || g_work_pending)) {
        g_dump_requested = true;
        return;
    }
    /* An SSH/import change during a mode transition must complete that
     * transition using the latest preferences, not leave it half applied. */
    if (kind == WORK_SSH && (g_work_pending || g_apply_pid > 0) &&
        (g_work_kind == WORK_MODE || g_pending_kind == WORK_MODE ||
         g_work_kind == WORK_SCAN || g_pending_kind == WORK_SCAN)) {
        kind = WORK_MODE;
        pair = g_current_pair || g_pending_pair;
    }
      /* Other mode changes requested while an apply runs wait for it because
       * cancelling AP bring-up left wlan0 half-configured. The explicit client->AP/Off
       * escape above is the bounded exception for an unfinished station join. */
    if (kind == WORK_MODE && (g_apply_pid > 0 || g_work_pending) &&
        (g_work_kind == WORK_MODE || g_pending_kind == WORK_MODE)) {
        g_pending_kind = kind;
        g_pending_pair = pair;
        g_work_pending = true;
        g_last_apply_ms = now_ms();
        g_last_mode_ms = g_last_apply_ms;
        g_apply_failed = false;
        config_save();              /* the newest intent is what the successor applies */
        set_msg("Applying mode... (queued behind the running apply)");
        log_msg("apply: queued mode change (running apply pid=%d, %.0f s in)",
                (int)g_apply_pid,
                g_apply_pid > 0 ? (now_ms() - g_apply_start_ms) / 1000.0 : 0.0);
        write_status();
        return;
    }
    apply_cancel();
    if (kind != WORK_DUMP) g_apply_gen++;
    g_last_apply_ms = now_ms();
    g_apply_failed = false;
    if (kind == WORK_MODE) g_last_mode_ms = g_last_apply_ms;
    if (kind == WORK_DUMP) g_last_dump_try_ms = g_last_apply_ms;
    g_pending_kind = kind;
    g_pending_pair = pair;
    g_work_pending = true;
    config_save();  /* persist user intent, including Off, before slow work */
    set_msg("%s", kind == WORK_SCAN ? "Scanning..." :
            kind == WORK_DUMP ? "Saving logs..." :
            kind == WORK_SSH ? "Updating SSH..." :
            kind == WORK_PAIR_STOP ? "Stopping pairing..." : "Applying mode...");
    start_pending_work();
    write_status();
}

static void apply_mode(bool pair) { request_work(WORK_MODE, pair); }

static void start_pending_work(void)
{
    if (g_apply_pid > 0 || !g_work_pending || g_stop) return;
    g_work_kind = g_pending_kind;
    g_current_pair = g_pending_pair;
      g_apply_mode = g_work_kind == WORK_MODE ? g_cfg.mode : MODE_OFF;
    g_work_pending = false;
    g_apply_cancelled = false;
    unlink(APPLY_RESULT);
    pid_t pid = fork();
    if (pid == 0) {
        g_in_child = true;
        setpgid(0, 0);
        /* Do not hold the HTTP listen/connection sockets open while the
         * apply runs; otherwise the client connection would stay half-open
         * until the apply finishes. */
        close_child_fds(-1);
        g_apply_pid = 0;
        /* A mode apply gets room to breathe: see cmd_budget(). */
        g_apply_cmd_budget = (g_work_kind == WORK_MODE) ? 15000 : 0;
        /* One pairing decision per apply: the mode branch and an explicit stop
         * request used to log the same "Pairing stop not confirmed" twice, every
         * apply, for months of bundles. */
        g_pair_stop_attempted = false;
        bool ok = false;
#ifdef WIFI_TEST
        if (test_work) ok = test_work(g_work_kind, g_current_pair);
        else
#endif
        if (g_work_kind != WORK_MODE && g_work_kind != WORK_DUMP &&
            radio_begin("wifi_daemon", g_work_kind == WORK_SCAN || (g_cfg.wlan_on && g_cfg.mode != MODE_OFF)) != 1) {
            set_msg("Radio busy/reserved; turn the owning WiFi app Off first");
        }
        else if (g_work_kind == WORK_MODE) ok = apply_mode_work(g_current_pair);
        else if (g_work_kind == WORK_SSH) {
            if (g_pairing_stop_requested) bt_pair_stop();
            ssh_stop();
            ok = !g_cfg.ssh_enabled || !g_cfg.wlan_on || g_cfg.mode == MODE_OFF || ssh_start();
        } else if (g_work_kind == WORK_PAIR_START) {
            /* Bluetooth only: opening the pairing window must not touch the WLAN
             * role.  Announcing it through a mode apply cancelled the client join
             * on 2026-11-30 (the AA phone test) and restarted the AP for nothing. */
            g_pairing_stop_requested = false;
            ok = bt_pair_start();
            g_pair_stop_attempted = false;
        } else if (g_work_kind == WORK_PAIR_STOP) {
            g_pair_stop_attempted = false;   /* the user asked: try even if it failed earlier */
            bt_pair_stop();
            ok = g_pair_stop_confirmed;
        } else if (g_work_kind == WORK_DUMP) ok = dump_logs_to_usb(true);
        else if (g_work_kind == WORK_SCAN) {
            char scan[32768];
            scan_networks(scan, sizeof(scan));
            ok = strstr(scan, "\"ok\":true") != NULL;
            if (!g_stop) write_file_atomic(SCAN_RESULT, scan, 0600);
        }
        char buf[2048];
        /* tether_rejected* travel to the parent: the decision to stop retrying an
         * AP the vendor refuses lives in the watchdog, which runs in the parent.
         * Recording it only here made the cooldown die with the worker, so the
         * 60 s re-apply loop continued exactly as before (2026-11-25 on-car:
         * "AP tether request ... rejected=1" every minute, SSH never started). */
        snprintf(buf, sizeof(buf), "%d %d\n%s\ncp_band=%d\ncp_channel=%d\n"
                 "ssh_port=%d\ncarplay_ie=%d\nssh_active_port=%d\nssh_fallback=%d\n"
                 "bt_discoverable=%d\nbt_pairable=%d\npair_stop_ok=%d\nbt_address=%s\ncp_id=%s\npair_message=%s\n"
                 "tether_rejected=%d\ntether_rejected_ms=%lld\nap_station_fallback=%d\n",
                 g_apply_gen, ok ? 1 : 0, g_last_msg,
                 g_cfg.cp_band, g_cfg.cp_channel, g_cfg.ssh_port,
                 g_carplay_ie, g_ssh_active_port, g_ssh_port_fallback,
                 g_bt_discoverable, g_bt_pairable, g_pair_stop_confirmed,
                 g_cfg.cp_btaddr, g_cfg.cp_id, g_pair_msg,
                 g_tether_rejected ? 1 : 0, (long long)g_tether_rejected_ms, g_ap_station_fallback);
        if (!g_stop) write_file_atomic(APPLY_RESULT, buf, 0600);
        _exit(0);
    }
    if (pid < 0) {
        g_apply_failed = true;
        if (g_work_kind == WORK_MODE) g_network_failed = true;
        set_msg("apply: fork failed");
        return;
    }
    setpgid(pid, pid);
    g_apply_pid = pid;
    g_apply_start_ms = now_ms();
}

static void apply_reap(void)
{
    if (g_apply_pid <= 0) { start_pending_work(); return; }
    int st = 0;
    pid_t pid = g_apply_pid;
    pid_t r = waitpid(pid, &st, WNOHANG);
    if (r == 0) {
        if (g_apply_cancelled && now_ms() - g_cancel_ms > 300) {
            kill(-pid, SIGKILL); kill(pid, SIGKILL);
            /* A worker stuck in an uninterruptible sleep (a hung vendor D-Bus or
             * connmanctl call) never returns its status, so waitpid() keeps saying
             * "still running" and the daemon reported applying=true forever, with
             * the UI stuck on "Applying mode..." and SSH never started (2026-11-24
             * on-car: applying=true, wpa_state=SCANNING, ssid=none, no 2222
             * listener).  After 5 s of SIGKILL, abandon the slot: the zombie is
             * harmless and the next apply gets a clean state. */
            if (now_ms() - g_cancel_ms > 5000) {
                log_msg("apply worker %d did not exit 5 s after SIGKILL; clearing the slot", (int)pid);
                g_apply_pid = 0;
                g_apply_failed = true;
                if (g_work_kind == WORK_MODE) g_network_failed = true;
                set_msg("apply stuck; worker abandoned (see daemon log)");
                waitpid(pid, &st, WNOHANG);
                start_pending_work();
            }
        } else if (!g_apply_cancelled &&
                   now_ms() - g_apply_start_ms > (g_work_kind == WORK_MODE ? 150000 : 75000)) {
            /* A mode change legitimately spends up to 60 s waiting for the
             * station association (client_connect) on top of the stack bring-up,
             * so a 75 s budget killed it mid-wait: the 2026-11-25 bundle shows
             * "apply timed out" twice, right before the association result.  A
             * truly hung worker is still caught by the cancel+abandon path above;
             * dumps and scans keep the short deadline. */
            g_apply_failed = true;
            if (g_work_kind == WORK_MODE) g_network_failed = true;
            set_msg("apply timed out");
            snprintf(g_apply_fail_reason, sizeof(g_apply_fail_reason),
                     "apply timed out after %s",
                     g_work_kind == WORK_MODE ? "150 s" : "75 s");
            apply_cancel();
        }
        return;
    }
    if (r < 0 && errno != ECHILD) return;
    /* Always clean the command group, even when its leader exited first. */
    kill(-pid, SIGKILL);
    g_apply_pid = 0;
    char buf[2048] = "";
    bool valid = !g_apply_cancelled && WIFEXITED(st) && WEXITSTATUS(st) == 0 &&
                 read_file(APPLY_RESULT, buf, sizeof(buf)) > 0 && accept_apply_result(buf);
    unlink(APPLY_RESULT);
    if (g_work_kind == WORK_MODE && (!g_apply_cancelled || !g_work_pending)) g_ap_restart_requested = false;
    if (!valid && !g_apply_cancelled) {
        g_apply_failed = true;
        if (g_work_kind == WORK_MODE) g_network_failed = true;
        set_msg("worker failed; result absent, invalid or stale");
        /* Travel to /status: a dead worker is indistinguishable from a refused
         * AP in the UI otherwise, and the on-car diagnosis needed the stick log. */
        char sup[256];
        supplicant_last_error(sup, sizeof(sup));
        snprintf(g_apply_fail_reason, sizeof(g_apply_fail_reason),
                 "worker failed: no valid result (a command exceeded its budget)%s%s",
                 sup[0] ? "; supplicant: " : "", sup);
    } else if (valid) {
        g_apply_fail_reason[0] = 0;
    }
    if (g_work_kind == WORK_DUMP) {
        g_last_dump_try_ms = now_ms();
        if (valid && !g_apply_failed) { g_boot_dumped = true; g_last_autodump_ms = now_ms(); }
    }
    g_apply_cancelled = false;
    g_last_probe_ms = 0;
    start_pending_work();
    if (!g_apply_pid && !g_work_pending && g_dump_requested) {
        g_dump_requested = false;
        request_work(WORK_DUMP, false);
    }
    write_status();
}

static void watchdog(void)
{
    int64_t now = now_ms();
    if (now - g_last_watchdog_ms < 10000) return;
    g_last_watchdog_ms = now;

    /* wpa_supplicant writes its own descriptor; nothing here logs once the
     * stack is healthy, so the cap must also run on this tick. */
    log_cap(WPA_LOG);

    bool oem_respawned = pid_by_executable("supplicantmanager") > 0;

    /* Log dumps: one attempt ~15 s after start (captures the install), and
     * a throttled dump while applies keep failing so the failure state
     * lands on the stick without anyone pressing a button. */
    if (!g_boot_dumped && g_start_ms && now - g_start_ms > 15000 &&
        (!g_last_dump_try_ms || now - g_last_dump_try_ms > 60000)) {
        g_last_dump_try_ms = now;
        request_work(WORK_DUMP, false);
    }
    if (g_network_failed &&
        (!g_last_dump_try_ms || now - g_last_dump_try_ms > 600000))
        request_work(WORK_DUMP, false);

    if (g_apply_pid > 0 || g_work_pending) return;
    if (!g_cfg.wlan_on || g_cfg.mode == MODE_OFF) {
        /* A retained reservation with configured Off is stale (the release
         * only happens on verified cleanup): keep retrying until it clears,
         * even when nothing else is observed to be alive. */
        if ((oem_respawned || wpa_process_alive() || g_observed.ap.role == 1 ||
             g_observed.ssh_ours || radio_owner_is("wifi_daemon")) &&
            now - g_last_mode_ms > (g_network_failed ? 60000 : 15000)) apply_mode(false);
        return;
    }

    /* Recovery goes through the serialized apply worker with backoff; never
     * call blocking ensure_wifi_ready() from the HTTP loop.  A live supplicant
     * with a temporarily missing socket is an interface transition, not a
     * reason to tear the stack down. */
    int64_t retry_ms = g_network_failed ? 60000 : 15000;
    bool stack_dead = !wpa_process_alive();
    /* A lease is proof the link works, whatever the supplicant process says:
     * on 2026-11-23 the unit had 192.0.2.60 and SSH up while this watchdog
     * restarted the supplicant every 15 s ("supplicant process gone"), which
     * dropped the association and made SSH unusable in practice.  Hold the
     * restart while an address exists; only rebuild the stack when the link is
     * really gone (no address) or the OEM stack came back. */
    char _ip[64] = "";
    bool have_ip = wlan_ip(_ip, sizeof(_ip));
    /* The vendor supplicantmanager takes the control socket away and kills our
     * supplicant.  When it comes back while our link is up and addressed, remove IT
     * instead of rebuilding our own stack: the old branch re-applied every 15 s and
     * the link never settled (2026-11-24: "client connected ... SSH started", then
     * "supplicant process gone" 20 s later, forever). */
    if (oem_respawned && have_ip) {
        log_msg("watchdog: vendor supplicantmanager respawned while %s is up; stopping it, keeping the link", _ip);
        sh("systemctl stop supplicantmanager.path 2>/dev/null; systemctl stop supplicantmanager.service 2>/dev/null");
        int _mpid = pid_by_executable("supplicantmanager");
        if (_mpid > 0) kill_pid(_mpid);
        oem_respawned = pid_by_executable("supplicantmanager") > 0;
    }
    if ((stack_dead || oem_respawned) && now - g_last_mode_ms > retry_ms && !(have_ip && !oem_respawned)) {
        log_msg("watchdog: supplicant process gone; re-applying (backoff=%ds, ip=%s)",
                g_apply_failed ? 60 : 15, have_ip ? _ip : "none");
        apply_mode(false);
        return;
    }
    if (have_ip && stack_dead)
        log_msg("watchdog: supplicant process gone but wlan0 holds %s; not restarting", _ip);

    /* Missing/stale observations are not evidence of a radio failure. */
    if (!g_observed_ms || now - g_observed_ms > 15000 || g_observed.gen != g_apply_gen) {
        g_ap_unready_ms = 0;
        return;
    }
    if (g_ap_unready_gen != g_apply_gen) {
        g_ap_unready_gen = g_apply_gen;
        g_ap_unready_ms = 0;
    }
    if (g_cfg.mode == MODE_CARPLAY && !g_observed.ap_on &&
        !(g_ap_station_fallback && g_observed.ap.state == AP_ABSENT && g_observed.ip[0])) {
        if (g_observed.ap.state == AP_UNKNOWN) {
            g_ap_unready_ms = 0;
            if (g_observed.ssh_ours) request_work(WORK_SSH, false);
            return;
        }
        if (!g_ap_unready_ms) g_ap_unready_ms = now;
        /* A pending AP gets its address/SSID grace period. ap_start() will
         * reuse/wait for the interface, not turn it off on property lag. */
        if (now - g_ap_unready_ms < 30000) {
            if (g_observed.ssh_ours) request_work(WORK_SSH, false);
            return;
        }
    } else g_ap_unready_ms = 0;

    /* A refused tether request is not a transient AP outage: re-applying it
     * every 60 s only starved the SSH start (2026-11-24 on-car loop).  The
     * cooldown in tether_rejected_active() owns the retry timing instead.
     *
     * AA and CarPlay share the radio role, not the service contract.  An AA AP
     * deliberately has no CarPlay IE/iAP2/mDNS; requiring those here tore down a
     * healthy 5745 MHz SCOURGE-AA AP every 10-20 s (2026-11-30 car dump). */
    /* Only the CarPlay role owes the IE/iAP2/mDNS contract; AA and plain AP
     * own the radio without those services. */
    bool ap_contract_ok = g_observed.ap_on &&
                          (ap_role() != AP_PURPOSE_CARPLAY ||
                           (g_carplay_ie && g_observed.carplay_svc && g_observed.mdns_svc));
    if (g_apply_pid == 0 &&
        g_cfg.mode == MODE_CARPLAY && !tether_rejected_active() && !aa_radio_guarded() &&
        !(g_ap_station_fallback && g_observed.ip[0] && g_observed.ap.state == AP_ABSENT) &&
        !ap_contract_ok) {
        if (now - g_last_mode_ms > retry_ms) {
            log_msg("watchdog: CarPlay AP down; re-applying (backoff=%ds)",
                    g_apply_failed ? 60 : 15);
            apply_mode(false);
            return;
        }
    } else if (g_apply_pid == 0 && g_cfg.mode == MODE_CLIENT) {
        /* A live address outranks an unconfirmed association flag.  The 2026-11-25
         * bundle (wifi_logs_20261125101301) shows what the old rule cost: SSH came
         * up on 192.0.2.60, the probe could not confirm the association, and every
         * 15-20 s the watchdog re-applied and restarted the supplicant - 62 applies,
         * 46 "SSH started" and 41 supplicantmanager fights in 3.4 hours, with the
         * link torn down right after it worked.  With an address, retry only on the
         * slow path and say so. */
        bool linked = g_observed.ip[0] != 0;
        int64_t deadline = linked ? retry_ms * 8 + 5000 : retry_ms + 5000;
        if ((!linked || !g_observed.associated) && now - g_last_mode_ms > deadline) {
            log_msg("watchdog: client %s; re-applying (backoff=%ds, ip=%s)",
                    linked ? "association unconfirmed but wlan0 holds an address"
                           : "not associated",
                    (int)(deadline / 1000), linked ? g_observed.ip : "none");
            apply_mode(false);
            return;
        }
    }
    if (g_cfg.ssh_enabled) {
        /* In carplay mode with a refused tether the box runs as a station:
         * demanding ap_on here restarted SSH on every watchdog tick. */
        /* An address is the readiness that matters for listening; the
         * association flag is the vendor stack's opinion, and it disagrees. */
        bool role_ready = (g_cfg.mode == MODE_CARPLAY &&
                           (g_observed.ap_on || (g_observed.ap.state == AP_ABSENT &&
                              (g_ap_station_fallback || tether_rejected_active())))) ||
                          (g_cfg.mode == MODE_CLIENT &&
                           (g_observed.associated || g_observed.ip[0]));
        if (g_observed.ip[0] && role_ready) {
            if (!g_observed.ssh_ours) {
                log_msg("watchdog: SSH down; restarting");
                request_work(WORK_SSH, false);
            } else {
                char bound[192] = "";
                if (read_file(SSH_BOUND, bound, sizeof(bound)) > 0) {
                    char *b = trim(bound);
                    char want[192] = "";
                    int port = g_ssh_active_port ? g_ssh_active_port : g_cfg.ssh_port;
                    wlan_listen_specs("wlan0", port, g_observed.ip, want, sizeof(want));
                    if (*b && *want && strcmp(b, want)) {
                        /* SSH_BOUND stores Dropbear's full -p address:port list,
                         * not a bare IP. Compare it with the current interface
                         * binding so a healthy listener is not restarted each tick. */
                        log_msg("watchdog: wlan listen addresses changed %s -> %s; rebinding SSH",
                                b, want);
                        request_work(WORK_SSH, false);
                    }
                }
            }
        } else if (g_observed.ssh_ours) request_work(WORK_SSH, false);
    }
}

/* ------------------------------------------------------------------ */
/* status                                                              */
/* ------------------------------------------------------------------ */

static const char *mode_name(void)
{
    if (!g_cfg.wlan_on || g_cfg.mode == MODE_OFF) return "off";
    return g_cfg.mode == MODE_CARPLAY ? "carplay" : "client";
}

static void collect_observation(observation_t *o)
{
    memset(o, 0, sizeof(*o));
    o->gen = g_apply_gen;
    o->driver = iface_present();
    ap_probe(&o->ap);
    o->ap_on = o->ap.state == AP_READY;
    str_copy(o->ap_ssid, sizeof(o->ap_ssid), o->ap.ssid);
    o->clients_known = !o->ap_on;
    o->clients = 0;
    o->client_list[0] = 0;
    o->clients_truncated = false;
    if (o->ap_on)
        o->clients_known = ap_clients(&o->clients, o->client_list,
                                      sizeof(o->client_list), &o->clients_truncated);
    /* Radio truth first.  An IPv4 on wlan0 is proof of a working link; the
     * association flag and ConnMan's service list are opinions that disagree on
     * this unit (the supplicant owns the link, ConnMan has no wifi technology).
     * The old order demanded a ready ConnMan service and therefore wiped a live
     * 192.0.2.60 on every probe, so the watchdog saw "ip=none, not associated" and
     * re-applied every 20 s while SSH was up on that address (2026-11-25 bundle
     * wifi_logs_20261125104254: 14 re-applies, every one logged with ip=none). */
    o->associated = g_cfg.mode == MODE_CLIENT && client_associated();
    if (g_cfg.wlan_on && g_cfg.mode == MODE_CARPLAY && o->ap_on)
        str_copy(o->ip, sizeof(o->ip), o->ap.ip);
    if (g_cfg.wlan_on && (g_cfg.mode == MODE_CLIENT ||
        (g_cfg.mode == MODE_CARPLAY && o->ap.state == AP_ABSENT &&
         (g_ap_station_fallback || tether_rejected_active())))) {
        wlan_ip_station(o->ip, sizeof(o->ip));
        if (o->ip[0]) o->associated = true;
    }
    if (o->associated && o->ip[0]) {
        char services[16384], service[256];
        o->connman_service = sh_out(services, sizeof(services), "connmanctl services 2>/dev/null") == 0 &&
                             find_connected_service(services, service, sizeof(service)) &&
                             client_service_ready(service, o->ip);
    }
    if (o->associated) wlan_link(o->ssid, sizeof(o->ssid), &o->signal);
    o->carplay_svc = sh("systemctl is-active --quiet carplay_iAP2.service 2>/dev/null") == 0;
    /* RemainAfterExit makes is-active lie for mdnsd; report the process. */
    o->mdns_svc = pid_by_executable("mdnsd") > 0;
    o->ssh_ours = ssh_running();
    o->vendor_ssh_22 = port_listening(22) && !(o->ssh_ours && g_ssh_active_port == 22);
    o->debug_console = file_exists("/tmp/secure_console_disable");
    o->secure_console = -1;
    char scbuf[32];
    if (read_file("/sys/module/micom/parameters/secure_console", scbuf, sizeof(scbuf)) > 0)
        o->secure_console = atoi(trim(scbuf));
}

/* Slow status probes are read-only children, never part of the HTTP loop.
 * The pipe result is accepted only for the current user-intent generation. */
static void probe_tick(void)
{
    int64_t now = now_ms();
    if (g_probe_pid > 0) {
        int st = 0;
        pid_t r = waitpid(g_probe_pid, &st, WNOHANG);
        if (r == 0) {
            if (now - g_probe_start_ms > 12000) kill(-g_probe_pid, SIGKILL);
            return;
        }
        if (r < 0 && errno != ECHILD) return;
        observation_t sample;
        ssize_t n = read(g_probe_fd, &sample, sizeof(sample));
        if (r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 &&
            n == sizeof(sample) && sample.gen == g_apply_gen) {
            g_observed = sample;
            g_observed_ms = sample.ap.sampled_ms;
        }
        kill(-g_probe_pid, SIGKILL);
        close(g_probe_fd); g_probe_fd = -1; g_probe_pid = 0;
        g_last_probe_ms = now;
    }
    if (g_stop || now - g_last_probe_ms < 2000) return;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC | O_NONBLOCK) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0); g_in_child = true; g_probe_child = true;
        close_child_fds(fds[1]);
        observation_t sample;
        collect_observation(&sample);
        if (write(fds[1], &sample, sizeof(sample)) != sizeof(sample)) _exit(1);
        _exit(0);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return; }
    setpgid(pid, pid);
    g_probe_pid = pid; g_probe_fd = fds[0]; g_probe_start_ms = now;
}

static void build_status(char *out, size_t n)
{
    bool fresh = g_observed_ms > 0 && now_ms() - g_observed_ms < 15000 &&
                 g_observed.gen == g_apply_gen;
    observation_t unknown = {.secure_console = -1};
    const observation_t *o = fresh ? &g_observed : &unknown;
    int active_ssh_port = g_ssh_active_port ? g_ssh_active_port : g_cfg.ssh_port;

    char ssid_e[256], ip_e[128], ap_e[256], msg_e[512];
    char imp_e[512], cps_e[256], cpsk_e[256], bt_e[128], id_e[128];
    char client_e[256], pair_e[512], nets_e[640];
    char role_e[320];
    char ap_client_list_e[AP_CLIENT_LIST_SIZE];
    char ap_bssid_e[32] = "";
    char nets_raw[512];
    char radio_owner[32];
    if (!radio_record_name(radio_owner, sizeof(radio_owner))) radio_owner[0] = 0;
    json_escape(ssid_e, sizeof(ssid_e), o->ssid);
    json_escape(ip_e, sizeof(ip_e), o->ip);
    json_escape(ap_e, sizeof(ap_e), o->ap_ssid);
    json_escape(msg_e, sizeof(msg_e), g_last_msg);
    json_escape(imp_e, sizeof(imp_e), g_cfg.imported_from);
    json_escape(cps_e, sizeof(cps_e), g_cfg.cp_ssid);
    json_escape(cpsk_e, sizeof(cpsk_e), g_cfg.cp_psk);
    json_escape(bt_e, sizeof(bt_e), g_cfg.cp_btaddr);
    json_escape(id_e, sizeof(id_e), g_cfg.cp_id);
    json_escape(client_e, sizeof(client_e), g_cfg.ssid);
    json_escape(pair_e, sizeof(pair_e), g_pair_msg);
    /* Priority-ordered client network list for the UI, e.g.
     * "PhoneFixture|HomeFixture" (never the passphrases). */
    {
        size_t at = 0;
        for (int i = 0; i < WIFI_NETS_MAX; i++) {
            const char *ssid = net_ssid(i);
            if (!ssid[0]) continue;
            if (at && at + 1 < sizeof(nets_raw)) nets_raw[at++] = '|';
            for (const char *p = ssid; *p && at + 1 < sizeof(nets_raw); p++)
                nets_raw[at++] = *p;
        }
        nets_raw[at] = 0;
    }
    json_escape(nets_e, sizeof(nets_e), nets_raw);
    json_escape(role_e, sizeof(role_e), ap_role_note(ap_role()));
    json_escape(ap_client_list_e, sizeof(ap_client_list_e), o->client_list);
    /* Why the AP is not up.  Prefer the recorded apply failure; otherwise the last
     * message the daemon set (ap_start_static and the AP wait both say why). */
    char fail_e[320];
    {
        const char *why = g_apply_fail_reason[0] ? g_apply_fail_reason : g_last_msg;
        json_escape(fail_e, sizeof(fail_e), why ? why : "");
    }
    {
        /* The BSSID the AP announces is the wlan0 MAC, and the phone compares it
         * with what the WPP info response carries, so the UI shows the same one. */
        char bssid_raw[32] = "";
        if (wlan_mac_text(bssid_raw, sizeof(bssid_raw)))
            json_escape(ap_bssid_e, sizeof(ap_bssid_e), bssid_raw);
    }

    snprintf(out, n,
             "{\"ok\":true,"
             "\"build_id\":\"%s\","
             "\"updated_ms\":%lld,"
             "\"observations_fresh\":%s,"
             "\"mode\":\"%s\","
             "\"applying\":%s,"
             "\"home_seq\":%d,"
             "\"home_epoch\":%ld,"
             "\"home_source\":\"%s\","
             "\"last_app_key\":%d,"
             "\"home_monitor\":%s,"
             "\"wlan_on\":%s,"
             "\"driver\":%s,"
             "\"iface\":\"wlan0\","
             "\"radio_owner\":\"%s\","
             "\"ip\":\"%s\","
             "\"ssid\":\"%s\","
             "\"signal\":%d,"
             "\"connman_service\":%s,"
             "\"aa_ap\":%s,"
             "\"ap_active\":%s,"
             "\"ap_interface\":%s,"
             "\"ap_state\":%d,"
             "\"ap_tether_field\":%d,"
             "\"ap_ssid\":\"%s\","
             "\"ap_clients\":%d,"
             "\"ap_clients_known\":%s,"
             "\"ap_max_clients\":%d,"
             "\"ap_client_list\":\"%s\","
             "\"ap_client_list_truncated\":%s,"
             /* How the AP is asked to come up, and what it really is: the UI must
              * never claim an AP that the chosen method cannot create. */
             "\"ap_method\":\"%s\","
             "\"ap_purpose\":\"%s\","
             /* The role is the daemon own statement of what this AP is for,
              * so the page never has to infer it from side effects. */
             "\"ap_role\":\"%s\","
             "\"ap_role_note\":\"%s\","
             "\"ap_fail_reason\":\"%s\","
             "\"ap_bssid\":\"%s\","
             "\"ap_dhcp_pool\":\"%s .%d-.%d\","
             "\"ap_dhcp_leases\":%d,"
             "\"ap_dhcp_running\":%s,"
             /* A changed wireless-CarPlay flag only applies after a reboot: the
               * daemon never restarts the running Bluetooth stack for it. */
             "\"vbt_needs_reboot\":%s,"
             "\"carplay_ready\":%s,"
             "\"carplay_ie\":%s,"
             "\"carplay_iap2\":%s,"
             "\"carplay_mdns\":%s,"
             "\"ssh_active\":%s,"
             "\"ssh_enabled\":%s,"
             "\"ssh_port\":%d,"
             "\"ssh_port_fallback\":%s,"
             "\"vendor_ssh_22\":%s,"
             "\"secure_console\":%d,"
             "\"debug_console\":%s,"
             "\"imported\":%s,"
             "\"imported_from\":\"%s\","
             "\"client_ssid\":\"%s\","
             "\"client_networks\":\"%s\","
             "\"client_net_count\":%d,"
             "\"carplay_ssid\":\"%s\","
             "\"carplay_psk\":\"%s\","
             "\"carplay_psk_set\":%s,"
             "\"carplay_band\":%d,"
             "\"carplay_channel\":%d,"
             "\"carplay_btaddr\":\"%s\","
             "\"carplay_id\":\"%s\","
             "\"bt_discoverable\":%s,"
             "\"bt_pairable\":%s,"
             "\"pair_message\":\"%s\","
             "\"message\":\"%s\"}\n",
             WIFI_BUILD_ID, (long long)(time(NULL) * 1000LL), fresh ? "true" : "false",
             mode_name(),
             (g_apply_pid > 0 || g_work_pending) ? "true" : "false",
             g_home_seq, g_home_epoch, g_home_source, g_home_last_key,
             g_home_monitor ? "true" : "false",
             g_cfg.wlan_on ? "true" : "false",
             o->driver ? "true" : "false",
             radio_owner[0] ? radio_owner : "",
             ip_e, ssid_e, o->signal, o->connman_service ? "true" : "false",
             ap_role() == AP_PURPOSE_AA ? "true" : "false",
             o->ap_on ? "true" : "false", o->ap.role == 1 ? "true" : "false",
             o->ap.state, fresh ? o->ap.tether : -1, ap_e, o->clients,
             o->clients_known ? "true" : "false", g_cfg.cp_max_sta,
             ap_client_list_e, o->clients_truncated ? "true" : "false",
             g_cfg.ap_method == AP_METHOD_TETHER ? "tether" : "static",
             ap_role_name(ap_role()), ap_role_name(ap_role()), role_e, fail_e, ap_bssid_e,
             AP_DHCP_IP, AP_DHCP_POOL_FIRST, AP_DHCP_POOL_LAST,
             apd_leases_count(),
             apd_dhcpd_running() ? "true" : "false",
             g_vbt_needs_reboot ? "true" : "false",
              /* "ready" requires every wireless-CarPlay component, not just
               * one of the two services. */
             (g_cfg.mode == MODE_CARPLAY && g_cfg.wlan_on && !g_network_failed && o->ap_on &&
              g_carplay_ie && o->carplay_svc && o->mdns_svc) ? "true" : "false",
             g_carplay_ie ? "true" : "false",
             o->carplay_svc ? "true" : "false",
             o->mdns_svc ? "true" : "false",
             o->ssh_ours ? "true" : "false",
             g_cfg.ssh_enabled ? "true" : "false",
             active_ssh_port,
             g_ssh_port_fallback ? "true" : "false",
             o->vendor_ssh_22 ? "true" : "false",
             o->secure_console,
             o->debug_console ? "true" : "false",
             g_cfg.imported ? "true" : "false", imp_e,
             client_e, nets_e, net_total(), cps_e, cpsk_e, g_cfg.cp_psk[0] ? "true" : "false",
             g_cfg.cp_band, g_cfg.cp_channel, bt_e, id_e,
             g_bt_discoverable ? "true" : "false",
             g_bt_pairable ? "true" : "false",
             pair_e, msg_e);
}

static void write_status(void)
{
    if (g_in_child) return;
    char buf[8192];
    build_status(buf, sizeof(buf));
    write_file_atomic(g_status_path, buf, 0600);
}

/* ------------------------------------------------------------------ */
/* scan                                                                */
/* ------------------------------------------------------------------ */

static void write_status(void);

/* 2.4/5 GHz split and the channel number, both from a scan frequency in MHz:
 * this is the only place the UI's band label can come from. */
static const char *band_label(int freq)
{
    return freq >= 5000 ? "5" : (freq >= 2400 ? "2.4" : "?");
}

static int band_channel(int freq)
{
    return freq >= 5000 ? (freq - 5000) / 5 : (freq > 2407 ? (freq - 2407) / 5 : 0);
}

static void write_status(void);

static void scan_networks(char *out, size_t n)
{
    if (radio_begin("wifi_daemon", true) != 1) {
        snprintf(out, n, "{\"ok\":false,\"error\":\"Radio reserved by the other WiFi app; turn it Off first\"}\n");
        return;
    }
    /* Validate before canceling: a scan request while the CarPlay AP is up
     * must not kill the running apply as a side effect.  Scanning must also
     * not change the configured mode; if the stack was off, bring it up for
     * the scan only and put it back down afterwards. */
    if (g_cfg.mode == MODE_CARPLAY) {
        snprintf(out, n,
                 "{\"ok\":false,\"error\":\"Stop the CarPlay AP before scanning\"}\n");
        return;
    }
    ap_probe_t ap;
    ap_probe(&ap);
    if (ap.state != AP_ABSENT) {
        snprintf(out, n, "{\"ok\":false,\"error\":\"AP absence not confirmed; scanning blocked\"}\n");
        return;
    }
    bool was_off = !g_cfg.wlan_on || g_cfg.mode == MODE_OFF;
    if (was_off) {
        /* Scan-only bring-up: do not persist mode/wlan_on. */
        g_cfg.wlan_on = true;
        g_cfg.mode = MODE_CLIENT;
    }
    set_msg("Scanning...");
    write_status();
    if (!ensure_wifi_ready()) {
        if (was_off) {
            g_cfg.wlan_on = false;
            g_cfg.mode = MODE_OFF;
            apply_mode_work(false);
        }
        char msg_e[512];
        json_escape(msg_e, sizeof(msg_e), g_last_msg);
        snprintf(out, n, "{\"ok\":false,\"error\":\"%s\"}\n", msg_e);
        write_status();
        return;
    }
    iface_up();

    char buf[32768];
    int rc = -1;
    for (int attempt = 0; attempt < 2 && rc != 0; attempt++) {
        sh("wpa_cli -p " WPA_CTRL_DIR " -i wlan0 scan 2>/dev/null");
        sleep(3);
        rc = sh_out(buf, sizeof(buf), "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 scan_results 2>/dev/null");
        if (rc == 0 && strchr(buf, '\t'))
            break;
    }
    size_t used = 0;
    int count = 0;
    used += (size_t)snprintf(out + used, n - used,
                              "{\"ok\":true,\"gen\":%d,\"scanning\":false,\"networks\":[", g_apply_gen);

    if (rc == 0 && buf[0]) {
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line;
             line = strtok_r(NULL, "\n", &save)) {
            if (!strchr(line, '\t')) continue;
            char *fields[6] = {0};
            int nf = 0;
            char *p = line;
            for (; nf < 6; nf++) {
                fields[nf] = p;
                char *tab = strchr(p, '\t');
                if (!tab) break;
                *tab = 0;
                p = tab + 1;
            }
            if (nf < 4) continue;
            if (!strncmp(fields[0], "bssid", 5)) continue;
            const char *ssid = fields[4];
            if (!ssid[0]) continue;
            int sig = atoi(fields[2]);
            /* The list is what the UI shows, so carry the band facts with it:
             * scan_results gives the frequency in MHz, and that is the only
             * place the 2.4/5 GHz split can come from. */
            int freq = atoi(fields[1]);
            const char *band = band_label(freq);
            int chan = band_channel(freq);
            const char *flags = fields[3];
            const char *sec = strstr(flags, "WPA2") ? "WPA2" :
                              strstr(flags, "WPA") ? "WPA" :
                              strstr(flags, "WEP") ? "WEP" : "Open";
            char ssid_e[256], sec_e[64];
            json_escape(ssid_e, sizeof(ssid_e), ssid);
            json_escape(sec_e, sizeof(sec_e), sec);
            if (count) used += (size_t)snprintf(out + used, n - used, ",");
            used += (size_t)snprintf(out + used, n - used,
                                     "{\"ssid\":\"%s\",\"signal\":%d,\"security\":\"%s\","
                                     "\"freq\":%d,\"band\":\"%s\",\"channel\":%d}",
                                     ssid_e, sig, sec_e, freq, band, chan);
            count++;
            if (used > n - 512) break;
        }
    }

    if (!count) {
        /* Fallback: ConnMan services (no signal). */
        sh("connmanctl scan wifi 2>/dev/null");
        sleep(3);
        char svc[16384];
        if (sh_out(svc, sizeof(svc), "connmanctl services 2>/dev/null") == 0) {
            char *save = NULL;
            for (char *line = strtok_r(svc, "\n", &save); line;
                 line = strtok_r(NULL, "\n", &save)) {
                char *service = strstr(line, "wifi_");
                if (!service) continue;

                char *ssid = line;
                while (*ssid && isspace((unsigned char)*ssid)) ssid++;
                if (*ssid == '*') {
                    while (*ssid && !isspace((unsigned char)*ssid)) ssid++;
                    while (*ssid && isspace((unsigned char)*ssid)) ssid++;
                }
                char *end = service;
                while (end > ssid && isspace((unsigned char)end[-1])) end--;
                if (end <= ssid) continue;
                char saved = *end;
                *end = 0;

                char ssid_e[256];
                json_escape(ssid_e, sizeof(ssid_e), ssid);
                if (count) used += (size_t)snprintf(out + used, n - used, ",");
                used += (size_t)snprintf(out + used, n - used,
                                         "{\"ssid\":\"%s\",\"signal\":0,\"security\":\"?\","
                                         "\"freq\":0,\"band\":\"?\",\"channel\":0}",
                                         ssid_e);
                *end = saved;
                count++;
                if (used > n - 512) break;
            }
        }
    }

    snprintf(out + used, n - used, "]}\n");
    if (count)
        set_msg("scan: %d network(s) found", count);
    else
        set_msg("scan: no networks found");
    if (was_off) {
        /* Restore the configured off state; the scan was temporary. */
        g_cfg.wlan_on = false;
        g_cfg.mode = MODE_OFF;
        apply_mode_work(false);
    }
    write_status();
}

/* ------------------------------------------------------------------ */
/* log dump to USB                                                     */
/* ------------------------------------------------------------------ */

/* Find the mounted USB stick via /proc/mounts.  Only real mount points
 * (vfat/exfat/ntfs under /media/usb, /run/media or /mnt) qualify, so we
 * never write into the automounter's own directory.  WIFI_USB_ROOT
 * overrides everything (used by the offline tests). */
static bool is_media_mount(const char *mp)
{
    return !strncmp(mp, "/media/usb", 10) ||
           !strncmp(mp, "/media/", 7) ||
           !strncmp(mp, "/run/media", 10);
}

static bool is_removable_dev(const char *dev)
{
    return !strncmp(dev, "/dev/sd", 7) ||
           !strncmp(dev, "/dev/mmcblk", 11) ||
           !strncmp(dev, "/dev/sr", 7);
}

static bool find_usb_dir(char *out, size_t n)
{
    if (out && n) out[0] = 0;
    const char *env = getenv("WIFI_USB_ROOT");
    if (env && *env) {
        str_copy(out, n, env);
        return true;
    }

    /* No fstype whitelist: the car's exFAT is Tuxera texfat, and FUSE
     * mounts show up as fuseblk/fuse.exfat.  Matching real mount points
     * from /proc/mounts (not globbing directories) already avoids the
     * automounter's own workspace.  Prefer removable block devices. */
    const char *mounts_env = getenv("WIFI_MOUNTS_FILE");
    const char *mounts = (mounts_env && *mounts_env) ? mounts_env : "/proc/mounts";
    bool test_mounts = mounts_env && *mounts_env;
    char buf[16384];
    if (read_file(mounts, buf, sizeof(buf)) <= 0) return false;

    for (int pass = 0; pass < 2; pass++) {
        char copy[16384];
        str_copy(copy, sizeof(copy), buf);
        char *save = NULL;
        for (char *line = strtok_r(copy, "\n", &save); line;
             line = strtok_r(NULL, "\n", &save)) {
            char dev[256], mp[512];
            if (sscanf(line, "%255s %511s", dev, mp) != 2) continue;
            if (!test_mounts && !is_media_mount(mp)) continue;
            if (pass == 0 && !is_removable_dev(dev)) continue;
            struct stat st;
            if (stat(mp, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
            str_copy(out, n, mp);
            return true;
        }
    }
    return false;
}

static void copy_if_exists(const char *dst_dir, const char *src)
{
    const char *base = strrchr(src, '/');
    base = base ? base + 1 : src;
    FILE *in = fopen(src, "r");
    if (!in) return;
    char path[768]; snprintf(path, sizeof(path), "%s/%s", dst_dir, base);
    FILE *out = fopen(path, "w");
    if (out) {
        char buf[4096]; size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)))
            if (fwrite(buf, 1, n, out) != n) break;
        fclose(out);
    }
    fclose(in);
}

static bool credential_line(const char *s)
{
    return strcasestr(s, "passphrase") || strcasestr(s, "password") ||
           strcasestr(s, "psk") || strstr(s, "set_network") ||
           strstr(s, "connmanctl>") || strstr(s, "Error '") ||
           strcasestr(s, "hexdump") || strcasestr(s, "private key");
}

/* Old logs may contain credentials no longer in g_cfg. Export only recognised
 * event lines, not raw CLI transcripts, arbitrary historical continuation
 * lines or key dumps. Keep the original logs private on the head unit. */
static void copy_event_log(const char *dst_dir, const char *src)
{
    FILE *in = fopen(src, "r");
    if (!in) return;
    const char *base = strrchr(src, '/');
    char path[768]; snprintf(path, sizeof(path), "%s/%s", dst_dir, base ? base + 1 : src);
    FILE *out = fopen(path, "w");
    if (!out) { fclose(in); return; }
    fputs("Sanitized event-only export; raw transcripts and key material omitted.\n", out);
    unsigned scan_failure_count = 0;
    char first_scan_failure[512] = "", last_scan_failure[512] = "";
    char line[4096];
    while (fgets(line, sizeof(line), in)) {
        bool whole = strchr(line, '\n') != NULL;
        if (!whole) { int c; while ((c = fgetc(in)) != EOF && c != '\n') {} continue; }
        if (credential_line(line)) continue;
        bool event = strstr(line, "State:") || strstr(line, "CTRL-EVENT-") ||
                     strstr(line, "AP-ENABLED") || strstr(line, "AP-DISABLED") ||
                      strstr(line, "Failed to start AP functionality") ||
                      strstr(line, " AP stage=") || strstr(line, " AP tether request frequency=") ||
                      strstr(line, " AP failure: get ap_scan") || strstr(line, " station reconciliation:") ||
                      strstr(line, " AP startup: unexpected station") ||
                      strstr(line, "[ Disconnect ] wpas_dbus_handler_disconnect") ||
                      strstr(line, "nl80211 driver interface is not designed to be used with ap_scan=2") ||
                      strstr(line, "supplicant launch:") ||
                      strstr(line, "nl80211: Failed") || strstr(line, "nl80211: Could not") ||
                      strstr(line, "nl80211: Set freq") || strstr(line, "nl80211: Set beacon") ||
                      strstr(line, "Failed to initialize wpa_supplicant") ||
                      strstr(line, "Failed to add interface") || strstr(line, "Failed to read or parse configuration") ||
                      strstr(line, "failed to parse") || strstr(line, "ctrl_iface exists") ||
                      strstr(line, "Could not configure driver mode") ||
                     strstr(line, " wifi_daemon started:") ||
                     /* Import diagnostics contain only verdicts and lengths (never
                      * the PSK): expose whether wifi.txt made it into config.conf
                      * AND the actual supplicant -c file. The old dump filtered these
                      * lines, so WRONG_KEY could not be separated from stale source
                      * data even though the daemon already checked both. */
                     strstr(line, " import:") ||
                     strstr(line, " watchdog:") || strstr(line, " apply ") ||
                     strstr(line, " worker ") || strstr(line, " started wpa_supplicant") ||
                     strstr(line, " control socket ") || strstr(line, " msg:") ||
                     /* The apply phase and the tether/ssh decisions are the whole
                      * point of a dump: without them the bundle could not say where
                      * the worker stalled or why the AP never came up (2026-11-25). */
                     strstr(line, " apply: phase=") ||
                     strstr(line, "AP tether refused by the vendor") ||
                     strstr(line, " ssh:") || strstr(line, " ssh deferred:") ||
                     /* The static AP's own diagnostics: which attempt failed, why,
                      * the regdomain it got and what the DHCP server did.  Without
                      * these the 2026-11-25 bundle showed "AP stage=static-start-
                      * attempt" and nothing that explained it. */
                     strstr(line, "static AP:") || strstr(line, "dhcpd:") ||
                     /* Our own DHCP client's verdict ("dhcp: lease 10.45.236.x via …",
                      * "dhcp: no lease on wlan0 …", "dhcp: clients rc=…").  Without
                      * these the 2026-11-26 11:15 dump showed an associated link
                      * (ssid + signal) and an empty ip, and nothing in between. */
                     strstr(line, "dhcp:") || strstr(line, "connmanctl technologies");
        if (!event) continue;
redact_secret(line, g_cfg.cp_psk); redact_secret(line, g_cfg.psk);
if (strstr(line, "CTRL-EVENT-SCAN-FAILED")) {
    char sample[512];
    str_copy(sample, sizeof(sample), line);
    char *clean = trim(sample);
    if (clean != sample) memmove(sample, clean, strlen(clean) + 1);
    if (scan_failure_count == 0) {
        str_copy(first_scan_failure, sizeof(first_scan_failure), sample);
        fputs(line, out);
    }
    scan_failure_count++;
    str_copy(last_scan_failure, sizeof(last_scan_failure), sample);
    continue;
}
fputs(line, out);
    }
    if (scan_failure_count > 1)
        fprintf(out, "scan-failure summary: count=%u first=%s last=%s\n",
                scan_failure_count, first_scan_failure, last_scan_failure);
    fclose(in); fclose(out);
}

static void scrub_snapshot(char *out)
{
    redact_secret(out, g_cfg.cp_psk); redact_secret(out, g_cfg.psk);
    char *p = out;
    while (*p) {
        char *end = strchr(p, '\n');
        char saved = end ? *end : 0;
        if (end) *end = 0;
        bool sensitive = credential_line(p);
        if (end) *end = saved;
        if (sensitive) {
            if (end) memmove(p, end + 1, strlen(end + 1) + 1);
            else *p = 0;
        } else if (end) p = end + 1;
        else break;
    }
}

/* config.conf with the client and CarPlay keys removed. */
static void copy_config_redacted(const char *dst_dir)
{
    char buf[8192];
    if (read_file(CONFIG_PATH, buf, sizeof(buf)) <= 0) return;

    char out[16384];
    size_t j = 0;
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line;
         line = strtok_r(NULL, "\n", &save)) {
        const char *emit = line;
        if (!strncmp(line, "psk=", 4)) emit = "psk=<redacted>";
        else if (!strncmp(line, "net2_psk=", 9)) emit = "net2_psk=<redacted>";
        else if (!strncmp(line, "net3_psk=", 9)) emit = "net3_psk=<redacted>";
        else if (!strncmp(line, "net4_psk=", 9)) emit = "net4_psk=<redacted>";
        else if (!strncmp(line, "carplay_psk=", 12)) emit = "carplay_psk=<redacted>";
        size_t len = strlen(emit);
        if (j + len + 2 >= sizeof(out)) break;
        memcpy(out + j, emit, len);
        j += len;
        out[j++] = '\n';
    }
    out[j] = 0;
    char dst[512];
    snprintf(dst, sizeof(dst), "%s/config.conf", dst_dir);
    write_file_atomic(dst, out, 0644);
}

/* Run a snapshot command and scrub known secret material (the AP passphrase
 * appears both in config.conf and in connmanctl's TetheringPassphrase) before
 * writing it to the USB bundle. */
static void snap_cmd(FILE *f, const char *cmd)
{
    char out[16384] = "";
    fprintf(f, "\n$ %s\n", cmd);
    sh_out(out, sizeof(out), "%s 2>&1", cmd);
    scrub_snapshot(out);
    fputs(out, f);
    fprintf(f, "\n");
}

static bool redact_json_string(char *buf, size_t n, const char *field)
{
    char needle[80]; snprintf(needle, sizeof(needle), "\"%s\"", field);
    char *start = buf, *key;
    while ((key = strstr(start, needle))) {
        char *value = key + strlen(needle);
        while (isspace((unsigned char)*value)) value++;
        if (*value != ':') { start = value; continue; }
        value++;
        while (isspace((unsigned char)*value)) value++;
        if (*value != '"') return false;
        char *end = value + 1;
        while (*end && *end != '"') {
            if (*end == '\\' && end[1]) end++;
            end++;
        }
        if (*end != '"') return false;
        end++;
        const char *redacted = "\"<redacted>\"";
        size_t prefix = (size_t)(value - buf), tail = strlen(end);
        if (prefix + strlen(redacted) + tail + 1 >= n) return false;
        memmove(value + strlen(redacted), end, tail + 1);
        memcpy(value, redacted, strlen(redacted));
        start = value + strlen(redacted);
    }
    return true;
}

/* Preserve the recorded observations/timestamps, including in one-shot dumps
 * that have no live observation cache. Scrub fields structurally so historical
 * keys need not equal the current configuration. Omit free-form old messages. */
static void copy_status_redacted(const char *dst_dir)
{
    char buf[8192];
    if (read_file(g_status_path, buf, sizeof(buf)) <= 0) return;
    const char *fields[] = {"carplay_psk", "psk", "password", "message", NULL};
    for (int i = 0; fields[i]; i++)
        if (!redact_json_string(buf, sizeof(buf), fields[i])) return;
    char dst[512];
    snprintf(dst, sizeof(dst), "%s/status.json", dst_dir);
    write_file_atomic(dst, buf, 0644);
}

/* Keep only the newest LOG_DUMP_KEEP bundles; stamps are fixed width so
 * a lexical sort is a chronological sort. */
#define LOG_DUMP_KEEP 5
static bool is_pruneable_name(const char *name)
{
    if (!name || strlen(name) != 24 || strncmp(name, "wifi_logs_", 10)) return false;
    for (int i = 10; i < 24; i++) if (!isdigit((unsigned char)name[i])) return false;
    return true;
}

static bool remove_tree_at(int parent, const char *name, int depth)
{
    struct stat st;
    if (fstatat(parent, name, &st, AT_SYMLINK_NOFOLLOW) != 0) return errno == ENOENT;
    if (!S_ISDIR(st.st_mode)) return unlinkat(parent, name, 0) == 0;
    if (depth >= 16) return false;
    int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    DIR *d = fdopendir(fd);
    if (!d) { close(fd); return false; }
    struct dirent *de;
    bool ok = true;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        if (!remove_tree_at(fd, de->d_name, depth + 1)) ok = false;
    }
    closedir(d);
    return ok && unlinkat(parent, name, AT_REMOVEDIR) == 0;
}

static int dump_filter(const struct dirent *de) { return is_pruneable_name(de->d_name); }

static void prune_old_dumps(const char *usb)
{
    int fd = open(usb, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    struct dirent **names = NULL;
    int count = scandir(usb, &names, dump_filter, alphasort);
    int directories = 0;
    for (int i = 0; i < count; i++) {
        struct stat st;
        if (fstatat(fd, names[i]->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode)) directories++;
    }
    for (int i = 0; i < count; i++) {
        struct stat st;
        if (directories > LOG_DUMP_KEEP &&
            fstatat(fd, names[i]->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(st.st_mode) &&
            remove_tree_at(fd, names[i]->d_name, 0)) directories--;
        free(names[i]);
    }
    free(names); close(fd);
}

static bool dump_logs_to_usb(bool verbose)
{
    char usb[512];
    if (!find_usb_dir(usb, sizeof(usb))) {
        log_msg("log dump: no USB mount found");
        if (verbose) set_msg("log dump: no USB stick found");
        return false;
    }
    char usb_q[2200]; shq(usb_q, sizeof(usb_q), usb);
    sh("mount -o remount,rw %s 2>/dev/null", usb_q);

    char stamp[32];
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(stamp, sizeof(stamp), "%Y%m%d%H%M%S", &tm);

    char dir[768];
    snprintf(dir, sizeof(dir), "%s/wifi_logs_%s", usb, stamp);
    /* Never follow pre-existing bundle/file symlinks or overwrite a bundle
     * created by another request in the same second. */
    if (mkdir(dir, 0700) != 0) {
        log_msg("log dump: mkdir %s failed: %s", dir, strerror(errno));
        if (verbose) set_msg("log dump failed: %s", strerror(errno));
        return false;
    }

    copy_event_log(dir, LOG_PATH);
    copy_event_log(dir, WPA_LOG);
    copy_event_log(dir, APP_DIR "/ssh.log");
    copy_event_log(dir, APP_DIR "/install.log");
    copy_status_redacted(dir);
    copy_if_exists(dir, HOME_STATE);
    /* Did the initial_root failsafe even start the stick?  Without these the
     * bundle cannot answer "why was there no beep": the master's own
     * run_stuff_started.log lives on the stick, and the loader's log lives on
     * the unit (2026-11-25: a plug-in round wrote no result and no beep, and
     * nothing in the dump said whether the loader ran). */
    copy_if_exists(dir, "/rw_data/initial_root.log");
    copy_if_exists(dir, "/rw_data/initial_root_boot.txt");
    copy_if_exists(dir, "/rw_data/second_stage_preflight.txt");
    copy_config_redacted(dir);

    char state[800];
    snprintf(state, sizeof(state), "%s/state.txt", dir);
    FILE *f = fopen(state, "w");
    if (f) {
        fprintf(f, "wifi log dump %s build_id=%s mono_ms=%lld\n", stamp, WIFI_BUILD_ID, (long long)now_ms());
        snap_cmd(f, "uname -a");
        snap_cmd(f, "cat /proc/mounts");
        /* Is a stick mounted, and is the failsafe's own ledger present?  The
         * loader scans the media usb tree for run_stuff.sh first, so a mount that
         * exists without a run is the difference between "not mounted" and
         * "gated". */
        snap_cmd(f, "ls -la /media/usb /media/usb/* /run/media /mnt 2>/dev/null | sed -n '1,60p'");
        snap_cmd(f, "ls -la /rw_data/initial_root.log /rw_data/RUN_STUFF_OK.txt /rw_data/*.scourge-ledger 2>/dev/null");
        snap_cmd(f, "date");
        snap_cmd(f, "ps w | grep -E 'wpa_supplicant|connmand|supplicantmanager|wifi_daemon|dropbear|vbtd' | grep -v grep");
        snap_cmd(f, "connmanctl technologies");
        snap_cmd(f, "connmanctl services");
        snap_cmd(f, "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 status");
        snap_cmd(f, "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 get ap_scan");
        snap_cmd(f, "wpa_cli -p " WPA_CTRL_DIR " -i wlan0 scan_results");
        snap_cmd(f, "ls -la " WPA_CTRL_DIR);
        snap_cmd(f, "getfattr -n security.SMACK64 /rw_data/wifi/wifi_daemon /rw_data/wifi/bin/dropbearmulti");
        snap_cmd(f, "getfattr -n security.SMACK64EXEC /rw_data/wifi/wifi_daemon /rw_data/wifi/bin/dropbearmulti");
        snap_cmd(f, "systemctl is-enabled supplicantmanager.path supplicantmanager.service");
        snap_cmd(f, "iw dev wlan0 info");
        snap_cmd(f, "iwconfig wlan0");
        snap_cmd(f,
                 "grep -RIn 'wifiPage\\.\\(visible\\|open\\|close\\)' "
                 "/app/share/AppHomeScreen/qml_eco3.0 2>/dev/null | head -80");
        snap_cmd(f,
                 "journalctl -b --no-pager 2>/dev/null | "
                 "grep -iE 'WifiPage|qml' | tail -n 200");
        /* Radio capability, which nothing else in the bundle records: does the
         * FullMAC driver advertise AP mode, and are 5 GHz channels available?
         * The vendor bcmdhd driver is out-of-tree and NOT part of LG's OSS drop
         * (their defconfig has CONFIG_BRCMFMAC unset, CONFIG_CFG80211=m,
         * CONFIG_MAC80211 unset), so the unit itself has to answer this. */
        snap_cmd(f, "iw list 2>&1 | sed -n '1,140p'");
        snap_cmd(f, "iw reg get");
        /* Why the regulatory domain did or did not stick: the CRDA stand-in's own
         * verdict, the module parameter it tried, and cfg80211's own words. */
        snap_cmd(f, "cat /rw_data/wifi/regd.json 2>&1; tail -n 20 /rw_data/wifi/regd.log 2>&1");
        snap_cmd(f, "cat /sys/module/cfg80211/parameters/ieee80211_regdom 2>&1");
        snap_cmd(f, "dmesg 2>/dev/null | grep -iE 'cfg80211|regulatory|regdomain|country' | tail -n 40");
        snap_cmd(f, "grep -i dhd /proc/modules");
        snap_cmd(f, "iw dev wlan0 link");
        snap_cmd(f, "ifconfig wlan0");
        /* "Is anything listening on 2222?" was the question every bundle left
         * unanswered; ss may be absent on this image, so fall back to the
         * kernel table (2222 = 0x08AE). */
        snap_cmd(f, "ss -ltn 2>&1 || netstat -ltn 2>&1");
        /* Which supplicant exists at all, and where its socket is: the 10:47 run had
         * an empty /var/run/wpa_supplicant with no explanation in the dump. */
        snap_cmd(f, "ls -la /usr/sbin/wpa_supplicant /sbin/wpa_supplicant 2>&1");
        snap_cmd(f, "pidof wpa_supplicant; ps w 2>/dev/null | grep -E 'wpa_supplicant|supplicantmanager' | grep -v grep");
        snap_cmd(f, "ls -la /var/run/wpa_supplicant /run/wpa_supplicant /etc/wifi/sockets /data/misc/wifi/sockets 2>&1");
        snap_cmd(f, "cat /rw_data/wifi/wpa_supplicant.conf 2>&1 | head -n 40");
        /* The lease side of the same question: who holds an address, what the route
         * table says, and whether our DHCP client is even there. */
        snap_cmd(f, "ip -4 addr show wlan0 2>&1; ip route 2>&1; cat /proc/net/arp 2>&1");
        snap_cmd(f, "ls -la /rw_data/wifi/bin/dhcp_client 2>&1; /rw_data/wifi/bin/dhcp_client -h 2>&1 | head -n 5");
        snap_cmd(f, "grep -i ':08AE' /proc/net/tcp /proc/net/tcp6");
        snap_cmd(f, "iptables -S");
        snap_cmd(f, "dmesg | tail -n 200");
        snap_cmd(f, "grep -n ENABLE_WIRELESS_CARPLAY /app/data/vbt/VBTConfig.json /rw_data/app_data/vbt/VBTConfig.json");
        fclose(f);
    }

    prune_old_dumps(usb);

    g_last_autodump_ms = now_ms();
    log_msg("log dump written to %s", dir);
    if (verbose)
        set_msg("logs saved to %s", dir);
    return true;
}

/* ------------------------------------------------------------------ */
/* HTTP                                                                */
/* ------------------------------------------------------------------ */

static void http_reply(int fd, int code, const char *body)
{
    char hdr[256];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: application/json\r\n"
                     "Content-Length: %zu\r\n"
                     "Connection: close\r\n"
                     "Cache-Control: no-store\r\n\r\n",
                     code, code == 200 ? "OK" : "Error", strlen(body));
    if (n > 0) (void)write(fd, hdr, (size_t)n);
    (void)write(fd, body, strlen(body));
}

static void url_decode(char *s)
{
    char *w = s;
    for (char *r = s; *r; r++) {
        if (*r == '%' && isxdigit((unsigned char)r[1]) &&
            isxdigit((unsigned char)r[2])) {
            char hex[3] = {r[1], r[2], 0};
            *w++ = (char)strtol(hex, NULL, 16);
            r += 2;
        } else if (*r == '+') {
            *w++ = ' ';
        } else {
            *w++ = *r;
        }
    }
    *w = 0;
}

static bool query_get(const char *query, const char *name, char *out, size_t n)
{
    if (out && n) out[0] = 0;
    if (!query) return false;
    size_t nlen = strlen(name);
    const char *p = query;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        const char *eq = memchr(p, '=', len);
        if (eq && (size_t)(eq - p) == nlen && !strncmp(p, name, nlen)) {
            size_t vlen = len - (size_t)(eq - p) - 1;
            char tmp[512];
            if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
            memcpy(tmp, eq + 1, vlen);
            tmp[vlen] = 0;
            url_decode(tmp);
            str_copy(out, n, tmp);
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

/* Deliberately expose only known event descriptions, never raw logs: vendor
 * messages can contain phone identifiers, and AA traffic can include AP keys. */
static const char *projection_event(const char *source, const char *line)
{
    if (!strcmp(source, "usb")) {
        if (strcasestr(line, "aoap") || strcasestr(line, "accessory mode"))
            return "AppProjection: USB accessory event";
        if ((strcasestr(line, "android auto") || strcasestr(line, "androidauto")) &&
            strcasestr(line, "usb"))
            return "AppProjection: USB Android Auto event";
        return NULL;
    }
    if (!strcmp(source, "bt")) {
        if (!strncmp(line, "rfcomm: event ", 14)) {
            if (strstr(line, "(open)")) return "AA Bluetooth: RFCOMM opened";
            if (strstr(line, "(close)")) return "AA Bluetooth: RFCOMM closed";
            if (strstr(line, "(error)")) return "AA Bluetooth: RFCOMM error";
        }
        if (strstr(line, "sdp: protocol list published")) return "AA Bluetooth: local SDP registration reported";
        if (strstr(line, "rfcomm: create channel 8 -> rc=0 ")) return "AA Bluetooth: local RFCOMM listener registered";
        if (strstr(line, "vendor readiness timed out")) return "AA Bluetooth: vendor stack readiness timed out";
        if (strstr(line, "aa_bootstrap: registration failed")) return "AA Bluetooth: registration failed";
        if (strcasestr(line, "vbtd.service: main process exited"))
            return "Vendor Bluetooth: service process exited";
        if (strcasestr(line, "HFP connected")) return "Vendor Bluetooth: hands-free connected";
        if (strcasestr(line, "HFP disconnected")) return "Vendor Bluetooth: hands-free disconnected";
        return NULL;
    }
    if (strstr(line, "wpp: sent start request")) return "Wireless AA: WPP start sent";
    if (strstr(line, "wpp: wrote ")) return "Wireless AA: WPP reply sent";
    if (strstr(line, "ap: requested AA AP")) return "Wireless AA: access point requested";
    if (strstr(line, "endpoint did not become ready")) return "Wireless AA: access point readiness timed out";
    if (strstr(line, "wpp: unpack failed")) return "Wireless AA: invalid or incomplete WPP frame";
    if (strstr(line, "wpp: refusing to start") || strstr(line, "withholding WifiInfoResponse"))
        return "Wireless AA: prerequisites missing; WPP did not continue";
    if (strstr(line, "sessiond: started") || strstr(line, "sessiond: adopting existing listener"))
        return "AA daemon: TCP listener started";
    if (strstr(line, "TLS configuration rejected")) return "AA daemon: TLS configuration rejected";
    if (strstr(line, "listener open failed")) return "AA daemon: TCP listener could not start";
    if (!strncmp(line, "session=", 8)) return "AA daemon: protocol session ended; see daemon diagnostics";
    return NULL;
}

static void projection_append_events(char *body, size_t size, const char *source, char *log, bool *first)
{
    const char *recent[10] = {0};
    size_t count = 0;
    char *save = NULL;
    for (char *line = strtok_r(log, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        const char *event = projection_event(source, line);
        if (event) recent[count++ % 10] = event;
    }
    for (size_t i = count > 10 ? count - 10 : 0; i < count; ++i) {
        size_t used = strlen(body);
        snprintf(body + used, size - used, "%s\"%s\"", *first ? "" : ",", recent[i % 10]);
        *first = false;
    }
}

static bool projection_usb_accessory(const char *root)
{
    DIR *usb = opendir(root);
    if (!usb) return false;
    bool found = false;
    struct dirent *entry;
    for (unsigned scanned = 0; scanned < 128 && (entry = readdir(usb)); ++scanned) {
        if (!isdigit((unsigned char)entry->d_name[0]) || strchr(entry->d_name, ':')) continue;
        char path[512], id[32];
        snprintf(path, sizeof(path), "%s/%s/idVendor", root, entry->d_name);
        if (read_file(path, id, sizeof(id)) <= 0 || strcmp(trim(id), "18d1")) continue;
        snprintf(path, sizeof(path), "%s/%s/idProduct", root, entry->d_name);
        if (read_file(path, id, sizeof(id)) <= 0) continue;
        char *pid = trim(id);
        if (!strcmp(pid, "2d00") || !strcmp(pid, "2d01") || !strcmp(pid, "2d04") || !strcmp(pid, "2d05")) {
            found = true;
            break;
        }
    }
    closedir(usb);
    return found;
}

static int projection_diagnostics(const char *source, char *body, size_t size)
{
    char log[8192] = "";
    const char *summary;
    bool usb = !strcmp(source, "usb");
    bool bluetooth = !strcmp(source, "bt");
    const char *journal_error = NULL;
    if (usb) {
        /* DLT-only messages may be absent from journald. The USB accessory
         * identity is independent evidence, not proof of an AA session. */
        bool accessory = projection_usb_accessory("/sys/bus/usb/devices");
        summary = accessory ? "USB accessory detected; projection not verified"
                            : "No Android USB accessory detected";
        if (sh_out_to(350, log, sizeof(log),
                      "journalctl -b --no-pager -o cat -n 40 _COMM=AppProjection 2>/dev/null") != 0) {
            journal_error = "AppProjection journal unavailable";
            log[0] = 0;
        }
    } else if (bluetooth || !strcmp(source, "aa")) {
        if (bluetooth) {
            bool active = pid_by_comm("vbtd-51") > 0 || pid_by_comm("vbtd-63") > 0 || pid_by_comm("vbtd") > 0;
            summary = active ? "Vendor Bluetooth running; recent AA Bluetooth events"
                             : "Vendor Bluetooth not seen; recent AA Bluetooth events";
        } else {
            bool ready = ap_role() == AP_PURPOSE_AA && g_observed.ap.state == AP_READY &&
                         g_observed_ms > 0 && now_ms() - g_observed_ms < 15000;
            summary = ready ? "AA access point ready; recent AA events (not session proof)"
                            : "AA access point not confirmed; recent AA events";
        }
        (void)read_tail(APP_DIR "/../aa/aa_bootstrap.log", log, sizeof(log));
    } else {
        snprintf(body, size, "{\"ok\":false,\"error\":\"unknown projection diagnostic source\"}\n");
        return 400;
    }
    snprintf(body, size, "{\"ok\":true,\"summary\":\"%s\",\"events\":[", summary);
    bool first = true;
    projection_append_events(body, size, source, log, &first);
    if (bluetooth) {
        if (sh_out_to(350, log, sizeof(log),
                      "journalctl -b --no-pager -o cat -n 40 -u vbtd.service 2>/dev/null") == 0)
            projection_append_events(body, size, source, log, &first);
        else
            journal_error = "Vendor Bluetooth journal unavailable";
    } else if (!usb) {
        log[0] = 0;
        (void)read_tail(APP_DIR "/../aa/sessiond.log", log, sizeof(log));
        projection_append_events(body, size, source, log, &first);
    }
    size_t used = strlen(body);
    if (journal_error) {
        snprintf(body + used, size - used, "%s\"%s\"", first ? "" : ",", journal_error);
        used = strlen(body);
    }
    snprintf(body + used, size - used, "]}\n");
    return 200;
}


/* ------------------------------------------------------------------ */
/* HUD navi capture: parked-car D-Bus + micom UART recording.         */
/* The capture script and micom_tap binary live in the hudnav dir     */
/* (staged by the installer); the daemon only supervises them so the  */
/* Projection page can start/stop/save from the screen.              */
/* ------------------------------------------------------------------ */
#define HUD_DIR_DEFAULT "/rw_data/hudnav"
#define HUD_CAPTURE_SECONDS "600"

static void hud_dir(char *out, size_t n)
{
    const char *env = getenv("WIFI_HUD_DIR");
    str_copy(out, n, (env && *env) ? env : HUD_DIR_DEFAULT);
}

static long hud_count_lines(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    long lines = 0;
    char buf[8192];
    ssize_t nr;
    while ((nr = read(fd, buf, sizeof(buf))) > 0)
        for (ssize_t i = 0; i < nr; i++)
            if (buf[i] == '\n') lines++;
    close(fd);
    return lines;
}

static bool hud_pid_running(pid_t pid)
{
    if (pid <= 1 || kill(pid, 0) != 0) return false;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    char buf[256];
    if (read_file(path, buf, sizeof(buf)) <= 0) return true;
    const char *rp = strrchr(buf, ')');
    return !(rp && rp[1] == ' ' && rp[2] == 'Z');
}

static bool hud_read_pid(const char *pidfile, pid_t *out)
{
    char buf[32];
    if (read_file(pidfile, buf, sizeof(buf)) <= 0) return false;
    long pid = atol(buf);
    if (pid <= 1) return false;
    if (out) *out = (pid_t)pid;
    return true;
}

static bool hud_pidfile_running(const char *pidfile)
{
    pid_t pid = 0;
    return hud_read_pid(pidfile, &pid) && hud_pid_running(pid);
}

static void hud_write_pid(const char *pidfile, pid_t pid)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%d\n", (int)pid);
    write_file_atomic(pidfile, buf, 0644);
}

static pid_t hud_spawn(const char *outpath, const char *file, char *const argv[])
{
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        g_in_child = true;
        close_child_fds(-1);
        int fd = open(outpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > 2) close(fd);
        }
        int nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (nul >= 0) { dup2(nul, STDIN_FILENO); close(nul); }
        execv(file, argv);
        _exit(127);
    }
    if (pid > 0) setpgid(pid, pid);
    return pid;
}

static void hud_stop_pidfile(const char *pidfile)
{
    pid_t pid = 0;
    if (hud_read_pid(pidfile, &pid) && hud_pid_running(pid)) {
        kill(-pid, SIGTERM);
        kill(pid, SIGTERM);
        for (int i = 0; i < 30 && hud_pid_running(pid); i++) usleep(100000);
        if (hud_pid_running(pid)) { kill(-pid, SIGKILL); kill(pid, SIGKILL); }
        int st = 0;
        waitpid(pid, &st, WNOHANG);
    }
    unlink(pidfile);
}

static void hud_capture_stop(void)
{
    char dir[512], pidfile[640];
    hud_dir(dir, sizeof(dir));
    snprintf(pidfile, sizeof(pidfile), "%s/capture-dbus.pid", dir);
    hud_stop_pidfile(pidfile);
    snprintf(pidfile, sizeof(pidfile), "%s/capture-tap.pid", dir);
    hud_stop_pidfile(pidfile);
}

static bool hud_capture_start(bool *already)
{
    char dir[512];
    hud_dir(dir, sizeof(dir));
    mkdir(dir, 0700);
    char dbuslog[640], taplog[640], dbuspid[640], tappid[640], script[640], tapbin[640], out[640];
    snprintf(dbuslog, sizeof(dbuslog), "%s/cluster-bus.log", dir);
    snprintf(taplog, sizeof(taplog), "%s/micom-tap.log", dir);
    snprintf(dbuspid, sizeof(dbuspid), "%s/capture-dbus.pid", dir);
    snprintf(tappid, sizeof(tappid), "%s/capture-tap.pid", dir);
    snprintf(script, sizeof(script), "%s/capture-cluster-bus.sh", dir);
    snprintf(tapbin, sizeof(tapbin), "%s/micom_tap", dir);
    bool dbus_run = hud_pidfile_running(dbuspid);
    bool tap_run = hud_pidfile_running(tappid);
    if (already) *already = dbus_run || tap_run;
    bool started = dbus_run || tap_run;
    if (!dbus_run && file_exists(script)) {
        char *argv[] = {"/bin/sh", "sh", script, HUD_CAPTURE_SECONDS, dbuslog, NULL};
        snprintf(out, sizeof(out), "%s/capture.out", dir);
        pid_t pid = hud_spawn(out, "/bin/sh", argv);
        if (pid > 0) { hud_write_pid(dbuspid, pid); started = true; }
    }
    if (!tap_run && file_exists(tapbin)) {
        char *argv[] = {tapbin, "--seconds", HUD_CAPTURE_SECONDS, "--log", taplog, NULL};
        snprintf(out, sizeof(out), "%s/micom-tap.out", dir);
        pid_t pid = hud_spawn(out, tapbin, argv);
        if (pid > 0) { hud_write_pid(tappid, pid); started = true; }
    }
    return started;
}

static bool hud_capture_save(char *saved, size_t n)
{
    hud_capture_stop();
    char usb[512];
    if (!find_usb_dir(usb, sizeof(usb))) return false;
    char usb_q[2200];
    shq(usb_q, sizeof(usb_q), usb);
    sh("mount -o remount,rw %s 2>/dev/null", usb_q);
    char stamp[32];
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(stamp, sizeof(stamp), "%Y%m%d%H%M%S", &tm);
    char dest[768];
    snprintf(dest, sizeof(dest), "%s/hud-capture_%s", usb, stamp);
    if (mkdir(dest, 0700) != 0) return false;
    char dir[512], src[640];
    hud_dir(dir, sizeof(dir));
    const char *names[] = {"cluster-bus.log", "micom-tap.log", "capture.out", "micom-tap.out"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        snprintf(src, sizeof(src), "%s/%s", dir, names[i]);
        copy_if_exists(dest, src);
    }
    sh("sync 2>/dev/null");
    if (saved && n) snprintf(saved, n, "hud-capture_%s", stamp);
    return true;
}
static void http_handle(int fd)
{
    char req[4096];
    size_t used = 0;
    req[0] = 0;
    int64_t deadline = now_ms() + 200;
    while (used + 1 < sizeof(req) && !strchr(req, '\n') && now_ms() < deadline) {
        ssize_t nr = recv(fd, req + used, sizeof(req) - used - 1, MSG_DONTWAIT);
        if (nr > 0) { used += (size_t)nr; req[used] = 0; continue; }
        if (nr == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) break;
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        poll(&pfd, 1, 10);
    }
    if (!strchr(req, '\n')) {
        http_reply(fd, 400, "{\"ok\":false,\"error\":\"incomplete request line\"}\n");
        close(fd); return;
    }

    char method[8] = {0}, path[256] = {0};
    if (sscanf(req, "%7s %255s", method, path) != 2) {
        http_reply(fd, 400, "{\"ok\":false,\"error\":\"bad request\"}\n");
        close(fd);
        return;
    }
    char *query = strchr(path, '?');
    if (query) *query++ = 0;

    char body[32768];
    int code = 200;
    bool changed = false;

    if (!strcmp(method, "POST") && aa_radio_guarded() &&
        (!strcmp(path, "/mode") || !strcmp(path, "/wlan") ||
         !strcmp(path, "/import") || !strcmp(path, "/restart") || !strcmp(path, "/daemon/restart") ||
         !strncmp(path, "/ap/", 4) || !strncmp(path, "/client/", 8) ||
         !strncmp(path, "/carplay/", 9))) {
        set_msg("Restore Wireless AA test runtime before changing Wi-Fi mode");
        http_reply(fd, 409, "{\"ok\":false,\"error\":\"Restore Wireless AA test runtime before changing Wi-Fi mode\"}\n");
        close(fd);
        return;
    }

    if (!strcmp(method, "GET") && (!strcmp(path, "/status") || !strcmp(path, "/"))) {
        build_status(body, sizeof(body));
    } else if (!strcmp(method, "GET") && !strcmp(path, "/health")) {
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "GET") && !strcmp(path, "/hud-capture/status")) {
        char dir[512], dbuslog[640], taplog[640], dbuspid[640], tappid[640], usb[512];
        hud_dir(dir, sizeof(dir));
        snprintf(dbuslog, sizeof(dbuslog), "%s/cluster-bus.log", dir);
        snprintf(taplog, sizeof(taplog), "%s/micom-tap.log", dir);
        snprintf(dbuspid, sizeof(dbuspid), "%s/capture-dbus.pid", dir);
        snprintf(tappid, sizeof(tappid), "%s/capture-tap.pid", dir);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"running\":%s,\"tap_running\":%s,\"dbus_lines\":%ld,\"tap_lines\":%ld,\"usb_ready\":%s}\n",
                 hud_pidfile_running(dbuspid) ? "true" : "false",
                 hud_pidfile_running(tappid) ? "true" : "false",
                 hud_count_lines(dbuslog), hud_count_lines(taplog),
                 find_usb_dir(usb, sizeof(usb)) ? "true" : "false");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/hud-capture/start")) {
        bool already = false;
        if (hud_capture_start(&already)) {
            snprintf(body, sizeof(body), "{\"ok\":true,\"already\":%s}\n",
                     already ? "true" : "false");
        } else {
            code = 500;
            snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"capture tools missing in hudnav dir\"}\n");
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/hud-capture/stop")) {
        hud_capture_stop();
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/hud-capture/save")) {
        char saved[64];
        if (hud_capture_save(saved, sizeof(saved))) {
            snprintf(body, sizeof(body), "{\"ok\":true,\"saved_dir\":\"%s\"}\n", saved);
        } else {
            code = 404;
            snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"no USB stick found\"}\n");
        }
    } else if (!strcmp(method, "GET") && !strcmp(path, "/scan")) {
        char poll_value[8];
        if (query_get(query, "poll", poll_value, sizeof(poll_value))) {
            if (g_scan_gen != g_apply_gen)
                snprintf(body, sizeof(body), "{\"ok\":false,\"scanning\":false,\"error\":\"scan cancelled\"}\n");
            else if (read_file(SCAN_RESULT, body, sizeof(body)) <= 0)
                snprintf(body, sizeof(body), "{\"ok\":true,\"scanning\":%s,\"networks\":[]}\n",
                         (g_apply_pid || g_work_pending) ? "true" : "false");
        } else if (g_cfg.mode == MODE_CARPLAY || !g_observed_ms ||
                   now_ms() - g_observed_ms > 15000 || g_observed.gen != g_apply_gen ||
                   g_observed.ap.state != AP_ABSENT) {
            code = 409;
            snprintf(body, sizeof(body), "{\"ok\":false,\"scanning\":false,\"error\":\"Wait for confirmed AP absence before scanning\"}\n");
        } else {
            unlink(SCAN_RESULT);
            request_work(WORK_SCAN, false);
            g_scan_gen = g_apply_gen;
            code = 202;
            snprintf(body, sizeof(body), "{\"ok\":true,\"scanning\":true,\"networks\":[]}\n");
        }
    } else if (!strcmp(method, "GET") && !strcmp(path, "/install")) {
        /* Installer logs, not the daemon log: after a stick run the first question
         * is "where did it stop", and that answer is in the stage logs. */
        char src[32] = "";
        query_get(query, "source", src, sizeof(src));
        const char *log_path = "/rw_data/wifi/install.log";
        if (!strcmp(src, "battery")) log_path = "/rw_data/battery/install.log";
        else if (!strcmp(src, "tweaks")) log_path = "/rw_data/tweaks/install.log";
        else if (!strcmp(src, "root")) log_path = "/rw_data/combo/combo.log";
        else if (!strcmp(src, "stages")) log_path = "/rw_data/combo/stages.log";
        char log[16384] = "";
        if (read_tail(log_path, log, sizeof(log)) < 0)
            snprintf(log, sizeof(log), "(no %s install log at %s)",
                     src[0] ? src : "wifi", log_path);
        char esc[32768];
        json_escape(esc, sizeof(esc), log);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"source\":\"%s\",\"path\":\"%s\",\"log\":\"%s\"}\n",
                 src[0] ? src : "wifi", log_path, esc);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/logs")) {
        char src[64] = "";
        const char *log_path = LOG_PATH;
        if (query_get(query, "source", src, sizeof(src)) &&
            (!strcmp(src, "wpa") || !strcmp(src, "wpa_supplicant")))
            log_path = WPA_LOG;
        else if (!strcmp(src, "ssh"))
            log_path = APP_DIR "/ssh.log";
        char paging[8] = "";
        if (query_get(query, "page", paging, sizeof(paging)) && !strcmp(paging, "1")) {
            if (!strcmp(src, "wpp")) log_path = AA_WIP_LOG_DIR "/wpp.log";
            else if (!strcmp(src, "relay")) log_path = AA_WIP_LOG_DIR "/tcp-relay.log";
            char cursor[32], token[80] = "";
            off_t before = -1, after = -1;
            bool valid = true;
            if (query_get(query, "before", cursor, sizeof(cursor))) valid = log_offset(cursor, &before);
            if (query_get(query, "after", cursor, sizeof(cursor))) valid = log_offset(cursor, &after) && valid;
            query_get(query, "token", token, sizeof(token));
            log_page_t page;
            if (!valid || (before >= 0 && after >= 0)) {
                code = 400;
                snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"invalid log cursor\"}\n");
            } else {
                int rc = read_log_page(log_path, before, after, token, &page);
                if (rc != 0) {
                    code = rc > 0 ? 409 : 404;
                    snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"%s\"}\n",
                             rc > 0 ? "log changed" : "log unavailable");
                } else {
                    for (int i = 0; i < WIFI_NETS_MAX; i++) redact_secret(page.text, net_psk(i));
                    scrub_snapshot(page.text);
                    char esc[LOG_PAGE_BYTES * 6 + 1];
                    json_escape(esc, sizeof(esc), page.text);
                    snprintf(body, sizeof(body), "{\"ok\":true,\"start\":%lld,\"end\":%lld,"
                             "\"token\":\"%s\",\"log\":\"%s\"}\n",
                             (long long)page.start, (long long)page.end, page.token, esc);
                }
            }
            http_reply(fd, code, body);
            close(fd);
            return;
        }
        char log[16384] = "";
        int n = read_tail(log_path, log, sizeof(log));
        if (n < 0) {
            log[0] = 0;
            snprintf(body, sizeof(body),
                     "{\"ok\":false,\"error\":\"cannot read log\"}\n");
            code = 500;
        } else {
            char esc[32768];
            json_escape(esc, sizeof(esc), log);
            snprintf(body, sizeof(body), "{\"ok\":true,\"log\":\"%s\"}\n", esc);
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/import")) {
        /* Import only stores credentials; it must never activate a mode or
         * SSH by itself.  Activation stays an explicit user action. */
        bool ok = import_wifi();
        if (ok) {
            if (g_apply_pid || g_work_pending) apply_mode(false);
            else g_apply_gen++; /* invalidate old read-only probes */
        }
        char ssid_e[256], cps_e2[256], from_e[512];
        json_escape(ssid_e, sizeof(ssid_e), g_cfg.ssid);
        json_escape(cps_e2, sizeof(cps_e2), g_cfg.cp_ssid);
        json_escape(from_e, sizeof(from_e), g_cfg.imported_from);
        snprintf(body, sizeof(body),
                 "{\"ok\":%s,\"ssid\":\"%s\",\"carplay_ssid\":\"%s\",\"from\":\"%s\"}\n",
                 ok ? "true" : "false", ssid_e, cps_e2, from_e);
        if (!ok) code = 404;
    } else if (!strcmp(method, "POST") && !strcmp(path, "/ssh/import")) {
        bool ok = import_authorized_keys();
        if (ok && g_cfg.ssh_enabled) request_work(WORK_SSH, false);
        snprintf(body, sizeof(body), "{\"ok\":%s}\n", ok ? "true" : "false");
        if (!ok) code = 404;
    } else if (!strcmp(method, "POST") && !strcmp(path, "/mode")) {
        char v[64];
        if (!query_get(query, "value", v, sizeof(v)) ||
            (strcmp(v, "off") && strcmp(v, "client") && strcmp(v, "carplay"))) {
            code = 400; snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"invalid mode\"}\n");
        }
        else {
            if (!strcmp(v, "client")) g_cfg.mode = MODE_CLIENT;
            else if (!strcmp(v, "carplay")) {
                /* The mode alone no longer says which AP identity is wanted;
                 * the CarPlay entry point picks it explicitly. */
                g_cfg.mode = MODE_CARPLAY;
                g_cfg.aa_ap = false;
                g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
            }
            else g_cfg.mode = MODE_OFF;
            g_cfg.wlan_on = g_cfg.mode != MODE_OFF;
            apply_mode(false);
            snprintf(body, sizeof(body), "{\"ok\":true,\"mode\":\"%s\"}\n", mode_name());
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/wlan")) {
        char v[64];
        if (!query_get(query, "on", v, sizeof(v))) { code = 400; snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"missing on\"}\n"); }
        else {
            g_cfg.wlan_on = atoi(v) != 0;
            if (g_cfg.wlan_on && g_cfg.mode == MODE_OFF) g_cfg.mode = MODE_CLIENT;
            apply_mode(false);
            snprintf(body, sizeof(body), "{\"ok\":true,\"wlan_on\":%s}\n",
                     g_cfg.wlan_on ? "true" : "false");
        }
    } else if (!strcmp(method, "GET") && !strcmp(path, "/aa/check")) {
        /* Android Auto readiness, measured rather than assumed.  Wireless AA
         * needs a 5 GHz AP with DHCP (we can do that) AND a Bluetooth RFCOMM
         * bootstrap (this unit has no BlueZ: only the vendor vbtd runs), so the
         * verdict says which half is missing instead of guessing. */
        ap_probe_t ap;
        ap_probe(&ap);
        char ap_ssid[96];
        int tether = tethering_state(ap_ssid, sizeof(ap_ssid));
        bool bluezd = sh("command -v bluetoothd >/dev/null 2>&1") == 0;
        /* The vendor wrapper's executable basename follows the shipped ABI:
         * current units run vbtd-51 (and older images vbtd-63), not the
         * unversioned "vbtd" name. pidof only matches the exact comm, so the
         * old test reported Bluetooth missing while the vendor BT stack was
         * live and the shim had already registered SDP/RFCOMM. */
        bool vbtd = sh("pidof vbtd >/dev/null 2>&1 || "
                       "pidof vbtd-51 >/dev/null 2>&1 || "
                       "pidof vbtd-63 >/dev/null 2>&1") == 0;
        /* Readiness must not require the ConnMan tether property: the product AP
         * is our own static wpa_supplicant + DHCP, where the vendor tether field
         * stays -1.  Demanding tether==1 made /aa/check answer "5 GHz AP not up"
         * for a perfectly beaconing static AP (2026-11-30 car dump: ap_state=3,
         * ap_tether_field=-1). */
        bool ap_ready = ap.state == AP_READY &&
                        (g_cfg.ap_method == AP_METHOD_STATIC || tether == 1);
        /* BlueZ is not the gate: the vendor vbtd exports the SDP/RFCOMM entry
         * points AA needs (docs/18 §5c).  The AA package measures that once at
         * install time with a real ELF .dynsym walk (exported vs imported) and
         * leaves /rw_data/aa/bt_api.json; reading it is correct where a byte scan
         * is not, because an imported symbol name also lives in .dynstr.  No ELF
         * parsing in the HTTP handler, no nm on the unit. */
        /* The probe writes shell-style key=value ("sdp_api=true rfcomm_api=true"),
         * not JSON.  The first version only matched the JSON spelling, so a
         * perfectly good measurement came back as "no vendor API": on the car
         * (2026-11-25) bt_api.json said sdp_api=true while /aa/check said false,
         * and the AA tab painted "BT missing".  Accept both spellings.
         *
         * Read it every time: the cache (-1 sentinel) went blind after a
         * re-measure, because the probe rewrites the file at every install while
         * the daemon keeps running. */
        bool sdp_api = false, rfcomm_api = false, bt_measured = false;
        aa_bt_api(&sdp_api, &rfcomm_api, &bt_measured);
        if (!bt_measured)
            log_msg("aa/check: /rw_data/aa/bt_api.json missing - vendor SDP/RFCOMM API unmeasured (the AA probe writes it at install time)");
        /* Verdict vocabulary, docs/22 §5c: BlueZ is not the gate, a working BT
         * path is.  "possible" means both halves are there; the vendor-only case
         * is named on its own so the page can say "shim route" instead of warning. */
        const char *verdict;
        const char *verdict_reason;
        if (!ap_ready) {
            verdict = "aa-wireless-needs-ap";
            verdict_reason = "the 5 GHz access point is not up";
        } else if (bluezd || (vbtd && sdp_api && rfcomm_api)) {
            verdict = "aa-wireless-possible";
            verdict_reason = bluezd ? "AP ready, BlueZ present"
                                    : "AP ready, vendor vbtd exports SDP/RFCOMM (shim route)";
        } else if (!vbtd) {
            verdict = "aa-wireless-bt-missing";
            verdict_reason = "AP ready, no Bluetooth stack running";
        } else {
            verdict = "aa-wireless-bt-vendor-api";
            verdict_reason = bt_measured ? "AP ready, vbtd runs but the SDP/RFCOMM exports were not found"
                                         : "AP ready, vendor SDP/RFCOMM API unmeasured";
        }
        char ssid_e[192], ip_e[128], cp_e[192];
        json_escape(ssid_e, sizeof(ssid_e), ap_ssid[0] ? ap_ssid : g_cfg.cp_ssid);
        json_escape(ip_e, sizeof(ip_e), ap.ip);
        json_escape(cp_e, sizeof(cp_e), g_cfg.cp_ssid);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"ap\":{\"state\":%d,\"ready\":%s,\"ssid\":\"%s\",",
                 (int)ap.state, ap_ready ? "true" : "false", ssid_e);
        size_t used = strlen(body);
        snprintf(body + used, sizeof(body) - used,
                 "\"ip\":\"%s\",\"band\":%d,\"channel\":%d},\"bt\":{\"bluez\":%s,",
                 ip_e, g_cfg.cp_band, g_cfg.cp_channel, bluezd ? "true" : "false");
        used = strlen(body);
        snprintf(body + used, sizeof(body) - used,
                 "\"vbtd\":%s,\"sdp_api\":%s,\"rfcomm_api\":%s,\"measured\":%s},"
                 "\"configured_ssid\":\"%s\",\"verdict\":\"%s\",\"reason\":\"%s\"}\n",
                 vbtd ? "true" : "false", sdp_api ? "true" : "false",
                 rfcomm_api ? "true" : "false", bt_measured ? "true" : "false",
                 cp_e, verdict, verdict_reason);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/projection/diagnostics")) {
        char source[16];
        query_get(query, "source", source, sizeof(source));
        code = projection_diagnostics(source, body, sizeof(body));
    } else if (!strcmp(method, "POST") && !strcmp(path, "/projection/open")) {
        /* AppLauncher::launch only spawns AppProjection; it does not perform
         * the native AppHomeScreen/ApplicationManager foreground transition.
         * The projection QML button emits EVT_MAIN_LIST_ITEMCLICKED for the stock
         * Phone Projection item (SetupDB item_ID 502), which is the real path. */
        log_msg("projection/open rejected: use native AppHomeScreen item event");
        code = 409;
        snprintf(body, sizeof(body),
                 "{\"ok\":false,\"error\":\"Use the native Phone Projection item event\"}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/client/pair")) {
        /* Manual join from the on-screen keyboard: the same validation the
         * import path applies, so a typo cannot store a key that can never
         * associate.  The passphrase is never logged and never echoed back. */
        char ssid[64] = "", psk[128] = "";
        bool ok = query_get(query, "ssid", ssid, sizeof(ssid));
        query_get(query, "psk", psk, sizeof(psk));
        size_t slen = strlen(ssid), plen = strlen(psk);
        bool hexkey = plen == 64 && strspn(psk, "0123456789abcdefABCDEF") == 64;
        if (!ok || slen < 1 || slen > 32) {
            code = 400;
            snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"SSID must be 1-32 bytes\"}\n");
        } else if (plen && !hexkey && (plen < 8 || plen > 63)) {
            code = 400;
            snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"key must be 8-63 characters or 64 hex\"}\n");
        } else {
            int slot = -1;
            for (int i = 0; i < WIFI_NETS_MAX; i++)
                if (net_ssid(i)[0] && !strcmp(net_ssid(i), ssid)) { slot = i; break; }
            if (slot < 0)
                for (int i = 0; i < WIFI_NETS_MAX; i++)
                    if (!net_ssid(i)[0]) { slot = i; break; }
            if (slot < 0) {
                code = 409;
                snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"network list is full; remove one first\"}\n");
            } else {
                set_net_ssid(slot, ssid);
                set_net_psk(slot, psk);
                g_cfg.net_count = net_total();
                if (slot == 0) { str_copy(g_cfg.ssid, sizeof(g_cfg.ssid), ssid);
                                 str_copy(g_cfg.psk, sizeof(g_cfg.psk), psk); }
                if (!config_save()) {
                    code = 500;
                    snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"cannot persist\"}\n");
                } else {
                    /* Our supplicant config carries these in AP mode; the client
                     * owner is ConnMan, which reads the credential from the agent
                     * flow, so nothing secret goes into a file here. */
                    g_cfg.mode = MODE_CLIENT;
                    g_cfg.wlan_on = true;
                    apply_mode(false);
                    log_msg("client: manual join requested for ssid slot %d (key %s)",
                            slot, plen ? "set" : "open");
                    snprintf(body, sizeof(body),
                             "{\"ok\":true,\"slot\":%d,\"ssid\":\"%s\",\"key_set\":%s}\n",
                            slot, ssid, plen ? "true" : "false");
                }
            }
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/ap/start")) {
        /* Neutral access point, not tied to CarPlay: Android Auto's wireless path
         * needs exactly this (5 GHz AP + DHCP) and its bootstrap brings its own
         * credentials, so the AP must be testable without the CarPlay label. */
        char ssid[64] = "", psk[128] = "", ch[16] = "";
        if (query_get(query, "channel", ch, sizeof(ch)) && ch[0]) {
            int want_ch = atoi(ch);
            if (!valid_wifi_channel(want_ch)) {
                code = 400;
                snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"invalid channel (valid: 1-13, 149, 153, 157, 161, 165)\"}\n");
                goto ap_start_done2;
            }
        }
        if (query_get(query, "ssid", ssid, sizeof(ssid)) && strlen(ssid) >= 1 &&
            strlen(ssid) <= 32)
            str_copy(g_cfg.cp_ssid, sizeof(g_cfg.cp_ssid), ssid);
        if (query_get(query, "psk", psk, sizeof(psk)) && psk[0]) {
            bool hexkey = strlen(psk) == 64 && strspn(psk, "0123456789abcdefABCDEF") == 64;
            if (!hexkey && (strlen(psk) < 8 || strlen(psk) > 63)) {
                code = 400;
                snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"key must be 8-63 characters or 64 hex\"}\n");
                goto ap_start_done2;
            }
            str_copy(g_cfg.cp_psk, sizeof(g_cfg.cp_psk), psk);
        }
        if (query_get(query, "channel", ch, sizeof(ch)) && atoi(ch) > 0) {
            g_cfg.cp_channel = atoi(ch);
            g_cfg.cp_band = g_cfg.cp_channel >= 32 ? 2 : 1;
        }
        /* aa=1 is the legacy way of asking for Android Auto; the explicit
         * purpose below supersedes it. */
          {
              char aa[8] = "";
            if (query_get(query, "aa", aa, sizeof(aa))) {
                g_cfg.aa_ap = atoi(aa) != 0;
                if (g_cfg.aa_ap) g_cfg.ap_purpose = AP_PURPOSE_AA;
            }
        }
        /* method=static|tether, purpose=carplay|aa|plain|ssh.  The purpose is
         * the whole AP contract: identity, band policy, services and what the
         * watchdog must see.  "ssh" is accepted as the legacy CarPlay alias. */
        {
            char method_buf[16] = "", purpose[16] = "";
            if (query_get(query, "method", method_buf, sizeof(method_buf)))
                g_cfg.ap_method = !strcmp(method_buf, "tether") ? AP_METHOD_TETHER : AP_METHOD_STATIC;
            if (query_get(query, "purpose", purpose, sizeof(purpose))) {
                if (!strcmp(purpose, "aa"))            g_cfg.ap_purpose = AP_PURPOSE_AA;
                else if (!strcmp(purpose, "carplay"))  g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
                else if (!strcmp(purpose, "plain"))    g_cfg.ap_purpose = AP_PURPOSE_SSH;
                else if (!strcmp(purpose, "ssh"))      g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
                g_cfg.aa_ap = g_cfg.ap_purpose == AP_PURPOSE_AA;
            }
        }
        normalize_band_channel();
        if (!config_save()) {
            code = 500;
            snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"cannot persist AP profile\"}\n");
            goto ap_start_done2;
        }
        g_cfg.mode = MODE_CARPLAY;
        g_cfg.wlan_on = true;
        apply_mode(false);
        {
            char ssid_e[256];
            json_escape(ssid_e, sizeof(ssid_e), g_cfg.cp_ssid);
            snprintf(body, sizeof(body),
                     "{\"ok\":true,\"ssid\":\"%s\",\"band\":%d,\"channel\":%d,\"key_set\":%s,"
                     "\"method\":\"%s\",\"purpose\":\"%s\"}\n",
                     ssid_e, g_cfg.cp_band, g_cfg.cp_channel, g_cfg.cp_psk[0] ? "true" : "false",
                     g_cfg.ap_method == AP_METHOD_TETHER ? "tether" : "static",
                     ap_role_name(ap_role()));
        }
        log_msg("access point requested: ssid=%s band=%d channel=%d method=%s purpose=%s",
                g_cfg.cp_ssid, g_cfg.cp_band, g_cfg.cp_channel,
                g_cfg.ap_method == AP_METHOD_TETHER ? "tether" : "static",
                ap_role_name(ap_role()));
      ap_start_done2: ;
    } else if (!strcmp(method, "POST") && !strcmp(path, "/restart")) {
        /* One-button "reconnect now".  The WLAN switch reaches the same state in two
         * steps, and a station that comes back as "managed but never associates"
         * (wpa_state=SCANNING for ever, 2026-11-25 after an AP test) only recovers
         * when the interface is torn down and rebuilt - which is why the mode had to
         * be flipped by hand in the car.  This does exactly that, in one call. */
        g_cfg.wlan_on = true;
        if (g_cfg.mode == MODE_OFF) g_cfg.mode = MODE_CLIENT;
        config_save();
        ssh_stop();
        stop_all();
        stop_wpa_supplicant();
        iface_down();
        iface_up();
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true,\"mode\":\"%s\"}\n", mode_name());
    } else if (!strcmp(method, "POST") && !strcmp(path, "/daemon/restart")) {
        /* The UI needs a process-level recovery distinct from /restart, which only
         * rebuilds wlan0. Reply first; the main loop exits after http_handle returns,
         * and wifi-daemon.service has Restart=always. */
        g_daemon_restart_requested = true;
        log_msg("daemon restart requested over HTTP; exiting for systemd Restart=always");
        snprintf(body, sizeof(body), "{\"ok\":true,\"queued\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/client/connect")) {
        g_cfg.mode = MODE_CLIENT;
        g_cfg.wlan_on = true;
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/client/disconnect")) {
        g_cfg.mode = MODE_OFF;
        g_cfg.wlan_on = false;
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/ap/stop")) {
        /* Symmetric with /ap/start, which forces MODE_CARPLAY.  Without it a
         * stopped AP left the unit in carplay with no AP at all: /ap/stop simply
         * did not exist (404), so every AP test stranded the box until the mode
         * was flipped by hand in the UI (measured 2026-11-25, twice).  Stopping
         * the AP means "go back to being a station". */
        g_cfg.aa_ap = false;
        g_cfg.mode = MODE_CLIENT;
        g_cfg.wlan_on = true;
        config_save();
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true,\"mode\":\"%s\"}\n", mode_name());
    } else if (!strcmp(method, "POST") && !strcmp(path, "/carplay/start")) {
        /* Starting "CarPlay" is an explicit role choice, not just a mode: a
         * previous plain or AA role must not survive the button press. */
        g_cfg.mode = MODE_CARPLAY;
        g_cfg.aa_ap = false;
        g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
        g_cfg.wlan_on = true;
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/carplay/stop")) {
        g_cfg.mode = MODE_OFF;
        g_cfg.wlan_on = false;
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/carplay/restart")) {
        g_cfg.mode = MODE_CARPLAY;
        g_cfg.ap_purpose = AP_PURPOSE_CARPLAY;
        g_cfg.wlan_on = true;
        g_ap_restart_requested = true;
        apply_mode(false);
        snprintf(body, sizeof(body), "{\"ok\":true}\n");
    } else if (!strcmp(method, "POST") &&
               (!strcmp(path, "/bt/pair") || !strcmp(path, "/aa/pair"))) {
        /* WLAN-neutral pairing window: only Bluetooth discoverable/pairable are
         * enabled, the AP/client role is left exactly as it is.  This is what a
         * wireless-AA bootstrap needs (the phone must find and pair the unit
         * first), and it does not disturb a running client join. */
        bool busy = g_apply_pid > 0 || g_work_pending;
        request_work(WORK_PAIR_START, false);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"queued\":%s,\"discoverable\":%s,\"pairable\":%s,"
                 "\"message\":\"opening the Bluetooth pairing window (WLAN untouched)\"}\n",
                 busy ? "true" : "true",
                 g_bt_discoverable ? "true" : "false",
                 g_bt_pairable ? "true" : "false");
    } else if (!strcmp(method, "POST") &&
               (!strcmp(path, "/bt/pair/stop") || !strcmp(path, "/aa/pair/stop"))) {
        g_pairing_stop_requested = true;
        g_pair_stop_confirmed = false;
        request_work(WORK_PAIR_STOP, false);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"discoverable\":%s,\"pairable\":%s}\n",
                 g_bt_discoverable ? "true" : "false",
                 g_bt_pairable ? "true" : "false");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/carplay/pair")) {
        g_cfg.mode = MODE_CARPLAY;
        g_cfg.wlan_on = true;
        g_pairing_stop_requested = false;
        apply_mode(true);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"applying\":true,"
                 "\"message\":\"starting CarPlay pairing\"}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/carplay/pair/stop")) {
        /* A running pair apply could re-enable pairing after this point;
         * cancel it so the stop is authoritative. */
        g_pairing_stop_requested = true;
        g_pair_stop_confirmed = false;
        request_work((g_apply_pid || g_work_pending) ? WORK_MODE : WORK_PAIR_STOP, false);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"discoverable\":%s,\"pairable\":%s}\n",
                 g_bt_discoverable ? "true" : "false",
                 g_bt_pairable ? "true" : "false");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/logs/dump")) {
        request_work(WORK_DUMP, false);
        code = 202;
        snprintf(body, sizeof(body), "{\"ok\":true,\"queued\":true}\n");
    } else if (!strcmp(method, "POST") && !strcmp(path, "/ssh")) {
        char en[64], port[64];
        bool has_en = query_get(query, "enabled", en, sizeof(en));
        bool has_port = query_get(query, "port", port, sizeof(port));
        if (has_port) {
            int p = atoi(port);
            if (p > 0 && p < 65536) g_cfg.ssh_port = p;
        }
        if (has_en) g_cfg.ssh_enabled = atoi(en) != 0;
        request_work(WORK_SSH, false);
        snprintf(body, sizeof(body),
                 "{\"ok\":true,\"enabled\":%s,\"port\":%d}\n",
                 g_cfg.ssh_enabled ? "true" : "false", g_cfg.ssh_port);
    } else {
        code = 404;
        snprintf(body, sizeof(body), "{\"ok\":false,\"error\":\"not found\"}\n");
    }

    (void)changed;
    http_reply(fd, code, body);
    close(fd);
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static void usage(const char *argv0)
{
    fprintf(stderr,
            "usage: %s [--port 8090] [--status-file PATH]\n"
            "       %s --status|--mode off|client|carplay|--import|--ssh on|off\n"
            "       %s --ensure-user|--choose-port PORT\n"
            "       %s --dump-logs\n"
            "       %s --dhcpd   (the AP's DHCP server; the daemon forks it)\n",
            argv0, argv0, argv0, argv0, argv0);
}

int main(int argc, char **argv)
{
    umask(0077);
    int port = DEFAULT_HTTP_PORT;
    const char *one_shot = NULL;
    const char *one_mode = NULL;
    const char *one_ssh = NULL;
    const char *one_file = NULL;
    const char *one_port = NULL;
    bool dhcpd_mode = false;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dhcpd")) dhcpd_mode = true;
        else if (!strcmp(argv[i], "--port") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--status-file") && i + 1 < argc) g_status_path = argv[++i];
        else if (!strcmp(argv[i], "--status")) one_shot = "status";
        else if (!strcmp(argv[i], "--mode") && i + 1 < argc) { one_shot = "mode"; one_mode = argv[++i]; }
        else if (!strcmp(argv[i], "--import")) one_shot = "import";
        else if (!strcmp(argv[i], "--import-file") && i + 1 < argc) { one_shot = "import-file"; one_file = argv[++i]; }
        else if (!strcmp(argv[i], "--ssh") && i + 1 < argc) { one_shot = "ssh"; one_ssh = argv[++i]; }
        else if (!strcmp(argv[i], "--ensure-user")) one_shot = "ensure-user";
        else if (!strcmp(argv[i], "--choose-port") && i + 1 < argc) { one_shot = "choose-port"; one_port = argv[++i]; }
        else if (!strcmp(argv[i], "--dump-logs")) one_shot = "dump-logs";
        else if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { usage(argv[0]); return 0; }
    }

    /* DHCP-server mode, same argv/exit contract as Wifi1b's --dhcpd: the AP's
     * server is a forked child of this binary, not a second program. */
    if (dhcpd_mode) {
        mkdir(APP_DIR, 0755);
        return apd_dhcpd_run(&g_apd_ops) ? 0 : 1;
    }

    /* One-shot CLI mode: no side effects, no daemon state, stderr logging.
     * Pure queries (--status, --choose-port) must not create directories,
     * delete state, ensure users or save config. */
    g_log_stderr = one_shot != NULL;
    bool pure_query = one_shot && (!strcmp(one_shot, "status") ||
                                   !strcmp(one_shot, "choose-port") ||
                                   !strcmp(one_shot, "dump-logs"));
    g_pure_query = pure_query;
    if (!pure_query) {
        mkdir(APP_DIR, 0755);
        mkdir(APP_DIR "/bin", 0755);
        mkdir(SSH_DIR, 0700);
        unlink(BT_STATE);
    }
    config_load();
    /* Shared wlan0 contract: our peer is Wifi1b. Must run before any worker. */
    radio_configure("wifi1b_daemon", "/rw_data/wifi1b/status.json");
    int instance_fd = -1;
    if (!one_shot) {
        instance_fd = radio_instance_lock(APP_DIR "/daemon.lock");
        if (instance_fd < 0) { fprintf(stderr, "WiFi daemon already running or lock unavailable\n"); return 1; }
    }
    if (g_config_migrated && !pure_query)
        config_save();
    if (!pure_query) {
        if (!one_shot || !strcmp(one_shot, "ensure-user")) ensure_car_user();
        if (!g_cfg.cp_ssid[0])
            str_copy(g_cfg.cp_ssid, sizeof(g_cfg.cp_ssid), "IONIQ5-CarPlay");
        if (!g_cfg.cp_psk[0]) {
            random_psk(g_cfg.cp_psk, sizeof(g_cfg.cp_psk));
            config_save();
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    if (one_shot) {
        if (!strcmp(one_shot, "status")) {
            g_probe_child = true;
            collect_observation(&g_observed);
            g_observed_ms = now_ms();
            char buf[8192];
            build_status(buf, sizeof(buf));
            fputs(buf, stdout);
            return 0;
        }
        if (!strcmp(one_shot, "import")) {
            bool ok = import_wifi();
            char ssid_e[256];
            json_escape(ssid_e, sizeof(ssid_e), g_cfg.ssid);
            printf("{\"ok\":%s,\"ssid\":\"%s\"}\n", ok ? "true" : "false", ssid_e);
            return ok ? 0 : 1;
        }
        if (!strcmp(one_shot, "import-file") && one_file) {
            bool ok = import_wifi_path(one_file);
            char ssid_e[256], cps_e[256];
            json_escape(ssid_e, sizeof(ssid_e), g_cfg.ssid);
            json_escape(cps_e, sizeof(cps_e), g_cfg.cp_ssid);
            printf("{\"ok\":%s,\"ssid\":\"%s\",\"carplay_ssid\":\"%s\"}\n",
                   ok ? "true" : "false", ssid_e, cps_e);
            return ok ? 0 : 1;
        }
        if (!strcmp(one_shot, "mode") && one_mode) {
            if (!strcmp(one_mode, "client")) g_cfg.mode = MODE_CLIENT;
            else if (!strcmp(one_mode, "carplay")) g_cfg.mode = MODE_CARPLAY;
            else g_cfg.mode = MODE_OFF;
            g_cfg.wlan_on = g_cfg.mode != MODE_OFF;
            config_save();
            bool ok = apply_mode_work(false);
            collect_observation(&g_observed);
            g_observed_ms = now_ms();
            char buf[8192];
            build_status(buf, sizeof(buf));
            fputs(buf, stdout);
            return ok ? 0 : 1;
        }
        if (!strcmp(one_shot, "ssh") && one_ssh) {
            if (radio_begin("wifi_daemon", g_cfg.wlan_on && g_cfg.mode != MODE_OFF) != 1) return 1;
            g_cfg.ssh_enabled = !strcmp(one_ssh, "on");
            ssh_stop();
            if (g_cfg.ssh_enabled) ssh_start();
            config_save();
            return 0;
        }
        if (!strcmp(one_shot, "ensure-user")) {
            bool ok = ensure_car_user();
            printf("{\"ok\":%s}\n", ok ? "true" : "false");
            return ok ? 0 : 1;
        }
        if (!strcmp(one_shot, "choose-port") && one_port) {
            int chosen = choose_ssh_port(atoi(one_port));
            printf("{\"ok\":%s,\"port\":%d}\n",
                   chosen ? "true" : "false", chosen);
            return chosen ? 0 : 1;
        }
        if (!strcmp(one_shot, "dump-logs")) {
            /* A dump taken in the middle of an apply answers nothing: the 2026-11-26
             * 11:24 bundle showed an associated link (ssid + signal) and an empty ip,
             * because the DHCP step had not run yet, so the one question the bundle
             * was collected for stayed open.  Wait for the live daemon's apply to
             * finish (its own status file says so), bounded, then collect. */
            for (int i = 0; i < 120; i++) {          /* up to 60 s */
                char st[8192];
                if (read_file(g_status_path, st, sizeof(st)) <= 0) break;
                if (!strstr(st, "\"applying\":true")) break;
                usleep(500000);
            }
            bool ok = dump_logs_to_usb(true);
            printf("{\"ok\":%s,\"message\":\"%s\"}\n",
                   ok ? "true" : "false", g_last_msg);
            return ok ? 0 : 1;
        }
        usage(argv[0]);
        return 2;
    }

    /* 127.0.0.1 must exist for the local HTTP API.  Normal boots have lo
     * up long before this daemon starts, but an early start or a minimal
     * environment can race it; without this the daemon died instantly with
     * "Cannot assign requested address" (observed in the firmware VM). */
    sh("ip link set lo up 2>/dev/null");
    sh("ifconfig lo up 2>/dev/null");

    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = htons((uint16_t)port);
    int bound = -1;
    for (int i = 0; i < 60; i++) {
        if (bind(srv, (struct sockaddr *)&sa, sizeof(sa)) == 0) {
            bound = 0;
            break;
        }
        if (i == 0)
            log_msg("bind(http) failed (%s); bringing up lo and retrying",
                    strerror(errno));
        sh("ip link set lo up 2>/dev/null");
        sh("ifconfig lo up 2>/dev/null");
        usleep(500000);
    }
    if (bound != 0) {
        perror("bind(http)");
        close(srv);
        return 1;
    }
    if (listen(srv, 8) < 0) {
        perror("listen");
        close(srv);
        return 1;
    }
    /* popen() children (connmanctl, wpa_cli, systemctl) must not inherit the
     * listening socket: a hung child would otherwise keep the HTTP port
     * bound and prevent a daemon restart. */
    fcntl(srv, F_SETFD, FD_CLOEXEC);

    g_start_ms = now_ms();
    /* Monotonic instance id: a daemon restart within the same boot always
     * gets a new value, even if the wall clock has not been set yet. */
    g_home_epoch = (long)g_start_ms;
    home_state_write();
    log_msg("wifi_daemon started: mode=%s wlan_on=%d http=127.0.0.1:%d",
            mode_name(), g_cfg.wlan_on ? 1 : 0, port);
    if (firewall_offline())
        log_msg("firewall: offline mode is set - AP clients get no DHCP and SSH 2222 is unreachable until 'iptables-manager.sh offline 0' (flag: /rw_data/firewall/firewall_mode)");

    /* Bring up the configured mode at service start. */
    if (g_cfg.wlan_on && g_cfg.mode != MODE_OFF) {
        apply_mode(false);
    } else apply_mode(false);

    while (!g_stop) {
        struct pollfd pfd = {.fd = srv, .events = POLLIN};
        int pr = poll(&pfd, 1, 500);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            int c = accept(srv, NULL, NULL);
            if (c >= 0) {
                fcntl(c, F_SETFD, FD_CLOEXEC);
                struct timeval tv = {.tv_sec = 0, .tv_usec = 200000};
                setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
                setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
                http_handle(c);
                  if (g_daemon_restart_requested) {
                      g_stop = 1;
                      break;
                }
            }
        }
        apply_reap();
        home_monitor_tick();
        probe_tick();
        watchdog();
        int64_t now = now_ms();
        if (now - g_last_status_ms > 2000) {
            write_status();
            g_last_status_ms = now;
        }
    }

    /* Coordinated shutdown: cancel any in-flight apply and undo the network
     * state we own (tether, firewall rules, supplicant, SSH) so stopping the
     * daemon does not leave ConnMan tethering or iptables rules behind. */
    apply_cancel();
    g_work_pending = false; g_dump_requested = false;
    int64_t until = now_ms() + 1500;
    while (g_apply_pid > 0 && now_ms() < until) {
        apply_reap();
        usleep(20000);
    }
    if (g_probe_pid > 0) {
        kill(-g_probe_pid, SIGKILL); kill(g_probe_pid, SIGKILL);
        waitpid(g_probe_pid, NULL, WNOHANG);
    }
    /* Cleanup is unconditional: configured Off is not proof an interrupted
     * previous apply removed its firewall/AP/SSH state. Keep it bounded and
     * outside the parent, including on SIGTERM when g_stop is already set. */
    pid_t cleanup = fork();
    if (cleanup == 0) {
        setpgid(0, 0); g_in_child = true; g_stop = 0;
        close_child_fds(-1);
        g_cfg.wlan_on = false; g_cfg.mode = MODE_OFF;
        apply_mode_work(false);
        _exit(0);
    }
    if (cleanup > 0) {
        setpgid(cleanup, cleanup);
        until = now_ms() + 18000;
        while (waitpid(cleanup, NULL, WNOHANG) == 0 && now_ms() < until) usleep(20000);
        kill(-cleanup, SIGKILL); kill(cleanup, SIGKILL);
        waitpid(cleanup, NULL, WNOHANG);
    }
    home_monitor_cleanup();
    close(srv);
    log_msg("wifi_daemon stopped");
    return 0;
}
