/*
 * SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/*
 * can_decode — the single I-CAN decode table for every SCOURGE page.
 *
 * Why this exists: the battery daemon decodes four frames, the ambient page
 * one, and nothing else can see the bus at all.  Everything the car publishes
 * that we already know by name (docs/05-sensors.md, the vendor QML models and
 * the factory CANService strings) lives here once, so a page reads a named
 * signal instead of re-deriving a byte offset.
 *
 * Honesty rules baked into the data:
 *   - guess = true means the byte/bit layout is NOT validated on the car yet.
 *     The catalogue gave us names and IDs, rarely layouts; a guess is marked
 *     so nobody builds a safety interlock on it.
 *   - a signal only exists in the snapshot when its frame was actually seen
 *     and long enough.  A missing signal is "unknown", never 0.
 *   - the frame table names frames we cannot decode yet on purpose: a probe
 *     report that says "BCM_01 doors" instead of "UNKNOWN" is already useful.
 */
#ifndef CAN_DECODE_H
#define CAN_DECODE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CAN_DEC_LABELS 4
#define CAN_DEC_IDMAP 512
#define CAN_DEC_TRACE 512

/* One CAN id we have a use for. */
typedef struct {
    uint32_t id;
    bool ext;
    const char *name;    /* frame name from the vendor map, or our own */
    const char *bus;     /* "i-can", "m-can", "ev-gw" */
    uint8_t dlc_min;     /* shortest frame we accept for this id */
} can_frame_def;

/* One named value inside a frame. */
typedef struct {
    uint32_t id;
    bool ext;
    uint8_t start;       /* payload bit index: bit0 = byte0 bit0, Intel order */
    uint8_t len;         /* bit length, 1..32 */
    bool sign;
    bool guess;
    double scale;
    double offset;
    int decimals;
    const char *name;    /* stable JSON key, e.g. "batt.min_temp_c" */
    const char *src;     /* vendor signal name, e.g. "xEV_SocDis" */
    const char *unit;
    /* Optional value labels; an empty/NULL slot emits no text. */
    const char *labels[CAN_DEC_LABELS];
} can_signal;

/* Per-id bookkeeping: what we last saw, how often, and when. */
typedef struct {
    bool used;
    uint32_t id;
    bool ext;
    uint8_t dlc;
    uint8_t data[8];
    unsigned long count;
    long long first_ms;
    long long last_ms;
    long long period_ms;
} can_id_state;

size_t can_signals(const can_signal **out);
size_t can_frames(const can_frame_def **out);
const can_frame_def *can_frame_lookup(uint32_t id, bool ext);
const can_signal *can_signal_by_name(const char *name);

void can_dec_reset(void);
can_id_state *can_id_find(uint32_t id, bool ext);
can_id_state *can_id_touch(uint32_t id, bool ext, const uint8_t *data,
                           uint8_t dlc, long long now_ms);
size_t can_id_count(void);
const can_id_state *can_id_at(size_t index);
unsigned long long can_frames_total(void);

bool can_dec_bits(const uint8_t *data, uint8_t dlc, uint8_t start, uint8_t len,
                  bool sign, int64_t *out);
bool can_signal_value(const can_signal *s, int64_t *raw, double *value);

/* JSON.  All three writers are deterministic: same input, same bytes. */
size_t can_dec_snapshot(char *buf, size_t sz, long long now_ms,
                        long long stale_ms, const char *iface);
size_t can_dec_schema(char *buf, size_t sz);
size_t can_dec_idmap(char *buf, size_t sz, long long now_ms, bool unknowns_only);

/* Frame key used in every JSON document: "2FC" or "18DAF110". */
void can_frame_key(char *out, size_t n, uint32_t id, bool ext);

/* Small JSON emit helper shared with cand.c: bounded, never overruns, and
 * returns the number of bytes actually written. */
typedef struct {
    char *base;
    char *p;
    size_t left;
} can_json;

void can_json_init(can_json *j, char *buf, size_t sz);
/* JSON string body escaper (quotes, backslashes, control chars). */
void can_json_escape(can_json *j, const char *s);
void can_json_add(can_json *j, const char *fmt, ...);
size_t can_json_end(can_json *j);

#endif /* CAN_DECODE_H */
