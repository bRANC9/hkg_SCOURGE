/*
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/*
 * can_decode — see can_decode.h.  One table, no dependencies, no allocations:
 * it has to run in a static musl binary on a 4.1.27 vendor kernel.
 *
 * Where a layout comes from matters more than the layout itself:
 *   - "on-car" signals are byte offsets the battery daemon already acts on
 *     (packages/battery/SPEC.md §4.1, the 0x25D/0x036/0x3AA decodes in
 *     battery_daemon.c handle_frame()).
 *   - guess = true means the layout is inferred (the docs/05-sensors.md
 *     catalogue, or the byte the two factory binaries disagree on).
 */
#include "can_decode.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---------------- the tables ---------------- */

static const can_frame_def g_frames[] = {
    /* I-CAN: what the head unit can actually read off can0/can1. */
    { 0x036, false, "VCU_01 - READY / gear (VCU_GearPosSta)", "i-can", 8 },
    { 0x038, false, "VCU_02 - drive ready (VCU_RdySta)", "i-can", 8 },
    { 0x2FC, false, "BMS_10 - display SoC + minimum cell temperature", "i-can", 8 },
    { 0x25D, false, "BMS_04 - battery conditioning (EV_BatteryConditioning)", "i-can", 8 },
    { 0x237, false, "BMS_01 - BMS SoC / event alarm", "i-can", 8 },
    { 0x326, false, "OBC/EVSE - charge connector + charging state", "i-can", 8 },
    { 0x2AD, false, "precondition state (BMS preheat)", "m-can", 8 },
    { 0x2AE, false, "utility mode (VCU_UtilModeUsmSta)", "m-can", 8 },
    { 0x3AA, false, "CDM - charge door state", "m-can", 8 },
    { 0x594, false, "BMS - CR_Bms_Soc_Pc", "i-can", 8 },
    { 0x336, false, "VCRM_01 - display SoC + system fault", "i-can", 8 },
    { 0x1AB, false, "CLU_01 - vehicle speed (CLU_DisSpdVal)", "i-can", 8 },
    { 0x226, false, "CLU_02 - odometer / DTE", "i-can", 8 },
    { 0x50C, false, "CLU_DTE - distance to empty (CF_Clu_DTE)", "i-can", 8 },
    { 0x22C, false, "HCU - EV DTE km (HCU_EVModDTEKmVal)", "i-can", 8 },
    { 0x041, false, "TCU - gear selector display", "i-can", 8 },
    { 0x046, false, "HTCU - gear selector display", "i-can", 8 },
    { 0x42,  false, "DATC_01 - driver set temperature", "i-can", 8 },
    { 0x43,  false, "DATC_02 - defog / blower", "i-can", 8 },
    { 0x169, false, "ICU - 12V SoC / AVH", "i-can", 8 },
    { 0x549, false, "BAT_SNSR - 12V battery sensor state", "i-can", 8 },
    { 0x168, false, "BCM_01 - doors / trunk / hood open", "i-can", 8 },
    { 0x315, false, "BCM - door locks / switches", "i-can", 8 },
    { 0x318, false, "BCM - trunk / defog relay / folding mirrors", "i-can", 8 },
    { 0x1A0, false, "BCM - window actuator state", "i-can", 8 },
    { 0x323, false, "SEAT - seat heat / ventilation operation", "i-can", 8 },
    { 0x107, false, "SWRC - steering wheel heating", "i-can", 8 },
    { 0x411, false, "SWRC - seatbelt / washer switches", "i-can", 8 },
    { 0x3A1, false, "TPMS - tyre pressures", "i-can", 8 },
    { 0x333, false, "CHRG - slow charge target SoC / key-fob battery", "i-can", 8 },
    { 0x334, false, "CHRG - fast charge target SoC", "i-can", 8 },
    { 0x30B, false, "VCMS - charging status", "i-can", 8 },
    { 0x30C, false, "VCMS - charge power derating", "i-can", 8 },
    { 0x30E, false, "VCMS - V2G / V2L mode", "i-can", 8 },
    { 0x57F, false, "OBC - PD / EVSE ready", "i-can", 8 },
    { 0x200, false, "VCU - CF_Vcu_EvRdy / gear display", "i-can", 8 },

    /* External DBC candidates from Sterlingarcher2525/ioniq5-can.
     * These names/IDs are not confirmed on this Gen5W build, so the bus is
     * explicitly "dbc-candidate" and any numeric decode carries guess=true. */
    { 0x037, false, "DBC candidate: FRONT_MOTOR_STATUS", "dbc-candidate", 8 },
    { 0x065, false, "DBC candidate: Brake_Pedal", "dbc-candidate", 8 },
    { 0x2B5, false, "DBC candidate: Throttle_Pos", "dbc-candidate", 8 },
    { 0x418, false, "DBC candidate: Steering_Wheel_Heating", "dbc-candidate", 8 },
    { 0x435, false, "DBC candidate: VEH_SPEED", "dbc-candidate", 8 },
    { 0x438, false, "DBC candidate: RearLeft_Seat_Heating", "dbc-candidate", 8 },
    { 0x453, false, "DBC candidate: RearRight_Seat_Heating", "dbc-candidate", 8 },
    { 0x475, false, "DBC candidate: Passenger_Seat_Heating", "dbc-candidate", 8 },
    { 0x496, false, "DBC candidate: Driver_Seat_Heating", "dbc-candidate", 8 },
    /* The public DBC's DASHBOARD odometer is ID 0x7CE, not this car's 0x226.
     * Its declared start bits also exceed its declared 8-byte DLC, so keep raw. */
    { 0x7CE, false, "DBC candidate: DASHBOARD Odometer (raw only; layout invalid for DLC8)", "dbc-candidate", 8 },

    /* EV gateway mirrors: same value, different publisher. */
    { 0x55D, false, "EV GW - display SoC / charge remaining time", "ev-gw", 8 },
    { 0x56D, false, "EV GW - CR_Bms_EvEnergyCapa", "ev-gw", 8 },
    { 0x57D, false, "EV GW - cell type / charge schedule", "ev-gw", 8 },
    { 0x5D8, false, "EV GW - CF_Bms_StdCha / charge state", "ev-gw", 8 },
    /* 29-bit diagnostic: GDS SOH, unverified on this car. */
    { 0x1405502u, true, "GDS - xEV_Bms_GDS_SOH (unverified)", "i-can", 8 },
};

