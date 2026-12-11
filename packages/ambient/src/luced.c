// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later); see the original comment below.
/*
 * luced — luce v0.2: Hyundai IONIQ 6 Gen5W_L Reactive Ambient Light Daemon
 *
 * Verified live inputs:
 *   1. Vehicle Speed: System D-Bus NotifySpeedValueEvent (0x8393) + can0 0x1AB / 0x0681AA01 (*0.5 km/h)
 *   2. Real-time Audio PCM: Lock-free 4-slot SHM ring (/dev/shm/ambient_pcm_ring) from ALSA extplug tap
 *   3. EV Battery SoC & AC/DC Charging:
 *        - SoC%: 0x2FC / 0x0BC2FA02 (B7 * 0.5%), fallback 0x237 / 0x08C23502 (B2 * 0.5%)
 *        - IONIQ 6 VCMS Charging: 0x30B / 0x0C030A01 (VCMS_Rdy, DC/ACChargingStat),
 *          0x30D / 0x0C030A03 (VCMS_ChgAlarm_Stat/Subcode), fallback 0x326 & 0x25C
 *        - Charging kW: 0x3B7 / 0x0EC3B502 (OBC AC *0.1 kW), 0x30C / 0x30E (DC kW)
 *   4. Live Regen / Acceleration (kW):
 *        - MG1 0x253 / 0x09425003 + MG2 0x2D8 / 0x0B42D503 (10-bit signed LE, -512..+510 kW)
 *   5. Safety & Body Signals:
 *        - Blind-Spot (BCW/RCCW/RCCA/SEA): 0x1BB/0x06C1BA01, 0x1E6/0x0781E501, 0x1E7/0x0781E502
 *        - Doors / Trunk / Hood: can0 0x411 & 0x414 + System D-Bus 0x834B & 0x8390(0x11)
 *        - Hazard Switch: optional passive can1 0x413 (ICU_04_200ms_high B3[3:2])
 *   6. Passive BCM Feedback: can0 0x455 (Upper RGB + Brightness) & 0x3FD (Lower RGB + Dual)
 *
 * Output:
 *   Sanctioned AppSetup QML modelUsm bridge polling http://127.0.0.1:8790/cmd.
 *   Native AppSetup setters emit CAN 0x4AD / 0x05F + mandatory 120ms idle reset.
 *   Zero access-control bypass, zero binary spoofing, strict BCM EEPROM wear guard.
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifdef __linux__
#include <linux/can.h>
#include <linux/can/raw.h>
#endif

#ifndef NO_DBUS
#include "dbus_min.h"
#endif

#include "ambient_shm.h"
#include "palette.h"

#define DEFAULT_PORT            8790
#define TICK_MS                 25      /* 40 Hz DSP + CAN + HTTP loop */
#define AUDIO_ACTIVE_HOLD_MS    2500
#define ALERT_FAST_COOLDOWN_MS  350
#define SIM_ALERT_HOLD_MS       3200
#define MAX_HOURLY_RING         8192

typedef enum {
    MODE_OFF    = 0,
    MODE_SPEED  = 1,
    MODE_MUSIC  = 2,
    MODE_DUAL   = 3,
    MODE_CHARGE = 4,
    MODE_REGEN  = 5
} sync_mode_t;

typedef enum {
    PROFILE_SAFE     = 0,
    PROFILE_BALANCED = 1,
    PROFILE_PULSE    = 2
} wear_profile_t;

typedef struct {
    /* Configuration */
    char lang[8];
    const char *settings_path;
    sync_mode_t mode;
    wear_profile_t profile;
    int bright_sync;
    int auto_charge;
    int regen_overlay;
    int alert_turn;
    int alert_bsm;
    int alert_door;
    int min_bright;
    int max_bright;
    uint64_t min_interval_ms;
    float speed_hysteresis_kmh;
    int rgb_dist_sq_thresh;
    int max_tx_per_hour;

    /* Speed state */
    float speed_kmh;
    float dbus_speed_kmh;
    float can_speed_kmh;
    uint64_t dbus_speed_ms;
    uint64_t can_speed_ms;
    int sim_speed_active;
    float sim_speed_kmh;
    const char *speed_source;

    /* EV Battery SoC & Charging state */
    float ev_soc;            /* -1.0 if unknown */
    int vcms_ready;
    int ev_charging;
    int ev_dc_charging;
    int ev_ac_charging;
    float ev_ac_kw;
    float ev_dc_derate_kw;
    float ev_dc_evse_kw;
    float ev_charge_kw;
    int sim_charge_active;
    float sim_soc;
    int sim_dc;

    /* Live EV Drivetrain Power (MG1 + MG2 signed kW) */
    int mg1_kw;
    int mg2_kw;
    int mg1_valid;
    int mg2_valid;
    int ev_power_kw;
    int ev_power_valid;
    int sim_power_active;
    int sim_power_kw;

    /* Safety & Body signals */
    int door_can_mask;       /* bit0=FL,1=FR,2=RL,3=RR,4=Hood,5=Trunk */
    int door_dbus_mask;      /* bit0..5 from 0x834B, bit6 from 0x8390 */
    int door_open;
    int bsm_left;
    int bsm_right;
    int bsm_warn;
    int hazard_on;
    int turn_left;
    int turn_right;
    uint64_t sim_bsm_until_ms;
    uint64_t sim_door_until_ms;
    uint64_t sim_turn_until_ms;
    const char *active_alert;
    int prev_alert_active;

    /* Audio DSP state */
    ambient_shm_t *shm;
    uint64_t slot_read_pos[AMBIENT_MAX_SLOTS];
    uint32_t slot_gen[AMBIENT_MAX_SLOTS];
    float lp_bass;
    float lp_mid;
    float agc_peak;
    float bass_avg;
    float energy_ema;
    float bass_ema;
    float mid_ema;
    float high_ema;
    int beat_flag;
    uint64_t last_beat_ms;
    uint64_t last_audio_ms;
    int audio_active;
    uint64_t audio_frames_total;

    /* Bridge / OEM state snapshot */
    int bridge_seen;
    uint64_t bridge_last_ms;
    int color_mode;          /* 1 = IONIQ 6 New HMC (LUT_9f3ca0), 0 = Legacy */
    int orig_captured;
    int orig_upper;
    int orig_lower;
    int orig_single;
    int orig_bright;
    int drive_link;

    /* BCM CAN passive feedback (0x455 / 0x3FD) */
    int bcm_seen;
    uint8_t bcm_upper_rgb[3];
    uint8_t bcm_lower_rgb[3];
    int bcm_bright;
    int bcm_dual_mode;

    /* Output command state sent to AppSetup QML bridge */
    uint64_t cmd_seq;
    int cmd_active;
    int cmd_restore;
    int cmd_is_dual;
    int cmd_upper;
    int cmd_lower;
    int cmd_bright;
    int cmd_apply_bright;

    /* Rate limiter / wear counters */
    int last_sent_upper;
    int last_sent_lower;
    int last_sent_bright;
    float last_sent_speed;
    uint64_t last_upper_tx_ms;
    uint64_t last_lower_tx_ms;
    uint64_t last_bright_tx_ms;
    uint64_t tx_count_upper;
    uint64_t tx_count_lower;
    uint64_t tx_count_bright;
    uint64_t tx_rate_limited;
    uint64_t hourly_tx_ms[MAX_HOURLY_RING];
    uint32_t hourly_head;
    uint32_t hourly_count;
} app_state_t;

static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static uint64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)(ts.tv_nsec / 1000000ULL);
}

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static const char *mode_name(sync_mode_t m) {
    switch (m) {
        case MODE_OFF:    return "off";
        case MODE_SPEED:  return "speed";
        case MODE_MUSIC:  return "music";
        case MODE_DUAL:   return "dual";
        case MODE_CHARGE: return "charge";
        case MODE_REGEN:  return "regen";
    }
    return "off";
}

static const char *profile_name(wear_profile_t p) {
    switch (p) {
        case PROFILE_SAFE:     return "safe";
        case PROFILE_BALANCED: return "balanced";
        case PROFILE_PULSE:    return "pulse";
    }
    return "safe";
}

static void apply_profile(app_state_t *st, wear_profile_t p) {
    st->profile = p;
    switch (p) {
        case PROFILE_SAFE:
            st->min_interval_ms      = 2000;
            st->speed_hysteresis_kmh = 5.0f;
            st->rgb_dist_sq_thresh   = 1600;
            st->max_tx_per_hour      = 1800;
            break;
        case PROFILE_BALANCED:
            st->min_interval_ms      = 1000;
            st->speed_hysteresis_kmh = 4.0f;
            st->rgb_dist_sq_thresh   = 900;
            st->max_tx_per_hour      = 3600;
            break;
        case PROFILE_PULSE:
            st->min_interval_ms      = 400;
            st->speed_hysteresis_kmh = 3.0f;
            st->rgb_dist_sq_thresh   = 400;
            st->max_tx_per_hour      = 7200;
            break;
    }
}

static void save_settings(const app_state_t *st) {
    if (!st->settings_path || !st->settings_path[0]) return;
    char tmp[320];
    snprintf(tmp, sizeof(tmp), "%s.tmp", st->settings_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f,
        "lang=%s\n"
        "mode=%s\n"
        "profile=%s\n"
        "bright_sync=%d\n"
        "auto_charge=%d\n"
        "regen_overlay=%d\n"
        "alert_turn=%d\n"
        "alert_bsm=%d\n"
        "alert_door=%d\n",
        st->lang[0] ? st->lang : "it",
        mode_name(st->mode),
        profile_name(st->profile),
        st->bright_sync,
        st->auto_charge,
        st->regen_overlay,
        st->alert_turn,
        st->alert_bsm,
        st->alert_door);
    fclose(f);
    (void)chmod(tmp, 0644);
    (void)rename(tmp, st->settings_path);
}

