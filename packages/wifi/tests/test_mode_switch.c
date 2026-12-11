/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Host-only regression: an explicit AP choice must interrupt a stalled client
 * association and start the successor mode worker without touching real WiFi.
 */
#ifndef WIFI_TEST
#define WIFI_TEST
#endif
#define main wifi_daemon_embedded_main
#include "../src/wifi_daemon.c"
#undef main

static int fake_command(char *out, size_t out_size, const char *command)
{
    (void)command;
    if (out != NULL && out_size != 0u)
        out[0] = '\0';
    return 0;
}

static bool fake_mode_work(work_t kind, bool pair)
{
    (void)pair;
    if (kind != WORK_MODE)
        return false;
    if (g_cfg.mode == MODE_CLIENT) {
        while (!g_stop)
            usleep(10000);
        (void)write_file_atomic(APP_DIR "/test-client-cancelled", "cancelled\n", 0600);
        return false;
    }
    if (g_cfg.mode == MODE_CARPLAY) {
        (void)write_file_atomic(APP_DIR "/test-ap-started", "started\n", 0600);
        set_msg("test AP worker completed");
        return true;
    }
    return true;
}

static bool drain_workers(void)
{
    for (int i = 0; i < 500; i++) {
        apply_reap();
        if (g_apply_pid == 0 && !g_work_pending)
            return true;
        usleep(10000);
    }
    if (g_apply_pid > 0)
        apply_cancel();
    for (int i = 0; i < 100; i++) {
        apply_reap();
        if (g_apply_pid == 0 && !g_work_pending)
            break;
        usleep(10000);
    }
    return false;
}

int main(void)
{
    (void)mkdir(APP_DIR, 0755);
    g_status_path = APP_DIR "/status.json";
    g_log_stderr = false;
    g_stop = 0;
    g_apply_pid = 0;
    g_apply_mode = MODE_OFF;
    g_work_pending = false;
    g_apply_cancelled = false;
    g_dump_requested = false;
    g_apply_failed = false;
    g_network_failed = false;
    g_apply_gen = 0;
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    config_defaults();
    g_cfg.wlan_on = true;
    g_cfg.mode = MODE_CLIENT;
    g_cfg.ssh_enabled = false;
    test_command = fake_command;
    test_work = fake_mode_work;

    apply_mode(false);
    if (g_apply_pid <= 0 || g_apply_mode != MODE_CLIENT) {
        (void)fprintf(stderr, "FAIL client worker did not start\n");
        return 1;
    }
    usleep(30000);
    g_cfg.wlan_on = true;
    g_cfg.mode = MODE_CARPLAY;
    g_cfg.aa_ap = true;
    g_cfg.ap_purpose = AP_PURPOSE_AA;
    apply_mode(false);
    bool preempted = g_apply_cancelled && g_work_pending;
    bool drained = drain_workers();
    bool client_cancelled = file_exists(APP_DIR "/test-client-cancelled");
    bool ap_started = file_exists(APP_DIR "/test-ap-started");
    if (!preempted || !drained || !client_cancelled || !ap_started ||
        g_cfg.mode != MODE_CARPLAY || g_apply_mode != MODE_CARPLAY ||
        g_apply_failed || g_work_pending) {
        (void)fprintf(stderr,
                      "FAIL preempt=%d drained=%d client=%d ap=%d mode=%d active=%d applying=%d\n",
                      preempted, drained, client_cancelled, ap_started, (int)g_cfg.mode,
                      (int)g_apply_mode, g_apply_pid > 0 || g_work_pending);
        return 1;
    }
    (void)puts("wifi mode switch: client join preempted; AP worker completed");
    return 0;
}