/*
 * Bit numbering is Intel/little-endian: bit index b lives in byte b/8 at bit
 * b%8, and later bits are more significant.  A byte-aligned 8-bit symbol is
 * therefore start = byte*8, len = 8 -- the same shape can_sniff reports.
 */
static const can_signal g_signals[] = {
    /* 0x2FC -- validated on the car (packages/battery/SPEC.md 4.1). */
    { 0x2FC, false, 56, 8, false, false, 0.5, 0.0, 1,
      "batt.soc_pct", "xEV_SocDis", "%", { NULL, NULL, NULL, NULL } },
    { 0x2FC, false, 16, 8, true, false, 1.0, 0.0, 0,
      "batt.min_temp_c", "m_nEVMinBattTempVal", "C", { NULL, NULL, NULL, NULL } },
    /* The factory CANService has a Gen2 variant on byte 4; kept as a separate
     * signal so one car run settles which byte this pack publishes. */
    { 0x2FC, false, 32, 8, true, true, 1.0, 0.0, 0,
      "batt.min_temp_c_gen2", "m_nEVMinBattTempVal", "C", { NULL, NULL, NULL, NULL } },

    /* 0x25D -- BMS_04, the real "heater active" source. Raw only: the vendor
     * QML maps 0..3 to Off/Preparing/Active/Requested but the order is not
     * confirmed, so no text is invented here. */
    { 0x25D, false, 46, 2, false, false, 1.0, 0.0, 0,
      "batt.conditioning", "EV_BatteryConditioning", "", { NULL, NULL, NULL, NULL } },

    /* 0x326 -- charge connector and charging state. */
    { 0x326, false, 26, 2, false, false, 1.0, 0.0, 0,
      "chrg.cable_state", "CHRG_StndChrgSta", "",
      { "none", "connected", "connected", "connected" } },
    { 0x326, false, 32, 2, false, false, 1.0, 0.0, 0,
      "chrg.charging_state", "CHRG_ChrgSta", "",
      { "idle", "charging", "charging", "charging" } },

    /* 0x036 -- gear.  The two factory binaries disagree on the byte:
     * AppHomeScreen data[3]&3, TmsRemoteApp data[4]&0xF.  Both are published,
     * the daemon's default (byte 4) is not marked as a guess. */
    { 0x036, false, 32, 4, false, false, 1.0, 0.0, 0,
      "vcu.gear_pos", "VCU_GearPosSta", "", { NULL, NULL, NULL, NULL } },
    { 0x036, false, 24, 2, false, true, 1.0, 0.0, 0,
      "vcu.gear_pos_alt", "VCU_GearPosSta", "", { NULL, NULL, NULL, NULL } },

    /* 0x038 -- (byte0 & 0x0F) == 0x04 means drive-ready. */
    { 0x038, false, 0, 4, false, false, 1.0, 0.0, 0,
      "vcu.ready_byte", "VCU_RdySta", "", { NULL, NULL, NULL, NULL } },
    /* 0x2AE -- byte 4 is 0x01 normally, 0x06 in utility mode. */
    { 0x2AE, false, 32, 8, false, false, 1.0, 0.0, 0,
      "vcu.utility_byte", "VCU_UtilModeUsmSta", "", { NULL, NULL, NULL, NULL } },
    /* 0x2AD -- (byte1 & 0x1F), the preheat state the battery daemon waits on. */
    { 0x2AD, false, 8, 5, false, false, 1.0, 0.0, 0,
      "batt.precond_state", "CF_Bms_PreCondSta", "", { NULL, NULL, NULL, NULL } },

    /* 0x3AA -- charge door module. */
    { 0x3AA, false, 33, 2, false, false, 1.0, 0.0, 0,
      "door.charge_state", "CDM_HS_OpnClsState", "",
      { "unknown", "open", "closed", "unknown" } },
    { 0x3AA, false, 36, 2, false, false, 1.0, 0.0, 0,
      "door.charge_warn", "CDM_HS_WarnSta", "", { NULL, NULL, NULL, NULL } },
    { 0x3AA, false, 38, 2, false, false, 1.0, 0.0, 0,
      "door.charge_opt", "CDM_HS_OptSta", "", { NULL, NULL, NULL, NULL } },

    /* Catalogue-only layout, not validated on the car. */
    { 0x1AB, false, 0, 16, false, true, 0.1, 0.0, 1,
      "veh.speed_kph", "CLU_DisSpdVal", "km/h", { NULL, NULL, NULL, NULL } },

    /* Candidate subset transcribed from the external DBC's little-endian,
     * in-bounds classic-CAN signals. All are deliberately guess=true until
     * checked against this car's raw frames. Motorola (@0), CAN-FD (>8-byte),
     * and out-of-bounds signals are kept raw rather than guessed here. */
    { 0x037, false, 24, 1, false, true, 1.0, 0.0, 0,
      "candidate.front_motor_clutch", "DBC: FRONT_MOTOR_CLUTCH_STATUS", "",
      { NULL, NULL, NULL, NULL } },
    { 0x065, false, 40, 16, false, true, 1.0, 0.0, 0,
      "candidate.brake_pedal_raw", "DBC: brake_pedal_pos", "",
      { NULL, NULL, NULL, NULL } },
    { 0x2B5, false, 48, 8, false, true, 1.0, 0.0, 0,
      "candidate.throttle_raw", "DBC: throttle_pos", "",
      { NULL, NULL, NULL, NULL } },
    { 0x418, false, 16, 8, false, true, 1.0, 0.0, 0,
      "candidate.steering_wheel_heat_raw", "DBC: Steering_Wheel_Heating_State", "",
      { NULL, NULL, NULL, NULL } },
    { 0x435, false, 56, 8, false, true, 1.0, 0.0, 0,
      "candidate.speed_kph_435", "DBC: Real_Vehicle_Speed", "km/h",
      { NULL, NULL, NULL, NULL } },
    { 0x438, false, 0, 8, false, true, 1.0, 0.0, 0,
      "candidate.rear_left_seat_heat_raw", "DBC: RearLeft_Seat_Heating_State", "",
      { NULL, NULL, NULL, NULL } },
    { 0x453, false, 0, 8, false, true, 1.0, 0.0, 0,
      "candidate.rear_right_seat_heat_raw", "DBC: RearRight_Seat_Heating_State", "",
      { NULL, NULL, NULL, NULL } },
    { 0x475, false, 0, 8, false, true, 1.0, 0.0, 0,
      "candidate.passenger_seat_heat_raw", "DBC: Passenger_Seat_Heating_State", "",
      { NULL, NULL, NULL, NULL } },
    { 0x496, false, 0, 8, false, true, 1.0, 0.0, 0,
      "candidate.driver_seat_heat_raw", "DBC: Driver_Seat_Heating_State", "",
      { NULL, NULL, NULL, NULL } },
};