static void load_settings(app_state_t *st) {
    if (!st->settings_path || !st->settings_path[0]) return;
    FILE *f = fopen(st->settings_path, "r");
    if (!f) return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strpbrk(line, "\r\n");
        if (nl) *nl = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq++ = '\0';
        if (strcmp(line, "lang") == 0) {
            snprintf(st->lang, sizeof(st->lang), "%s", (strcmp(eq, "en") == 0) ? "en" : "it");
        } else if (strcmp(line, "mode") == 0) {
            if (strcmp(eq, "off") == 0)         st->mode = MODE_OFF;
            else if (strcmp(eq, "speed") == 0)  st->mode = MODE_SPEED;
            else if (strcmp(eq, "music") == 0)  st->mode = MODE_MUSIC;
            else if (strcmp(eq, "dual") == 0)   st->mode = MODE_DUAL;
            else if (strcmp(eq, "charge") == 0) st->mode = MODE_CHARGE;
            else if (strcmp(eq, "regen") == 0)  st->mode = MODE_REGEN;
        } else if (strcmp(line, "profile") == 0) {
            if (strcmp(eq, "safe") == 0)          apply_profile(st, PROFILE_SAFE);
            else if (strcmp(eq, "balanced") == 0) apply_profile(st, PROFILE_BALANCED);
            else if (strcmp(eq, "pulse") == 0)    apply_profile(st, PROFILE_PULSE);
        } else if (strcmp(line, "bright_sync") == 0)   st->bright_sync = atoi(eq) ? 1 : 0;
        else if (strcmp(line, "auto_charge") == 0)     st->auto_charge = atoi(eq) ? 1 : 0;
        else if (strcmp(line, "regen_overlay") == 0)   st->regen_overlay = atoi(eq) ? 1 : 0;
        else if (strcmp(line, "alert_turn") == 0)      st->alert_turn = atoi(eq) ? 1 : 0;
        else if (strcmp(line, "alert_bsm") == 0)       st->alert_bsm = atoi(eq) ? 1 : 0;
        else if (strcmp(line, "alert_door") == 0)      st->alert_door = atoi(eq) ? 1 : 0;
    }
    fclose(f);
}

static int hourly_tx_count(app_state_t *st, uint64_t t_ms) {
    int count = 0;
    uint32_t n = st->hourly_count < MAX_HOURLY_RING ? st->hourly_count : MAX_HOURLY_RING;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t ts = st->hourly_tx_ms[i];
        if (ts > 0 && t_ms >= ts && (t_ms - ts) < 3600000ULL) {
            count++;
        }
    }
    return count;
}

static void record_hourly_tx(app_state_t *st, uint64_t t_ms) {
    st->hourly_tx_ms[st->hourly_head] = t_ms;
    st->hourly_head = (st->hourly_head + 1u) % MAX_HOURLY_RING;
    if (st->hourly_count < MAX_HOURLY_RING) {
        st->hourly_count++;
    }
}

/* ---------------------- Shared Memory Audio Tap ---------------------- */