/* ---------------- state ---------------- */

static can_id_state g_idmap[CAN_DEC_IDMAP];
static unsigned long long g_frames_total;

size_t can_signals(const can_signal **out)
{
    if (out) *out = g_signals;
    return sizeof g_signals / sizeof g_signals[0];
}

size_t can_frames(const can_frame_def **out)
{
    if (out) *out = g_frames;
    return sizeof g_frames / sizeof g_frames[0];
}

const can_frame_def *can_frame_lookup(uint32_t id, bool ext)
{
    for (size_t i = 0; i < sizeof g_frames / sizeof g_frames[0]; i++)
        if (g_frames[i].id == id && g_frames[i].ext == ext) return &g_frames[i];
    return NULL;
}

const can_signal *can_signal_by_name(const char *name)
{
    if (!name) return NULL;
    for (size_t i = 0; i < sizeof g_signals / sizeof g_signals[0]; i++)
        if (!strcmp(g_signals[i].name, name)) return &g_signals[i];
    return NULL;
}

void can_dec_reset(void)
{
    memset(g_idmap, 0, sizeof g_idmap);
    g_frames_total = 0;
}

can_id_state *can_id_find(uint32_t id, bool ext)
{
    for (size_t i = 0; i < CAN_DEC_IDMAP; i++)
        if (g_idmap[i].used && g_idmap[i].id == id && g_idmap[i].ext == ext)
            return &g_idmap[i];
    return NULL;
}

can_id_state *can_id_touch(uint32_t id, bool ext, const uint8_t *data,
                           uint8_t dlc, long long now_ms)
{
    can_id_state *s = can_id_find(id, ext);
    if (!s) {
        for (size_t i = 0; i < CAN_DEC_IDMAP; i++) {
            if (g_idmap[i].used) continue;
            s = &g_idmap[i];
            memset(s, 0, sizeof *s);
            s->used = true;
            s->id = id;
            s->ext = ext;
            s->first_ms = now_ms;
            break;
        }
    }
    if (!s) return NULL;            /* bus floods faster than the table grows */
    /* A truncated frame is a bus error, not news: overwriting the payload with
     * 3 bytes would drop every byte-aligned signal in the snapshot below its
     * dlc_min and the page would flicker to "unknown" on one bad frame.  Keep
     * the last good payload; staleness still ages it out. */
    const can_frame_def *def = can_frame_lookup(id, ext);
    if (def && dlc < def->dlc_min) return NULL;
    if (dlc > 8) dlc = 8;
    s->dlc = dlc;
    if (data && dlc) memcpy(s->data, data, dlc);
    s->count++;
    s->last_ms = now_ms;
    g_frames_total++;
    if (s->count > 1) {
        long long span = now_ms - s->first_ms;
        s->period_ms = span > 0 ? span / (long long)(s->count - 1) : 0;
    }
    return s;
}