static ambient_shm_t *open_audio_shm(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0) return NULL;
    (void)fchmod(fd, 0666);
    struct stat st;
    if (fstat(fd, &st) != 0) { close(fd); return NULL; }
    if ((size_t)st.st_size < sizeof(ambient_shm_t)) {
        if (ftruncate(fd, (off_t)sizeof(ambient_shm_t)) != 0) { close(fd); return NULL; }
    }
    void *mem = mmap(NULL, sizeof(ambient_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (mem == MAP_FAILED) return NULL;
    ambient_shm_t *shm = (ambient_shm_t *)mem;
    if (shm->magic != AMBIENT_SHM_MAGIC || shm->version != AMBIENT_SHM_VERSION) {
        shm->version     = AMBIENT_SHM_VERSION;
        shm->max_slots   = AMBIENT_MAX_SLOTS;
        shm->ring_frames = AMBIENT_RING_FRAMES;
        atomic_thread_fence(memory_order_release);
        shm->magic       = AMBIENT_SHM_MAGIC;
    }
    return shm;
}

static void process_audio_dsp(app_state_t *st, uint64_t t_ms) {
    if (!st->shm || st->shm->magic != AMBIENT_SHM_MAGIC) {
        st->audio_active = 0;
        return;
    }

    uint64_t t_ns = now_ns();
    float mix_buf[2048];
    uint32_t max_frames = 0;
    uint32_t sample_rate = 48000;
    memset(mix_buf, 0, sizeof(mix_buf));

    for (int s = 0; s < AMBIENT_MAX_SLOTS; s++) {
        ambient_slot_t *slot = &st->shm->slots[s];
        uint32_t owner = atomic_load_explicit(&slot->owner_pid, memory_order_relaxed);
        if (owner == 0) continue;
        uint64_t last_ns = atomic_load_explicit(&slot->last_write_ns, memory_order_relaxed);
        if (t_ns > last_ns && (t_ns - last_ns) > 500000000ULL) continue;

        uint32_t gen = atomic_load_explicit(&slot->generation, memory_order_acquire);
        uint64_t wpos = atomic_load_explicit(&slot->write_frames, memory_order_acquire);

        if (gen != st->slot_gen[s] || wpos < st->slot_read_pos[s]) {
            st->slot_gen[s] = gen;
            st->slot_read_pos[s] = (wpos > 1024) ? (wpos - 1024) : 0;
        }

        uint64_t avail = wpos - st->slot_read_pos[s];
        if (avail == 0) continue;
        if (avail > AMBIENT_RING_FRAMES - 64) {
            st->slot_read_pos[s] = wpos - 1024;
            avail = 1024;
        }
        if (avail > 2048) {
            st->slot_read_pos[s] = wpos - 2048;
            avail = 2048;
        }

        if (slot->sample_rate >= 8000 && slot->sample_rate <= 192000) {
            sample_rate = slot->sample_rate;
        }

        uint64_t rpos = st->slot_read_pos[s];
        for (uint64_t i = 0; i < avail; i++) {
            uint32_t idx = (uint32_t)((rpos + i) & AMBIENT_RING_MASK);
            float l = (float)slot->pcm[idx * 2] * (1.0f / 32768.0f);
            float r = (float)slot->pcm[idx * 2 + 1] * (1.0f / 32768.0f);
            mix_buf[i] += 0.5f * (l + r);
        }
        st->slot_read_pos[s] = wpos;
        st->audio_frames_total += avail;
        if (avail > max_frames) max_frames = (uint32_t)avail;
    }

    if (max_frames == 0) {
        st->energy_ema *= 0.92f;
        st->bass_ema   *= 0.92f;
        st->mid_ema    *= 0.92f;
        st->high_ema   *= 0.92f;
        st->beat_flag   = 0;
        if (t_ms > st->last_audio_ms + AUDIO_ACTIVE_HOLD_MS) {
            st->audio_active = 0;
        }
        return;
    }

    const float dt = 1.0f / (float)sample_rate;
    const float rc_bass = 1.0f / (2.0f * 3.14159265f * 180.0f);
    const float rc_mid  = 1.0f / (2.0f * 3.14159265f * 2400.0f);
    const float a_bass  = dt / (rc_bass + dt);
    const float a_mid   = dt / (rc_mid + dt);

    double sum_tot = 0.0, sum_bass = 0.0, sum_mid = 0.0, sum_high = 0.0;
    float lpb = st->lp_bass;
    float lpm = st->lp_mid;

    for (uint32_t i = 0; i < max_frames; i++) {
        float x = mix_buf[i];
        if (x > 1.0f) x = 1.0f;
        if (x < -1.0f) x = -1.0f;
        lpb += a_bass * (x - lpb);
        lpm += a_mid  * (x - lpm);
        float bass = lpb;
        float mid  = lpm - lpb;
        float high = x - lpm;

        sum_tot  += (double)x * x;
        sum_bass += (double)bass * bass;
        sum_mid  += (double)mid * mid;
        sum_high += (double)high * high;
    }
    st->lp_bass = lpb;
    st->lp_mid  = lpm;

    float inv_n    = 1.0f / (float)max_frames;
    float rms_tot  = sqrtf((float)(sum_tot * inv_n));
    float rms_bass = sqrtf((float)(sum_bass * inv_n));
    float rms_mid  = sqrtf((float)(sum_mid * inv_n));
    float rms_high = sqrtf((float)(sum_high * inv_n));

    if (rms_tot > 0.004f) {
        st->last_audio_ms = t_ms;
        st->audio_active  = 1;
    } else if (t_ms > st->last_audio_ms + AUDIO_ACTIVE_HOLD_MS) {
        st->audio_active  = 0;
    }

    if (rms_tot > st->agc_peak) {
        st->agc_peak += 0.18f * (rms_tot - st->agc_peak);
    } else {
        st->agc_peak += 0.012f * (rms_tot - st->agc_peak);
    }
    if (st->agc_peak < 0.03f) st->agc_peak = 0.03f;

    float norm_scale = 1.0f / (st->agc_peak * 0.70f);
    float e_n = fminf(1.0f, rms_tot  * norm_scale);
    float b_n = fminf(1.0f, rms_bass * norm_scale * 1.35f);
    float m_n = fminf(1.0f, rms_mid  * norm_scale * 1.30f);
    float h_n = fminf(1.0f, rms_high * norm_scale * 1.65f);

    st->energy_ema += 0.38f * (e_n - st->energy_ema);
    st->bass_ema   += 0.42f * (b_n - st->bass_ema);
    st->mid_ema    += 0.32f * (m_n - st->mid_ema);
    st->high_ema   += 0.35f * (h_n - st->high_ema);

    st->bass_avg += 0.06f * (b_n - st->bass_avg);
    if (b_n > 0.18f && b_n > st->bass_avg * 1.25f && (t_ms - st->last_beat_ms) > 220) {
        st->beat_flag    = 1;
        st->last_beat_ms = t_ms;
    } else if ((t_ms - st->last_beat_ms) > 180) {
        st->beat_flag = 0;
    }
}

/* ---------------------- System D-Bus Reader (Speed + Doors) ---------------------- */

#ifndef NO_DBUS
static DBusConnection *dbus_try_connect(void) {
    DBusError err;
    dbus_error_init(&err);
    DBusConnection *conn = dbus_bus_get(DBUS_BUS_SYSTEM, &err);
    if (dbus_error_is_set(&err) || !conn) {
        dbus_error_free(&err);
        return NULL;
    }
    static const char *rules[] = {
        "type='signal',interface='com.lge.car.micom.ihu',member='NotifySpeedValueEvent'",
        "type='signal',interface='com.lge.car.micom.ihu',member='NotifyETCCarIFStatusEvent'",
        "type='signal',interface='com.lge.car.micom.tmu',member='NotifyTMUBCANCARIFEvent'"
    };
    for (size_t i = 0; i < sizeof(rules) / sizeof(rules[0]); i++) {
        dbus_bus_add_match(conn, rules[i], &err);
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
    }
    dbus_connection_flush(conn);
    return conn;
}

static int dbus_read_byte_array(DBusMessage *msg, const uint8_t **out_bytes, int *out_len) {
    DBusMessageIter iter;
    if (!dbus_message_iter_init(msg, &iter)) return 0;
    if (dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) return 0;
    if (dbus_message_iter_get_element_type(&iter) != DBUS_TYPE_BYTE) return 0;
    DBusMessageIter sub;
    dbus_message_iter_recurse(&iter, &sub);
    dbus_message_iter_get_fixed_array(&sub, out_bytes, out_len);
    return (*out_bytes != NULL && *out_len > 0);
}

static void poll_dbus_signals(DBusConnection **connp, app_state_t *st, uint64_t t_ms) {
    if (!*connp) {
        static uint64_t last_retry_ms = 0;
        if (t_ms - last_retry_ms > 3000) {
            last_retry_ms = t_ms;
            *connp = dbus_try_connect();
        }
        return;
    }

    if (!dbus_connection_read_write(*connp, 0)) {
        dbus_connection_unref(*connp);
        *connp = NULL;
        return;
    }

    DBusMessage *msg = NULL;
    while ((msg = dbus_connection_pop_message(*connp)) != NULL) {
        const uint8_t *bytes = NULL;
        int len = 0;
        if (dbus_message_is_signal(msg, "com.lge.car.micom.ihu", "NotifySpeedValueEvent")) {
            if (dbus_read_byte_array(msg, &bytes, &len) && len >= 2) {
                uint16_t raw = ((uint16_t)bytes[0] << 8) | (uint16_t)bytes[1];
                if (raw <= 350) {
                    st->dbus_speed_kmh = (float)raw;
                    st->dbus_speed_ms  = t_ms;
                }
            }
        } else if (dbus_message_is_signal(msg, "com.lge.car.micom.tmu", "NotifyTMUBCANCARIFEvent")) {
            /* 0x834B: B0[7:4]=FL/FR/RL/RR open, B1[0]=Trunk open, B1[1]=Hood open */
            if (dbus_read_byte_array(msg, &bytes, &len) && len >= 2) {
                int m = ((bytes[0] >> 4) & 0x0F) | ((bytes[1] & 0x03) << 4);
                st->door_dbus_mask = (st->door_dbus_mask & ~0x3F) | m;
            }
        } else if (dbus_message_is_signal(msg, "com.lge.car.micom.ihu", "NotifyETCCarIFStatusEvent")) {
            /* 0x8390: type=0x11 -> aggregate door open (value=0/1) */
            if (dbus_read_byte_array(msg, &bytes, &len) && len >= 2 && bytes[0] == 0x11) {
                if (bytes[1]) st->door_dbus_mask |= (1 << 6);
                else          st->door_dbus_mask &= ~(1 << 6);
            }
        }
        dbus_message_unref(msg);
    }
}
#endif

/* ---------------------- SocketCAN Passive Listeners (can0 + optional can1) ---------------------- */

static int open_can_socket(const char *ifname, int is_can1) {
#ifdef __linux__
    int fd = socket(PF_CAN, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, CAN_RAW);
    if (fd < 0) return -1;

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
    if (ioctl(fd, SIOCGIFINDEX, &ifr) < 0) {
        close(fd);
        return -1;
    }

    if (is_can1) {
        /* can1 (I-CAN): Hazard switch (0x413) */
        struct can_filter f1[1] = {
            { .can_id = 0x413, .can_mask = CAN_SFF_MASK }
        };
        (void)setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, f1, sizeof(f1));
    } else {
        /* can0: Both 11-bit (CAN_TYPE=2) and 29-bit extended (CAN_TYPE=3 3DHighExt) IDs */
        struct can_filter f0[] = {
            /* Speed */
            { .can_id = 0x1AB,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0681AA01 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            /* BCM Ambient feedback */
            { .can_id = 0x455,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x3FD,                         .can_mask = CAN_SFF_MASK },
            /* EV HV SoC% */
            { .can_id = 0x2FC,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0BC2FA02 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x237,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x08C23502 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            /* EV Charging state & power */
            { .can_id = 0x30B,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0C030A01 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x30C,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0C030A02 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x30D,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0C030A03 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x30E,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0C030A04 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x326,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0C832501 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x25C,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x09425A02 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x3B7,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0EC3B502 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            /* Live EV Motor + Regen Power kW (MG1 + MG2) */
            { .can_id = 0x253,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x09425003 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x2D8,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0B42D503 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            /* Doors & Trunk */
            { .can_id = 0x411,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x414,                         .can_mask = CAN_SFF_MASK },
            /* Blind-Spot / Rear Cross-Traffic / Safe Exit Assist */
            { .can_id = 0x1BB,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x06C1BA01 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x1E6,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0781E501 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG },
            { .can_id = 0x1E7,                         .can_mask = CAN_SFF_MASK },
            { .can_id = 0x0781E502 | CAN_EFF_FLAG,     .can_mask = CAN_EFF_MASK | CAN_EFF_FLAG }
        };
        (void)setsockopt(fd, SOL_CAN_RAW, CAN_RAW_FILTER, f0, sizeof(f0));
    }

    struct sockaddr_can addr;
    memset(&addr, 0, sizeof(addr));
    addr.can_family  = AF_CAN;
    addr.can_ifindex = ifr.ifr_ifindex;
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
#else
    (void)ifname; (void)is_can1;
    return -1;
#endif
}

static inline int decode_signed_10bit_kw(const uint8_t *d, int *out_kw) {
    uint16_t raw = (uint16_t)d[5] | ((uint16_t)(d[6] & 0x03u) << 8);
    if (raw == 0x1FFu) return 0; /* sentinel: invalid */
    if (raw >= 512u) *out_kw = (int)raw - 1024;
    else             *out_kw = (int)raw;
    return 1;
}

static void update_charge_kw(app_state_t *st) {
    if (st->ev_ac_kw > 0.05f)           st->ev_charge_kw = st->ev_ac_kw;
    else if (st->ev_dc_derate_kw > 0.5f) st->ev_charge_kw = st->ev_dc_derate_kw;
    else                                 st->ev_charge_kw = st->ev_dc_evse_kw;
}

static void poll_can_frames(int can_fd, int is_can1, app_state_t *st, uint64_t t_ms) {
#ifdef __linux__
    if (can_fd < 0) return;
    struct can_frame cf;
    while (read(can_fd, &cf, sizeof(cf)) == (ssize_t)sizeof(cf)) {
        int is_ext = (cf.can_id & CAN_EFF_FLAG) != 0;
        uint32_t id = cf.can_id & (is_ext ? CAN_EFF_MASK : CAN_SFF_MASK);
        const uint8_t *d = cf.data;

        if (is_can1) {
            if (!is_ext && id == 0x413 && cf.can_dlc >= 4) {
                st->hazard_on = (((d[3] >> 2) & 0x03u) == 1u) ? 1 : 0;
            }
            continue;
        }

        if ((!is_ext && id == 0x1AB) || (is_ext && id == 0x0681AA01)) {
            if (cf.can_dlc >= 8) {
                uint16_t raw = (uint16_t)(((d[7] & 0x03u) << 8) | d[6]);
                if (raw < 0x3FEu) {
                    st->can_speed_kmh = (float)raw * 0.5f;
                    st->can_speed_ms  = t_ms;
                }
            }
        } else if (!is_ext && id == 0x455 && cf.can_dlc >= 6) {
            st->bcm_seen = 1;
            int br = (d[0] & 0x1Fu);
            if (br > 0) br -= 1;
            st->bcm_bright = br;
            st->bcm_upper_rgb[0] = d[3];
            st->bcm_upper_rgb[1] = d[4];
            st->bcm_upper_rgb[2] = d[5];
        } else if (!is_ext && id == 0x3FD && cf.can_dlc >= 7) {
            st->bcm_seen = 1;
            st->bcm_dual_mode = ((d[0] >> 2) & 0x03u) == 2 ? 1 : 0;
            st->bcm_lower_rgb[0] = d[4];
            st->bcm_lower_rgb[1] = d[5];
            st->bcm_lower_rgb[2] = d[6];
        } else if (((!is_ext && id == 0x2FC) || (is_ext && id == 0x0BC2FA02)) && cf.can_dlc >= 8) {
            if (d[7] <= 200u) st->ev_soc = (float)d[7] * 0.5f;
        } else if (((!is_ext && id == 0x237) || (is_ext && id == 0x08C23502)) && cf.can_dlc >= 3) {
            if (st->ev_soc < 0.0f && d[2] <= 200u) st->ev_soc = (float)d[2] * 0.5f;
        } else if (((!is_ext && id == 0x30B) || (is_ext && id == 0x0C030A01)) && cf.can_dlc >= 7) {
            uint8_t rdy = (d[4] >> 2) & 0x03u;
            uint8_t dc  = (d[6] >> 2) & 0x03u;
            uint8_t ac  = (d[6] >> 4) & 0x03u;
            if (rdy == 1u) st->vcms_ready = 1;
            st->ev_dc_charging = (dc == 1u) ? 1 : 0;
            st->ev_ac_charging = (ac == 1u) ? 1 : 0;
            st->ev_charging    = (st->ev_dc_charging || st->ev_ac_charging) ? 1 : 0;
        } else if (((!is_ext && id == 0x30D) || (is_ext && id == 0x0C030A03)) && cf.can_dlc >= 8) {
            uint8_t stat = d[7] & 0x0Fu;
            uint8_t sub  = (d[7] >> 4) & 0x0Fu;
            int ac = (stat == 2u || sub == 1u);
            int dc = (stat == 3u || sub == 2u);
            int gen = (stat == 7u || stat == 8u || stat == 10u);
            st->vcms_ready     = 1;
            st->ev_ac_charging = ac ? 1 : 0;
            st->ev_dc_charging = dc ? 1 : 0;
            st->ev_charging    = (ac || dc || gen) ? 1 : 0;
        } else if (((!is_ext && id == 0x326) || (is_ext && id == 0x0C832501)) && cf.can_dlc >= 5) {
            if (!st->vcms_ready) {
                int chg = (d[4] & 0x03u) == 1u;
                int ac  = ((d[3] >> 2) & 0x03u) == 1u;
                st->ev_ac_charging = ac ? 1 : 0;
                st->ev_charging    = (chg || ac || st->ev_dc_charging) ? 1 : 0;
            }
        } else if (((!is_ext && id == 0x25C) || (is_ext && id == 0x09425A02)) && cf.can_dlc >= 1) {
            if (!st->vcms_ready) {
                int dc = ((d[0] >> 4) & 0x03u) == 1u;
                st->ev_dc_charging = dc ? 1 : 0;
                if (dc) st->ev_charging = 1;
            }
        } else if (((!is_ext && id == 0x3B7) || (is_ext && id == 0x0EC3B502)) && cf.can_dlc >= 4) {
            st->ev_ac_kw = (d[3] != 0xFFu) ? ((float)d[3] * 0.1f) : 0.0f;
            update_charge_kw(st);
        } else if (((!is_ext && id == 0x30C) || (is_ext && id == 0x0C030A02)) && cf.can_dlc >= 7) {
            uint16_t raw = (uint16_t)(((d[5] >> 7) & 1u) | ((uint16_t)d[6] << 1));
            st->ev_dc_derate_kw = (float)raw;
            update_charge_kw(st);
        } else if (((!is_ext && id == 0x30E) || (is_ext && id == 0x0C030A04)) && cf.can_dlc >= 8) {
            uint16_t raw = (uint16_t)d[6] | ((uint16_t)(d[7] & 1u) << 8);
            st->ev_dc_evse_kw = (float)raw;
            update_charge_kw(st);
        } else if (((!is_ext && id == 0x253) || (is_ext && id == 0x09425003)) && cf.can_dlc >= 7) {
            int kw = 0;
            if (decode_signed_10bit_kw(d, &kw)) {
                st->mg1_kw    = kw;
                st->mg1_valid = 1;
                st->ev_power_kw    = st->mg1_kw + (st->mg2_valid ? st->mg2_kw : 0);
                st->ev_power_valid = 1;
            }
        } else if (((!is_ext && id == 0x2D8) || (is_ext && id == 0x0B42D503)) && cf.can_dlc >= 7) {
            int kw = 0;
            if (decode_signed_10bit_kw(d, &kw)) {
                st->mg2_kw    = kw;
                st->mg2_valid = 1;
                st->ev_power_kw    = (st->mg1_valid ? st->mg1_kw : 0) + st->mg2_kw;
                st->ev_power_valid = 1;
            }
        } else if (!is_ext && id == 0x411 && cf.can_dlc >= 8) {
            int m = 0;
            if ((d[3] & 0x03u) == 1u)        m |= (1 << 0); /* FL */
            if (((d[4] >> 2) & 0x03u) == 1u) m |= (1 << 1); /* FR */
            if (((d[6] >> 4) & 0x03u) == 1u) m |= (1 << 2); /* RL */
            if ((d[7] & 0x03u) == 1u)        m |= (1 << 3); /* RR */
            if (((d[5] >> 4) & 0x03u) == 1u) m |= (1 << 4); /* Hood */
            st->door_can_mask = (st->door_can_mask & (1 << 5)) | m;
        } else if (!is_ext && id == 0x414 && cf.can_dlc >= 3) {
            if (((d[2] >> 4) & 0x03u) == 1u) st->door_can_mask |= (1 << 5);
            else                             st->door_can_mask &= ~(1 << 5);
        } else if (((!is_ext && id == 0x1BB) || (is_ext && id == 0x06C1BA01)) && cf.can_dlc >= 5) {
            uint8_t lw = (d[4] >> 2) & 0x03u;
            uint8_t rw = (d[4] >> 4) & 0x03u;
            st->bsm_left  = (lw == 1u || lw == 2u) ? 1 : 0;
            st->bsm_right = (rw == 1u || rw == 2u) ? 1 : 0;
        } else if (((!is_ext && id == 0x1E6) || (is_ext && id == 0x0781E501)) && cf.can_dlc >= 5) {
            uint8_t lw = (d[4] >> 2) & 0x03u;
            uint8_t rw = (d[4] >> 4) & 0x03u;
            if (lw == 1u) st->bsm_left = 1;  else if (lw == 0u) st->bsm_left = 0;
            if (rw == 1u) st->bsm_right = 1; else if (rw == 0u) st->bsm_right = 0;
        } else if (((!is_ext && id == 0x1E7) || (is_ext && id == 0x0781E502)) && cf.can_dlc >= 5) {
            int rl = ((d[0] >> 6) & 0x03u) >= 1u;
            int rr = (d[1] & 0x03u) >= 1u;
            int sl = ((d[3] >> 6) & 0x03u) >= 1u;
            int sr = (d[4] & 0x03u) >= 1u;
            if (rl || sl) st->bsm_left = 1;
            if (rr || sr) st->bsm_right = 1;
        }
    }
#else
    (void)can_fd; (void)is_can1; (void)st; (void)t_ms;
#endif
}

/* ---------------------- Lighting Controller & Wear Guard ---------------------- */

static void update_derived_inputs(app_state_t *st, uint64_t t_ms) {
    if (st->sim_speed_active) {
        st->speed_kmh    = st->sim_speed_kmh;
        st->speed_source = "sim";
    } else if (st->dbus_speed_ms > 0 && (t_ms - st->dbus_speed_ms) < 5000) {
        st->speed_kmh    = st->dbus_speed_kmh;
        st->speed_source = "dbus";
    } else if (st->can_speed_ms > 0 && (t_ms - st->can_speed_ms) < 5000) {
        st->speed_kmh    = st->can_speed_kmh;
        st->speed_source = "can0";
    } else if (st->dbus_speed_ms > 0) {
        st->speed_kmh    = st->dbus_speed_kmh;
        st->speed_source = "dbus_stale";
    } else {
        st->speed_source = "none";
    }

    st->door_open = (st->door_can_mask != 0 || st->door_dbus_mask != 0 || t_ms < st->sim_door_until_ms) ? 1 : 0;
    st->bsm_warn  = (st->bsm_left || st->bsm_right || t_ms < st->sim_bsm_until_ms) ? 1 : 0;
    st->turn_left = (st->hazard_on || t_ms < st->sim_turn_until_ms) ? 1 : 0;
    st->turn_right = st->hazard_on ? 1 : 0;
}

static void evaluate_lighting(app_state_t *st, uint64_t t_ms) {
    update_derived_inputs(st, t_ms);

    if (st->mode == MODE_OFF) {
        st->active_alert = "none";
        return;
    }

    int tx_hour = hourly_tx_count(st, t_ms);
    if (tx_hour >= st->max_tx_per_hour) {
        st->tx_rate_limited++;
        return;
    }

    int charging_now = st->sim_charge_active ? 1 : st->ev_charging;
    float soc_now    = st->sim_charge_active ? st->sim_soc : (st->ev_soc >= 0.0f ? st->ev_soc : 50.0f);
    int power_valid  = st->sim_power_active ? 1 : st->ev_power_valid;
    int power_now    = st->sim_power_active ? st->sim_power_kw : st->ev_power_kw;

    int want_dual = (st->mode == MODE_DUAL || st->mode == MODE_REGEN);
    int eff_cm = want_dual ? 1 : st->color_mode;
    int target_upper  = st->last_sent_upper >= 0 ? st->last_sent_upper : map_hmc_idx(8, eff_cm);
    int target_lower  = st->last_sent_lower >= 0 ? st->last_sent_lower : map_hmc_idx(15, eff_cm);
    int target_bright = st->orig_captured ? st->orig_bright : 6;
    int want_bright   = st->bright_sync;
    int fast_event    = 0;

    /* 1. Highest priority: Safety & Body Accent Overlays */
    st->active_alert = "none";
    if (st->alert_bsm && st->bsm_warn) {
        st->active_alert = "bsm";
        want_dual     = 0;
        eff_cm        = st->color_mode;
        target_upper  = map_hmc_idx(43, eff_cm); /* Track Red */
        target_lower  = target_upper;
        target_bright = 10;
        want_bright   = 1;
        fast_event    = 1;
    } else if (st->alert_turn && (st->hazard_on || st->turn_left || st->turn_right)) {
        st->active_alert = st->hazard_on ? "hazard" : "turn";
        want_dual     = 1;
        eff_cm        = 1;
        target_upper  = map_hmc_idx(60, 1); /* Warm Amber Gold */
        target_lower  = map_hmc_idx(48, 1);
        fast_event    = 1;
    } else if (st->alert_door && st->door_open) {
        st->active_alert = "door";
        want_dual     = 1;
        eff_cm        = 1;
        target_upper  = map_hmc_idx(0, 1);  /* Bright Pale Welcome Mint-White */
        target_lower  = map_hmc_idx(6, 1);  /* Electric Cyan */
        target_bright = 9;
        want_bright   = 1;
        fast_event    = 1;
    } else {
        /* If an alert just cleared, allow immediate restoration to active driving mode */
        if (st->prev_alert_active) {
            fast_event = 1;
        }

        /* 2. Charging Progress Glow (explicit Charge mode OR Auto-Charge while plugged in) */
        if (st->mode == MODE_CHARGE || (st->auto_charge && charging_now)) {
            want_dual    = 0;
            eff_cm       = st->color_mode;
            target_upper = charge_soc_to_color_idx(soc_now, eff_cm);
            target_lower = target_upper;
            /* Gentle slow breathing pulse while charging (every 4s, minimal EEPROM writes) */
            if (st->bright_sync || charging_now) {
                int phase = (int)((t_ms / 4000ULL) & 1ULL);
                target_bright = phase ? 8 : 5;
                want_bright   = 1;
            }
        }
        /* 3. Dedicated Regen / Acceleration Visualizer */
        else if (st->mode == MODE_REGEN) {
            want_dual = 1;
            eff_cm    = 1;
            int kw = power_valid ? power_now : 0;
            target_upper = power_kw_to_color_idx(kw, 1);
            target_lower = (kw <= -20) ? map_hmc_idx(6, 1) : ((kw >= 100) ? map_hmc_idx(41, 1) : map_hmc_idx(12, 1));
            if (st->bright_sync) {
                int mag = abs(kw);
                int b = st->min_bright + (mag * (st->max_bright - st->min_bright)) / 200;
                if (b > st->max_bright) b = st->max_bright;
                target_bright = b;
            }
        }
        /* 4. Base Speed / Music / Dual modes (with optional live Regen/Accel upper overlay) */
        else if (st->mode == MODE_SPEED) {
            target_upper = speed_to_color_idx(st->speed_kmh, eff_cm);
            if (st->regen_overlay && power_valid && (power_now <= -35 || power_now >= 140)) {
                target_upper = power_kw_to_color_idx(power_now, eff_cm);
            }
            target_lower = target_upper;
            if (st->bright_sync) {
                target_bright = speed_to_brightness(st->speed_kmh, st->min_bright, st->max_bright);
            }
        } else if (st->mode == MODE_MUSIC) {
            if (st->audio_active) {
                int c = music_to_color_idx(st->energy_ema, st->bass_ema, st->mid_ema,
                                           st->high_ema, st->beat_flag, eff_cm);
                target_upper = c;
                target_lower = c;
                if (st->bright_sync) {
                    int base = st->orig_captured ? st->orig_bright : 6;
                    int b = base - 2 + (int)(st->energy_ema * 5.0f + 0.5f);
                    if (b < st->min_bright) b = st->min_bright;
                    if (b > st->max_bright) b = st->max_bright;
                    target_bright = b;
                }
            } else {
                target_upper = speed_to_color_idx(st->speed_kmh, eff_cm);
                target_lower = target_upper;
            }
        } else if (st->mode == MODE_DUAL) {
            target_upper = speed_to_color_idx(st->speed_kmh, 1);
            if (st->regen_overlay && power_valid && (power_now <= -35 || power_now >= 140)) {
                target_upper = power_kw_to_color_idx(power_now, 1);
            }
            if (st->audio_active) {
                target_lower = music_to_color_idx(st->energy_ema, st->bass_ema, st->mid_ema,
                                                  st->high_ema, st->beat_flag, 1);
            } else {
                target_lower = speed_to_accent_idx(st->speed_kmh, 1);
            }
            if (st->bright_sync) {
                if (st->audio_active) {
                    int base = st->orig_captured ? st->orig_bright : 6;
                    int b = base - 1 + (int)(st->energy_ema * 4.0f + 0.5f);
                    if (b < st->min_bright) b = st->min_bright;
                    if (b > st->max_bright) b = st->max_bright;
                    target_bright = b;
                } else {
                    target_bright = speed_to_brightness(st->speed_kmh, st->min_bright, st->max_bright);
                }
            }
        }
    }

    st->prev_alert_active = (strcmp(st->active_alert, "none") != 0) ? 1 : 0;

    uint64_t cooldown_ms = fast_event ? ALERT_FAST_COOLDOWN_MS : st->min_interval_ms;
    int changed = 0;

    /* Upper / Single zone check */
    if (target_upper != st->last_sent_upper || want_dual != st->cmd_is_dual) {
        int pure_speed = (!fast_event && !charging_now && !power_valid &&
                          (st->mode == MODE_SPEED || st->mode == MODE_DUAL));
        int pass_hyst = fast_event || (st->last_sent_upper < 0) || (want_dual != st->cmd_is_dual) ||
                        (lut_distance_sq(target_upper, st->last_sent_upper, eff_cm) >= st->rgb_dist_sq_thresh);
        if (pure_speed && st->last_sent_upper >= 0) {
            if (fabsf(st->speed_kmh - st->last_sent_speed) < st->speed_hysteresis_kmh) {
                pass_hyst = 0;
            }
        }
        if (pass_hyst) {
            if (st->last_upper_tx_ms == 0 || (t_ms - st->last_upper_tx_ms) >= cooldown_ms) {
                st->cmd_upper        = target_upper;
                st->cmd_is_dual      = want_dual;
                st->last_sent_upper  = target_upper;
                st->last_sent_speed  = st->speed_kmh;
                st->last_upper_tx_ms = t_ms;
                st->tx_count_upper++;
                record_hourly_tx(st, t_ms);
                changed = 1;
            } else {
                st->tx_rate_limited++;
            }
        }
    }

    /* Lower zone check (only when dual-zone is active) */
    if (want_dual && target_lower != st->last_sent_lower) {
        int pass_hyst = fast_event || (st->last_sent_lower < 0) ||
                        (lut_distance_sq(target_lower, st->last_sent_lower, eff_cm) >= st->rgb_dist_sq_thresh);
        if (pass_hyst) {
            if (st->last_lower_tx_ms == 0 || (t_ms - st->last_lower_tx_ms) >= cooldown_ms) {
                st->cmd_lower        = target_lower;
                st->cmd_is_dual      = 1;
                st->last_sent_lower  = target_lower;
                st->last_lower_tx_ms = t_ms;
                st->tx_count_lower++;
                record_hourly_tx(st, t_ms);
                changed = 1;
            } else {
                st->tx_rate_limited++;
            }
        }
    } else if (!want_dual) {
        st->cmd_lower = st->cmd_upper;
    }

    /* Brightness check */
    if (want_bright && target_bright != st->last_sent_bright) {
        if (st->last_bright_tx_ms == 0 || (t_ms - st->last_bright_tx_ms) >= cooldown_ms) {
            st->cmd_bright        = target_bright;
            st->cmd_apply_bright  = 1;
            st->last_sent_bright  = target_bright;
            st->last_bright_tx_ms = t_ms;
            st->tx_count_bright++;
            record_hourly_tx(st, t_ms);
            changed = 1;
        } else {
            st->tx_rate_limited++;
        }
    } else if (!want_bright) {
        st->cmd_apply_bright = 0;
    }

    if (changed) {
        st->cmd_active  = 1;
        st->cmd_restore = 0;
        st->cmd_seq++;
    }
}

static void trigger_mode_change(app_state_t *st, sync_mode_t new_mode) {
    sync_mode_t old_mode = st->mode;
    st->mode = new_mode;

    if (new_mode == MODE_OFF) {
        st->cmd_active = 0;
        if (old_mode != MODE_OFF && st->orig_captured) {
            st->cmd_upper        = st->orig_upper;
            st->cmd_lower        = st->orig_lower;
            st->cmd_bright       = st->orig_bright;
            st->cmd_apply_bright = 1;
            st->cmd_restore      = 1;
            st->cmd_is_dual      = 1;
            st->cmd_seq++;
        }
        st->last_sent_upper  = -1;
        st->last_sent_lower  = -1;
        st->last_sent_bright = -1;
    } else {
        st->last_sent_upper   = -1;
        st->last_sent_lower   = -1;
        st->last_sent_bright  = -1;
        st->last_upper_tx_ms  = 0;
        st->last_lower_tx_ms  = 0;
        st->last_bright_tx_ms = 0;
        st->cmd_restore       = 0;
        st->cmd_apply_bright  = st->bright_sync ? 1 : 0;
    }
}

/* ---------------------- Minimal Localhost HTTP Server ---------------------- */

static int query_get_str(const char *query, const char *key, char *out, size_t out_sz) {
    if (!query || !key || !out || out_sz == 0) return 0;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            p += klen + 1;
            size_t i = 0;
            while (*p && *p != '&' && *p != ' ' && i + 1 < out_sz) {
                out[i++] = *p++;
            }
            out[i] = '\0';
            return 1;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static int query_get_int(const char *query, const char *key, int *out) {
    char buf[32];
    if (!query_get_str(query, key, buf, sizeof(buf))) return 0;
    *out = atoi(buf);
    return 1;
}

static void send_http(int fd, int code, const char *ctype, const char *body, size_t len) {
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Cache-Control: no-store\r\n"
        "Connection: close\r\n\r\n",
        code, code == 200 ? "OK" : "Bad Request", ctype, len);
    if (hlen > 0) (void)write(fd, hdr, (size_t)hlen);
    if (body && len > 0) (void)write(fd, body, len);
}

static const char INDEX_HTML[] =
"<!doctype html><html><head><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>luce — IONIQ 6 Ambient Sync</title><style>"
"body{font-family:system-ui,sans-serif;background:#0b101b;color:#e7eefc;margin:0;padding:18px;max-width:760px}"
"h1{font-size:22px;margin:0 0 12px}.row{display:flex;gap:8px;flex-wrap:wrap;margin:10px 0}"
"button{background:#1b263b;color:#e7eefc;border:1px solid #33486b;border-radius:10px;padding:9px 14px;font-size:14px;cursor:pointer}"
"button.on{background:#1888f8;border-color:#5bb4ff;font-weight:700}"
".card{background:#131b2c;border:1px solid #24334d;border-radius:14px;padding:14px;margin:12px 0}"
".bar{height:24px;border-radius:12px;margin:6px 0;transition:background .3s}.m{height:10px;background:#1e2c44;border-radius:6px;overflow:hidden}"
".m>div{height:100%;background:#18d8fc;transition:width .1s}pre{font-size:12px;color:#9bb0d3;overflow:auto}"
".warn{color:#ffb347;font-size:13px}"
"</style></head><body><h1>luce · IONIQ 6</h1>"
"<div class=card><div><b>Mode</b></div><div class=row>"
"<button id=m_dual onclick=\"setM('dual')\">Dual</button>"
"<button id=m_speed onclick=\"setM('speed')\">Speed</button>"
"<button id=m_music onclick=\"setM('music')\">Music</button>"
"<button id=m_charge onclick=\"setM('charge')\">Charge</button>"
"<button id=m_regen onclick=\"setM('regen')\">Regen/Accel</button>"
"<button id=m_off onclick=\"setM('off')\">Off (Restore)</button></div>"
"<div><b>BCM EEPROM Profile</b></div><div class=row>"
"<button id=p_safe onclick=\"setP('safe')\">Safe (2.0s)</button>"
"<button id=p_balanced onclick=\"setP('balanced')\">Balanced (1.0s)</button>"
"<button id=p_pulse onclick=\"setP('pulse')\">Pulse (0.4s)</button></div></div>"
"<div class=card><div>Upper (<span id=u_lbl>-</span>)</div><div id=u_bar class=bar></div>"
"<div>Lower (<span id=l_lbl>-</span>)</div><div id=l_bar class=bar></div>"
"<div>Speed: <b id=spd>0</b> km/h | SoC: <b id=soc>--</b> | Power: <b id=pwr>--</b> | Alert: <b id=al>none</b> | TX/hr: <b id=txh>0</b></div>"
"<div class=warn id=warn></div>"
"<div style='margin-top:8px'>Bass</div><div class=m><div id=mb></div></div>"
"<div style='margin-top:6px'>Energy</div><div class=m><div id=me></div></div></div>"
"<pre id=raw></pre><script>"
"function setM(m){fetch('/mode?set='+m).then(poll)}"
"function setP(p){fetch('/mode?profile='+p).then(poll)}"
"function poll(){fetch('/status').then(r=>r.json()).then(d=>{"
"['dual','speed','music','charge','regen','off'].forEach(x=>document.getElementById('m_'+x).className=d.mode===x?'on':'');"
"['safe','balanced','pulse'].forEach(x=>document.getElementById('p_'+x).className=d.profile===x?'on':'');"
"document.getElementById('u_bar').style.background=d.upper_hex;"
"document.getElementById('l_bar').style.background=d.lower_hex;"
"document.getElementById('u_lbl').textContent='#'+d.upper_idx+' '+d.upper_hex;"
"document.getElementById('l_lbl').textContent='#'+d.lower_idx+' '+d.lower_hex;"
"document.getElementById('spd').textContent=d.speed_kmh.toFixed(1);"
"document.getElementById('soc').textContent=d.ev_soc>=0?(d.ev_soc.toFixed(1)+'%'+(d.ev_charging?' CHG':'')):'--';"
"document.getElementById('pwr').textContent=d.ev_power_valid?(d.ev_power_kw+' kW'):'--';"
"document.getElementById('al').textContent=d.active_alert;"
"document.getElementById('txh').textContent=d.tx_last_hour+'/'+d.max_tx_per_hour;"
"document.getElementById('mb').style.width=Math.round(d.audio_bass*100)+'%';"
"document.getElementById('me').style.width=Math.round(d.audio_energy*100)+'%';"
"let w='';if(d.drive_link)w+='OEM Link to drive mode is ON. ';if(!d.eeprom_safe)w+='Pulse profile increases EEPROM writes.';"
"document.getElementById('warn').textContent=w;"
"document.getElementById('raw').textContent=JSON.stringify(d,null,2);});}"
"setInterval(poll,450);poll();</script></body></html>";

static void handle_http_client(int cfd, app_state_t *st, uint64_t t_ms) {
    char req[2048];
    ssize_t n = read(cfd, req, sizeof(req) - 1);
    if (n <= 0) { close(cfd); return; }
    req[n] = '\0';

    char method[16] = {0}, target[512] = {0};
    if (sscanf(req, "%15s %511s", method, target) != 2) {
        send_http(cfd, 400, "text/plain", "bad request\n", 12);
        close(cfd);
        return;
    }

    char *query = strchr(target, '?');
    if (query) *query++ = '\0';

    char body[3072];

    if (strcmp(target, "/cmd") == 0) {
        st->bridge_seen    = 1;
        st->bridge_last_ms = t_ms;
        int len = snprintf(body, sizeof(body),
            "{\"seq\":%llu,\"active\":%d,\"zone\":\"%s\",\"upper\":%d,\"lower\":%d,"
            "\"brightness\":%d,\"apply_bright\":%d,\"restore\":%d}\n",
            (unsigned long long)st->cmd_seq,
            st->cmd_active,
            st->cmd_is_dual ? "dual" : "single",
            st->cmd_upper,
            st->cmd_lower,
            st->cmd_bright,
            st->cmd_apply_bright,
            st->cmd_restore);
        send_http(cfd, 200, "application/json", body, (size_t)len);
    } else if (strcmp(target, "/report") == 0) {
        st->bridge_seen    = 1;
        st->bridge_last_ms = t_ms;
        int u = 0, l = 0, s = 0, b = 6, dl = 0, cm = 1;
        int has_u = query_get_int(query, "upper", &u);
        int has_l = query_get_int(query, "lower", &l);
        int has_s = query_get_int(query, "single", &s);
        int has_b = query_get_int(query, "bright", &b);
        if (query_get_int(query, "color_mode", &cm) && cm == 1) st->color_mode = 1;
        if (query_get_int(query, "drive_link", &dl)) st->drive_link = dl ? 1 : 0;
        if ((!st->orig_captured || (st->mode == MODE_OFF && has_b && b > 0)) && (has_u || has_s)) {
            if (has_b && b > 0) {
                st->orig_upper    = (has_u && u >= 0 && u < 64) ? u : ((has_s && s >= 0 && s < 64) ? s : 8);
                st->orig_lower    = (has_l && l >= 0 && l < 64) ? l : st->orig_upper;
                st->orig_single   = (has_s && s >= 0 && s < 64) ? s : st->orig_upper;
                st->orig_bright   = (b >= 1 && b <= 10) ? b : 6;
                st->orig_captured = 1;
            }
        }
        send_http(cfd, 200, "application/json", "{\"ok\":true}\n", 12);
    } else if (strcmp(target, "/mode") == 0) {
        char val[32];
        if (query_get_str(query, "profile", val, sizeof(val))) {
            if (strcmp(val, "safe") == 0) apply_profile(st, PROFILE_SAFE);
            else if (strcmp(val, "balanced") == 0) apply_profile(st, PROFILE_BALANCED);
            else if (strcmp(val, "pulse") == 0) apply_profile(st, PROFILE_PULSE);
        }
        int ival = 0;
        if (query_get_int(query, "min_ms", &ival) && ival >= 250 && ival <= 30000) {
            st->min_interval_ms = (uint64_t)ival;
        }
        if (query_get_int(query, "bright_sync", &ival)) {
            st->bright_sync = ival ? 1 : 0;
            st->cmd_apply_bright = st->bright_sync;
        }
        if (query_get_int(query, "auto_charge", &ival))   st->auto_charge = ival ? 1 : 0;
        if (query_get_int(query, "regen_overlay", &ival)) st->regen_overlay = ival ? 1 : 0;
        if (query_get_int(query, "alert_turn", &ival))    st->alert_turn = ival ? 1 : 0;
        if (query_get_int(query, "alert_bsm", &ival))     st->alert_bsm = ival ? 1 : 0;
        if (query_get_int(query, "alert_door", &ival))    st->alert_door = ival ? 1 : 0;
        if (query_get_int(query, "min_bright", &ival) && ival >= 1 && ival <= 10) st->min_bright = ival;
        if (query_get_int(query, "max_bright", &ival) && ival >= 1 && ival <= 10) st->max_bright = ival;
        if (query_get_str(query, "lang", val, sizeof(val))) {
            snprintf(st->lang, sizeof(st->lang), "%s", (strcmp(val, "en") == 0) ? "en" : "it");
        }
        if (query_get_str(query, "set", val, sizeof(val))) {
            if (strcmp(val, "off") == 0)         trigger_mode_change(st, MODE_OFF);
            else if (strcmp(val, "speed") == 0)  trigger_mode_change(st, MODE_SPEED);
            else if (strcmp(val, "music") == 0)  trigger_mode_change(st, MODE_MUSIC);
            else if (strcmp(val, "dual") == 0)   trigger_mode_change(st, MODE_DUAL);
            else if (strcmp(val, "charge") == 0) trigger_mode_change(st, MODE_CHARGE);
            else if (strcmp(val, "regen") == 0)  trigger_mode_change(st, MODE_REGEN);
        }
        save_settings(st);
        evaluate_lighting(st, t_ms);
        int len = snprintf(body, sizeof(body),
            "{\"ok\":true,\"lang\":\"%s\",\"mode\":\"%s\",\"profile\":\"%s\",\"min_interval_ms\":%llu,\"seq\":%llu}\n",
            st->lang, mode_name(st->mode), profile_name(st->profile),
            (unsigned long long)st->min_interval_ms, (unsigned long long)st->cmd_seq);
        send_http(cfd, 200, "application/json", body, (size_t)len);
    } else if (strcmp(target, "/settings") == 0 || strcmp(target, "/api/settings/lang") == 0) {
        char val[32];
        if (query_get_str(query, "lang", val, sizeof(val))) {
            snprintf(st->lang, sizeof(st->lang), "%s", (strcmp(val, "en") == 0) ? "en" : "it");
            save_settings(st);
        }
        int len = snprintf(body, sizeof(body), "{\"ok\":true,\"lang\":\"%s\"}\n", st->lang);
        send_http(cfd, 200, "application/json", body, (size_t)len);
    } else if (strcmp(target, "/sim") == 0) {
        int ival = 0;
        char sbuf[32];
        if (query_get_int(query, "clear", &ival) && ival) {
            st->sim_speed_active  = 0;
            st->sim_charge_active = 0;
            st->sim_power_active  = 0;
            st->sim_bsm_until_ms  = 0;
            st->sim_door_until_ms = 0;
            st->sim_turn_until_ms = 0;
            st->last_upper_tx_ms  = 0;
            st->last_lower_tx_ms  = 0;
        } else {
            if (query_get_str(query, "speed", sbuf, sizeof(sbuf))) {
                st->sim_speed_kmh     = (float)atof(sbuf);
                st->sim_speed_active  = 1;
                st->sim_charge_active = 0;
                st->sim_power_active  = 0;
            }
            if (query_get_int(query, "charging", &ival)) {
                st->sim_charge_active = ival ? 1 : 0;
                st->sim_dc            = 1;
            }
            if (query_get_str(query, "soc", sbuf, sizeof(sbuf))) {
                st->sim_soc = (float)atof(sbuf);
            }
            if (query_get_int(query, "power", &ival)) {
                st->sim_power_kw      = ival;
                st->sim_power_active  = 1;
                st->sim_charge_active = 0;
            }
            if (query_get_int(query, "bsm", &ival) && ival)  st->sim_bsm_until_ms  = t_ms + SIM_ALERT_HOLD_MS;
            if (query_get_int(query, "door", &ival) && ival) st->sim_door_until_ms = t_ms + SIM_ALERT_HOLD_MS;
            if (query_get_int(query, "turn", &ival) && ival) st->sim_turn_until_ms = t_ms + SIM_ALERT_HOLD_MS;
        }
        evaluate_lighting(st, t_ms);
        int len = snprintf(body, sizeof(body),
            "{\"ok\":true,\"speed_kmh\":%.1f,\"upper\":%d,\"lower\":%d,\"alert\":\"%s\",\"seq\":%llu}\n",
            st->speed_kmh, st->cmd_upper, st->cmd_lower, st->active_alert,
            (unsigned long long)st->cmd_seq);
        send_http(cfd, 200, "application/json", body, (size_t)len);
    } else if (strcmp(target, "/status") == 0) {
        const rgb8_t *lut = active_lut(st->cmd_is_dual ? 1 : st->color_mode);
        int ui = (st->cmd_upper >= 0 && st->cmd_upper < 64) ? st->cmd_upper : 8;
        int li = (st->cmd_lower >= 0 && st->cmd_lower < 64) ? st->cmd_lower : 15;
        char uhex[10], lhex[10];
        snprintf(uhex, sizeof(uhex), "#%02x%02x%02x", lut[ui].r, lut[ui].g, lut[ui].b);
        snprintf(lhex, sizeof(lhex), "#%02x%02x%02x", lut[li].r, lut[li].g, lut[li].b);
        int bridge_ok = st->bridge_seen && (t_ms - st->bridge_last_ms) < 3000;
        float out_soc = st->sim_charge_active ? st->sim_soc : st->ev_soc;
        int out_chg   = st->sim_charge_active ? 1 : st->ev_charging;
        int out_dc    = st->sim_charge_active ? st->sim_dc : st->ev_dc_charging;
        int out_p_ok  = st->sim_power_active ? 1 : st->ev_power_valid;
        int out_p_kw  = st->sim_power_active ? st->sim_power_kw : st->ev_power_kw;

        int len = snprintf(body, sizeof(body),
            "{\n"
            "  \"lang\": \"%s\",\n"
            "  \"mode\": \"%s\",\n"
            "  \"profile\": \"%s\",\n"
            "  \"color_mode\": %d,\n"
            "  \"eeprom_safe\": %s,\n"
            "  \"min_interval_ms\": %llu,\n"
            "  \"bright_sync\": %s,\n"
            "  \"auto_charge\": %s,\n"
            "  \"regen_overlay\": %s,\n"
            "  \"alert_turn\": %s,\n"
            "  \"alert_bsm\": %s,\n"
            "  \"alert_door\": %s,\n"
            "  \"speed_kmh\": %.1f,\n"
            "  \"speed_source\": \"%s\",\n"
            "  \"ev_soc\": %.1f,\n"
            "  \"ev_charging\": %s,\n"
            "  \"ev_dc_charging\": %s,\n"
            "  \"ev_charge_kw\": %.1f,\n"
            "  \"ev_power_kw\": %d,\n"
            "  \"ev_power_valid\": %s,\n"
            "  \"active_alert\": \"%s\",\n"
            "  \"turn_left\": %s,\n"
            "  \"turn_right\": %s,\n"
            "  \"bsm_warn\": %s,\n"
            "  \"door_open\": %s,\n"
            "  \"audio_active\": %s,\n"
            "  \"audio_frames_total\": %llu,\n"
            "  \"audio_energy\": %.3f,\n"
            "  \"audio_bass\": %.3f,\n"
            "  \"audio_mid\": %.3f,\n"
            "  \"audio_high\": %.3f,\n"
            "  \"beat\": %s,\n"
            "  \"upper_idx\": %d,\n"
            "  \"upper_hex\": \"%s\",\n"
            "  \"lower_idx\": %d,\n"
            "  \"lower_hex\": \"%s\",\n"
            "  \"brightness\": %d,\n"
            "  \"cmd_seq\": %llu,\n"
            "  \"bridge_connected\": %s,\n"
            "  \"orig_captured\": %s,\n"
            "  \"orig_upper\": %d,\n"
            "  \"orig_lower\": %d,\n"
            "  \"orig_bright\": %d,\n"
            "  \"drive_link\": %s,\n"
            "  \"bcm_seen\": %s,\n"
            "  \"bcm_bright\": %d,\n"
            "  \"tx_count_upper\": %llu,\n"
            "  \"tx_count_lower\": %llu,\n"
            "  \"tx_count_bright\": %llu,\n"
            "  \"tx_last_hour\": %d,\n"
            "  \"max_tx_per_hour\": %d,\n"
            "  \"tx_rate_limited\": %llu\n"
            "}\n",
            st->lang, mode_name(st->mode), profile_name(st->profile), st->color_mode,
            (st->min_interval_ms >= 1000) ? "true" : "false",
            (unsigned long long)st->min_interval_ms,
            st->bright_sync ? "true" : "false",
            st->auto_charge ? "true" : "false",
            st->regen_overlay ? "true" : "false",
            st->alert_turn ? "true" : "false",
            st->alert_bsm ? "true" : "false",
            st->alert_door ? "true" : "false",
            st->speed_kmh, st->speed_source ? st->speed_source : "none",
            out_soc,
            out_chg ? "true" : "false",
            out_dc ? "true" : "false",
            st->ev_charge_kw,
            out_p_kw,
            out_p_ok ? "true" : "false",
            st->active_alert ? st->active_alert : "none",
            st->turn_left ? "true" : "false",
            st->turn_right ? "true" : "false",
            st->bsm_warn ? "true" : "false",
            st->door_open ? "true" : "false",
            st->audio_active ? "true" : "false",
            (unsigned long long)st->audio_frames_total,
            st->energy_ema, st->bass_ema, st->mid_ema, st->high_ema,
            st->beat_flag ? "true" : "false",
            ui, uhex, li, lhex, st->cmd_bright,
            (unsigned long long)st->cmd_seq,
            bridge_ok ? "true" : "false",
            st->orig_captured ? "true" : "false",
            st->orig_upper, st->orig_lower, st->orig_bright,
            st->drive_link ? "true" : "false",
            st->bcm_seen ? "true" : "false", st->bcm_bright,
            (unsigned long long)st->tx_count_upper,
            (unsigned long long)st->tx_count_lower,
            (unsigned long long)st->tx_count_bright,
            hourly_tx_count(st, t_ms), st->max_tx_per_hour,
            (unsigned long long)st->tx_rate_limited);
        send_http(cfd, 200, "application/json", body, (size_t)len);
    } else if (strcmp(target, "/") == 0) {
        send_http(cfd, 200, "text/html; charset=utf-8", INDEX_HTML, sizeof(INDEX_HTML) - 1);
    } else {
        send_http(cfd, 404, "text/plain", "not found\n", 10);
    }

    close(cfd);
}

static int open_http_server(const char *bind_ip, int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = htons((uint16_t)port);
    if (inet_pton(AF_INET, bind_ip, &addr.sin_addr) != 1) {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    }
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(fd, 16) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void usage(const char *argv0) {
    fprintf(stderr,
        "Usage: %s [options]\n"
        "  --mode <off|speed|music|dual|charge|regen>  Initial mode (default: dual)\n"
        "  --profile <safe|balanced|pulse>             BCM EEPROM wear profile (default: safe)\n"
        "  --bright-sync <0|1>                         Modulate brightness too (default: 0)\n"
        "  --color-mode <0|1>                          Wheel LUT: 1=IONIQ 6 New HMC (default), 0=Legacy\n"
        "  --port <port>                               HTTP control/bridge port (default: 8790)\n"
        "  --bind <ip>                                 HTTP bind address (default: 127.0.0.1)\n"
        "  --can <ifname>                              Primary SocketCAN iface (default: can0)\n"
        "  --can1 <ifname>                             Optional I-CAN iface for hazard (default: can1)\n"
        "  --settings <path>                           Persistent settings file (default: /rw_data/luce/settings.conf)\n"
        "  --shm <path>                                PCM tap SHM path (default: %s)\n",
        argv0, AMBIENT_SHM_PATH);
}

int main(int argc, char **argv) {
    app_state_t st;
    memset(&st, 0, sizeof(st));
    snprintf(st.lang, sizeof(st.lang), "it");
    st.settings_path    = "/rw_data/luce/settings.conf";
    st.mode             = MODE_DUAL;
    st.color_mode       = 1;
    st.bright_sync      = 0;
    st.auto_charge      = 1;
    st.regen_overlay    = 1;
    st.alert_turn       = 1;
    st.alert_bsm        = 1;
    st.alert_door       = 1;
    st.min_bright       = 3;
    st.max_bright       = 10;
    st.speed_source     = "none";
    st.active_alert     = "none";
    st.ev_soc           = -1.0f;
    st.cmd_is_dual      = 1;
    st.cmd_upper        = 8;
    st.cmd_lower        = 15;
    st.cmd_bright       = 6;
    st.last_sent_upper  = -1;
    st.last_sent_lower  = -1;
    st.last_sent_bright = -1;
    st.agc_peak         = 0.10f;
    apply_profile(&st, PROFILE_SAFE);

    int port = DEFAULT_PORT;
    const char *bind_ip  = "127.0.0.1";
    const char *can_if   = "can0";
    const char *can1_if  = "can1";
    const char *shm_path = AMBIENT_SHM_PATH;

    /* Load persisted settings first, then let explicit CLI flags override */
    for (int i = 1; i < argc - 1; i++) {
        if (strcmp(argv[i], "--settings") == 0) {
            st.settings_path = argv[i + 1];
        }
    }
    load_settings(&st);

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
            const char *m = argv[++i];
            if (strcmp(m, "off") == 0)         st.mode = MODE_OFF;
            else if (strcmp(m, "speed") == 0)  st.mode = MODE_SPEED;
            else if (strcmp(m, "music") == 0)  st.mode = MODE_MUSIC;
            else if (strcmp(m, "dual") == 0)   st.mode = MODE_DUAL;
            else if (strcmp(m, "charge") == 0) st.mode = MODE_CHARGE;
            else if (strcmp(m, "regen") == 0)  st.mode = MODE_REGEN;
        } else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc) {
            const char *p = argv[++i];
            if (strcmp(p, "safe") == 0)          apply_profile(&st, PROFILE_SAFE);
            else if (strcmp(p, "balanced") == 0) apply_profile(&st, PROFILE_BALANCED);
            else if (strcmp(p, "pulse") == 0)    apply_profile(&st, PROFILE_PULSE);
        } else if (strcmp(argv[i], "--bright-sync") == 0 && i + 1 < argc) {
            st.bright_sync = atoi(argv[++i]) ? 1 : 0;
        } else if (strcmp(argv[i], "--color-mode") == 0 && i + 1 < argc) {
            st.color_mode = atoi(argv[++i]) ? 1 : 0;
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--bind") == 0 && i + 1 < argc) {
            bind_ip = argv[++i];
        } else if (strcmp(argv[i], "--can") == 0 && i + 1 < argc) {
            can_if = argv[++i];
        } else if (strcmp(argv[i], "--can1") == 0 && i + 1 < argc) {
            can1_if = argv[++i];
        } else if (strcmp(argv[i], "--settings") == 0 && i + 1 < argc) {
            st.settings_path = argv[++i];
        } else if (strcmp(argv[i], "--shm") == 0 && i + 1 < argc) {
            shm_path = argv[++i];
        } else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
    }

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int http_fd = open_http_server(bind_ip, port);
    if (http_fd < 0) {
        fprintf(stderr, "luced: failed to bind %s:%d: %s\n", bind_ip, port, strerror(errno));
        return 1;
    }

    st.shm = open_audio_shm(shm_path);
    int can0_fd = open_can_socket(can_if, 0);
    int can1_fd = open_can_socket(can1_if, 1);

#ifndef NO_DBUS
    DBusConnection *dbus_conn = dbus_try_connect();
#endif

    fprintf(stderr,
        "luced: started on %s:%d mode=%s profile=%s (%llums) shm=%s can0=%s can1=%s dbus=%s\n",
        bind_ip, port, mode_name(st.mode), profile_name(st.profile),
        (unsigned long long)st.min_interval_ms,
        st.shm ? "ok" : "none",
        can0_fd >= 0 ? can_if : "none",
        can1_fd >= 0 ? can1_if : "none",
#ifndef NO_DBUS
        dbus_conn ? "ok" : "pending"
#else
        "disabled"
#endif
    );
    fflush(stderr);

    while (!g_stop) {
        struct pollfd pfds[3];
        int nfds = 0;
        pfds[nfds].fd     = http_fd;
        pfds[nfds].events = POLLIN;
        nfds++;
        int can0_idx = -1, can1_idx = -1;
        if (can0_fd >= 0) {
            can0_idx = nfds;
            pfds[nfds].fd = can0_fd; pfds[nfds].events = POLLIN; nfds++;
        }
        if (can1_fd >= 0) {
            can1_idx = nfds;
            pfds[nfds].fd = can1_fd; pfds[nfds].events = POLLIN; nfds++;
        }

        int rc = poll(pfds, (nfds_t)nfds, TICK_MS);
        uint64_t t_ms = now_ms();

        if (rc > 0) {
            if (pfds[0].revents & POLLIN) {
                for (;;) {
                    int cfd = accept(http_fd, NULL, NULL);
                    if (cfd < 0) break;
                    handle_http_client(cfd, &st, t_ms);
                }
            }
            if (can0_idx >= 0 && (pfds[can0_idx].revents & POLLIN)) {
                poll_can_frames(can0_fd, 0, &st, t_ms);
            }
            if (can1_idx >= 0 && (pfds[can1_idx].revents & POLLIN)) {
                poll_can_frames(can1_fd, 1, &st, t_ms);
            }
        }

#ifndef NO_DBUS
        poll_dbus_signals(&dbus_conn, &st, t_ms);
#endif
        process_audio_dsp(&st, t_ms);
        evaluate_lighting(&st, t_ms);
    }

    close(http_fd);
    if (can0_fd >= 0) close(can0_fd);
    if (can1_fd >= 0) close(can1_fd);
#ifndef NO_DBUS
    if (dbus_conn) dbus_connection_unref(dbus_conn);
#endif
    if (st.shm) munmap(st.shm, sizeof(ambient_shm_t));
    fprintf(stderr, "luced: clean exit\n");
    return 0;
}