size_t can_id_count(void)
{
    size_t n = 0;
    for (size_t i = 0; i < CAN_DEC_IDMAP; i++) if (g_idmap[i].used) n++;
    return n;
}

const can_id_state *can_id_at(size_t index)
{
    size_t n = 0;
    for (size_t i = 0; i < CAN_DEC_IDMAP; i++) {
        if (!g_idmap[i].used) continue;
        if (n == index) return &g_idmap[i];
        n++;
    }
    return NULL;
}

unsigned long long can_frames_total(void)
{
    return g_frames_total;
}

/* ---------------- decode ---------------- */

bool can_dec_bits(const uint8_t *data, uint8_t dlc, uint8_t start, uint8_t len,
                  bool sign, int64_t *out)
{
    if (!data || len == 0 || len > 32) return false;
    if ((start / 8u) + ((start % 8u) + len - 1u) / 8u >= dlc) return false;

    uint64_t value = 0;
    for (uint8_t i = 0; i < len; i++) {
        uint16_t bit = (uint16_t)(start + i);
        uint8_t byte = (uint8_t)(bit / 8u);
        uint8_t shift = (uint8_t)(bit % 8u);
        if ((data[byte] >> shift) & 1u) value |= (uint64_t)1 << i;
    }
    if (sign && len < 64 && ((value >> (len - 1)) & 1u)) {
        value |= ~(uint64_t)0 << len;
    }
    if (out) *out = sign ? (int64_t)value : (int64_t)value;
    return true;
}

bool can_signal_value(const can_signal *s, int64_t *raw, double *value)
{
    if (!s) return false;
    const can_id_state *st = can_id_find(s->id, s->ext);
    if (!st || st->dlc == 0) return false;
    const can_frame_def *def = can_frame_lookup(s->id, s->ext);
    if (def && st->dlc < def->dlc_min) return false;

    int64_t bits = 0;
    if (!can_dec_bits(st->data, st->dlc, s->start, s->len, s->sign, &bits))
        return false;
    if (raw) *raw = bits;
    if (value) *value = (double)bits * s->scale + s->offset;
    return true;
}

/* ---------------- JSON ---------------- */

void can_json_init(can_json *j, char *buf, size_t sz)
{
    j->base = buf;
    j->p = buf;
    j->left = sz;
    if (sz) buf[0] = '\0';
}

void can_json_add(can_json *j, const char *fmt, ...)
{
    if (!j || j->left <= 1) return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(j->p, j->left, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= j->left) {
        j->p += j->left - 1;
        j->left = 1;
        return;
    }
    j->p += (size_t)n;
    j->left -= (size_t)n;
}

size_t can_json_end(can_json *j)
{
    if (!j) return 0;
    if (j->left) j->p[0] = '\0';
    return (size_t)(j->p - j->base);
}

void can_frame_key(char *out, size_t n, uint32_t id, bool ext)
{
    if (!n) return;
    if (ext) snprintf(out, n, "%08X", id);
    else     snprintf(out, n, "%03X", id);
}

void can_json_escape(can_json *j, const char *s)
{
    if (!s) return;
    for (const char *p = s; *p; p++) {
        unsigned char ch = (unsigned char)*p;
        if (ch == '"' || ch == '\\') {
            can_json_add(j, "\\%c", ch);
        } else if (ch < 0x20) {
            can_json_add(j, "\\u%04x", ch);
        } else {
            can_json_add(j, "%c", ch);
        }
    }
}

static void json_hex_data(can_json *j, const can_id_state *st)
{
    for (uint8_t i = 0; i < st->dlc; i++)
        can_json_add(j, i ? " %02x" : "%02x", st->data[i]);
}

static int clamp_decimals(int d)
{
    if (d < 0) return 0;
    if (d > 6) return 6;
    return d;
}

static const char *label_for(const can_signal *s, int64_t raw)
{
    if (raw < 0 || raw >= CAN_DEC_LABELS) return NULL;
    const char *label = s->labels[raw];
    if (!label || !label[0]) return NULL;
    return label;
}

static void emit_signal(can_json *j, const can_signal *s, long long now_ms,
                        long long stale_ms, bool *first)
{
    int64_t raw = 0;
    double value = 0.0;
    if (!can_signal_value(s, &raw, &value)) return;

    const can_id_state *st = can_id_find(s->id, s->ext);
    long long age = st ? now_ms - st->last_ms : -1;
    if (age < 0) age = 0;
    char key[16];
    can_frame_key(key, sizeof key, s->id, s->ext);

    can_json_add(j, "%s\"", *first ? "" : ",");
    *first = false;
    can_json_escape(j, s->name);
    can_json_add(j, "\":{\"v\":%.*f,\"raw\":%lld,\"unit\":\"", clamp_decimals(s->decimals),
                 value, (long long)raw);
    can_json_escape(j, s->unit);
    const char *label = label_for(s, raw);
    if (label) {
        can_json_add(j, "\",\"text\":\"");
        can_json_escape(j, label);
    }
    can_json_add(j, "\",\"src\":\"");
    can_json_escape(j, s->src);
    can_json_add(j, "\",\"frame\":\"%s\",\"age_ms\":%lld,\"stale\":%s,"
                    "\"guess\":%s}",
                 key, age,
                 (stale_ms > 0 && age > stale_ms) ? "true" : "false",
                 s->guess ? "true" : "false");
}

size_t can_dec_snapshot(char *buf, size_t sz, long long now_ms,
                        long long stale_ms, const char *iface)
{
    can_json j;
    can_json_init(&j, buf, sz);
    can_json_add(&j, "{\"ok\":%s,\"ts_ms\":%lld,\"stale_ms\":%lld,\"iface\":\"",
                 g_frames_total ? "true" : "false", now_ms, stale_ms);
    can_json_escape(&j, iface ? iface : "");
    can_json_add(&j, "\",\"frames_total\":%llu,\"ids\":%zu,\"signals\":{",
                 g_frames_total, can_id_count());

    bool first = true;
    for (size_t i = 0; i < sizeof g_signals / sizeof g_signals[0]; i++)
        emit_signal(&j, &g_signals[i], now_ms, stale_ms, &first);

    can_json_add(&j, "},\"frames\":{");
    first = true;
    for (size_t i = 0; i < sizeof g_frames / sizeof g_frames[0]; i++) {
        const can_frame_def *def = &g_frames[i];
        const can_id_state *st = can_id_find(def->id, def->ext);
        if (!st) continue;
        char key[16];
        can_frame_key(key, sizeof key, def->id, def->ext);
        long long age = now_ms - st->last_ms;
        if (age < 0) age = 0;

        can_json_add(&j, "%s\"%s\":{\"name\":\"", first ? "" : ",", key);
        first = false;
        can_json_escape(&j, def->name);
        can_json_add(&j, "\",\"bus\":\"");
        can_json_escape(&j, def->bus);
        can_json_add(&j, "\",\"dlc\":%u,\"count\":%lu,\"period_ms\":%lld,"
                         "\"age_ms\":%lld,\"stale\":%s,\"data\":\"",
                     (unsigned)st->dlc, st->count, (long long)st->period_ms, age,
                     (stale_ms > 0 && age > stale_ms) ? "true" : "false");
        json_hex_data(&j, st);
        can_json_add(&j, "\",\"signals\":[");
        bool first_sig = true;
        for (size_t k = 0; k < sizeof g_signals / sizeof g_signals[0]; k++) {
            const can_signal *s = &g_signals[k];
            if (s->id != def->id || s->ext != def->ext) continue;
            can_json_add(&j, "%s\"", first_sig ? "" : ",");
            first_sig = false;
            can_json_escape(&j, s->name);
            can_json_add(&j, "\"");
        }
        can_json_add(&j, "]}");
    }
    can_json_add(&j, "}}\n");
    return can_json_end(&j);
}

size_t can_dec_schema(char *buf, size_t sz)
{
    can_json j;
    can_json_init(&j, buf, sz);
    can_json_add(&j, "{\"ok\":true,\"signals\":[");
    for (size_t i = 0; i < sizeof g_signals / sizeof g_signals[0]; i++) {
        const can_signal *s = &g_signals[i];
        char key[16];
        can_frame_key(key, sizeof key, s->id, s->ext);
        can_json_add(&j, "%s{\"name\":\"", i ? "," : "");
        can_json_escape(&j, s->name);
        can_json_add(&j, "\",\"frame\":\"%s\",\"start\":%u,\"len\":%u,"
                         "\"sign\":%s,\"scale\":%g,\"offset\":%g,\"decimals\":%d,"
                         "\"unit\":\"",
                     key, (unsigned)s->start, (unsigned)s->len,
                     s->sign ? "true" : "false", s->scale, s->offset, s->decimals);
        can_json_escape(&j, s->unit);
        can_json_add(&j, "\",\"src\":\"");
        can_json_escape(&j, s->src);
        can_json_add(&j, "\",\"guess\":%s,\"labels\":[",
                     s->guess ? "true" : "false");
        bool first = true;
        for (int k = 0; k < CAN_DEC_LABELS; k++) {
            can_json_add(&j, "%s", first ? "" : ",");
            first = false;
            if (!s->labels[k] || !s->labels[k][0]) {
                can_json_add(&j, "null");
            } else {
                can_json_add(&j, "\"");
                can_json_escape(&j, s->labels[k]);
                can_json_add(&j, "\"");
            }
        }
        can_json_add(&j, "]}");
    }
    can_json_add(&j, "],\"frames\":[");
    for (size_t i = 0; i < sizeof g_frames / sizeof g_frames[0]; i++) {
        const can_frame_def *def = &g_frames[i];
        char key[16];
        can_frame_key(key, sizeof key, def->id, def->ext);
        can_json_add(&j, "%s{\"id\":\"%s\",\"ext\":%s,\"name\":\"", i ? "," : "",
                     key, def->ext ? "true" : "false");
        can_json_escape(&j, def->name);
        can_json_add(&j, "\",\"bus\":\"");
        can_json_escape(&j, def->bus);
        can_json_add(&j, "\",\"dlc_min\":%u}", (unsigned)def->dlc_min);
    }
    can_json_add(&j, "]}\n");
    return can_json_end(&j);
}

size_t can_dec_idmap(char *buf, size_t sz, long long now_ms, bool unknowns_only)
{
    can_json j;
    can_json_init(&j, buf, sz);

    size_t total = can_id_count();
    size_t unknown = 0;
    for (size_t i = 0; i < total; i++) {
        const can_id_state *st = can_id_at(i);
        if (st && !can_frame_lookup(st->id, st->ext)) unknown++;
    }

    can_json_add(&j, "{\"ok\":true,\"ts_ms\":%lld,\"ids\":%zu,\"unknown\":%zu,"
                     "\"frames\":[", now_ms, total, unknown);
    bool first = true;
    for (size_t i = 0; i < total; i++) {
        const can_id_state *st = can_id_at(i);
        if (!st) continue;
        const can_frame_def *def = can_frame_lookup(st->id, st->ext);
        if (unknowns_only && def) continue;
        char key[16];
        can_frame_key(key, sizeof key, st->id, st->ext);
        long long age = now_ms - st->last_ms;
        if (age < 0) age = 0;
        can_json_add(&j, "%s{\"id\":\"%s\",\"ext\":%s,\"decoded\":%s,\"name\":\"",
                     first ? "" : ",", key, st->ext ? "true" : "false",
                     def ? "true" : "false");
        if (def) can_json_escape(&j, def->name);
        else     can_json_add(&j, "UNKNOWN");
        can_json_add(&j, "\",\"bus\":\"");
        can_json_escape(&j, def ? def->bus : "");
        can_json_add(&j, "\",\"count\":%lu,\"dlc\":%u,\"period_ms\":%lld,"
                         "\"age_ms\":%lld,\"data\":\"",
                     st->count, (unsigned)st->dlc, (long long)st->period_ms, age);
        json_hex_data(&j, st);
        can_json_add(&j, "\"}");
        first = false;
    }
    can_json_add(&j, "]}\n");
    return can_json_end(&j);
}
