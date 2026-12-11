// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later).
#ifndef AMBIENT_PALETTE_H
#define AMBIENT_PALETTE_H

#include <stdint.h>

typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} rgb8_t;

/*
 * Exact 64-entry IONIQ 6 "New HMC" custom ambient light wheel (color_mode == 1),
 * extracted directly from AppSetup .rodata (LUT_9f3ca0) and verified bit-for-bit
 * against live CAN 0x4AD / 0x05F TX frames on the Gen5W_L VM.
 *
 *   0.. 5: Pale Mint -> Aqua Mint
 *   6.. 8: Electric Cyan -> Ice Blue
 *   9..15: Sky Blue -> Deep Electric Cobalt
 *  16..24: Deep Indigo -> Royal Purple
 *  25..32: Vivid Violet -> Neon Magenta
 *  33..42: Hot Pink -> Ruby Crimson
 *  43..48: Track Red -> Fiery Red-Orange
 *  49..63: Coral -> Warm Sunset Amber -> Champagne Gold
 */
static const rgb8_t LUT_NEW_HMC_64[64] = {
    {247, 255, 182}, {230, 254, 186}, {210, 255, 188}, {175, 254, 191},
    {119, 254, 196}, { 58, 255, 198}, { 10, 255, 235}, {  0, 217, 245},
    {  0, 180, 255}, {  0, 161, 255}, {  0, 140, 255}, {  0, 125, 255},
    {  0, 115, 254}, {  0,  99, 255}, {  0,  85, 255}, {  0,  62, 255},
    { 25,   0, 255}, { 55,   0, 255}, { 81,   0, 255}, {100,   0, 255},
    {109,  42, 255}, {122,  52, 255}, {125,  25, 255}, {128,   0, 255},
    {130,   0, 255}, {143,   0, 255}, {156,   0, 255}, {167,   0, 255},
    {176,   0, 255}, {195,   0, 254}, {205,   0, 254}, {232,   0, 254},
    {255,   0, 241}, {255,   0, 195}, {255,   0, 158}, {255,   0, 137},
    {255,   0, 117}, {255,   0, 111}, {255,   0, 106}, {255,   0, 101},
    {254,   0,  95}, {255,   0,  72}, {254,   0,  58}, {254,   0,  30},
    {255,   3,  10}, {254,  34,   0}, {255,  48,  23}, {255,  60,  42},
    {255,  65,  49}, {255,  73,  73}, {255,  88,  88}, {255,  96, 106},
    {255, 107, 116}, {255, 113, 113}, {255, 125, 115}, {255, 137, 107},
    {255, 148, 119}, {255, 160, 111}, {255, 172, 113}, {255, 177, 108},
    {255, 191, 123}, {254, 207, 138}, {255, 216, 147}, {254, 237, 165}
};

/*
 * Legacy Gen5W_L 64-entry custom wheel (color_mode == 0), extracted from
 * AppSetup .rodata (LUT_9f39a0), used automatically if a car reports mode 0.
 */
static const rgb8_t LUT_LEGACY_64[64] = {
    {255,  50,  29}, {255,  68,  35}, {255,  80,  39}, {255, 105,  48},
    {255, 120,  53}, {255, 143,  62}, {255, 166,  70}, {255, 195,  88},
    {255, 205, 118}, {255, 218, 158}, {255, 232, 200}, {255, 243, 230},
    {255, 255, 255}, {246, 255, 246}, {233, 255, 221}, {220, 255, 188},
    {202, 252, 147}, {166, 226,  91}, {168, 243,  98}, {149, 235,  98},
    {132, 229,  98}, {117, 223,  98}, {104, 221,  98}, { 93, 222, 105},
    { 81, 225, 118}, { 71, 231, 133}, { 62, 238, 152}, { 53, 245, 169},
    { 44, 250, 189}, { 37, 250, 207}, { 30, 250, 225}, { 25, 250, 237},
    { 20, 250, 249}, { 16, 244, 252}, { 16, 230, 252}, { 16, 210, 252},
    { 16, 187, 252}, { 16, 163, 252}, { 16, 138, 252}, { 16, 111, 252},
    { 16,  89, 248}, { 16,  67, 244}, { 16,  46, 242}, { 16,  32, 239},
    { 33,  28, 239}, { 47,  28, 239}, { 64,  28, 239}, { 82,  28, 239},
    {100,  28, 239}, {120,  28, 239}, {136,  29, 239}, {155,  33, 239},
    {169,  35, 239}, {183,  35, 234}, {193,  33, 224}, {204,  31, 210},
    {213,  27, 192}, {221,  23, 174}, {228,  19, 153}, {235,  14, 153},
    {239,  10, 116}, {246,   6,  96}, {250,   4,  81}, {254,   1,  69}
};

static inline const rgb8_t *active_lut(int color_mode) {
    return (color_mode == 0) ? LUT_LEGACY_64 : LUT_NEW_HMC_64;
}

static inline int nearest_lut_idx(rgb8_t target, const rgb8_t *lut) {
    int best = 0;
    int best_d = 99999999;
    for (int i = 0; i < 64; i++) {
        int dr = (int)lut[i].r - (int)target.r;
        int dg = (int)lut[i].g - (int)target.g;
        int db = (int)lut[i].b - (int)target.b;
        int d = dr * dr + dg * dg + db * db;
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

/* Convert a canonical New-HMC index into the active car's wheel index */
static inline int map_hmc_idx(int hmc_idx, int color_mode) {
    if (hmc_idx < 0) hmc_idx = 0;
    if (hmc_idx > 63) hmc_idx = 63;
    if (color_mode != 0) return hmc_idx;
    return nearest_lut_idx(LUT_NEW_HMC_64[hmc_idx], LUT_LEGACY_64);
}

/*
 * Curated IONIQ 6 speed gradient (0 -> 165+ km/h) in canonical New HMC indices:
 * Calm Ice Blue -> Electric Cyan -> Aqua Mint -> Ocean Blue -> Cobalt ->
 * Indigo -> Royal Violet -> Neon Magenta -> Hot Crimson -> Fiery Red-Orange -> Track Red
 */
static const uint8_t SPEED_GRADIENT_HMC[] = {
     8, /*   0 km/h: Calm Ice Blue     (  0, 180, 255) */
     6, /*  15 km/h: Electric Cyan     ( 10, 255, 235) */
     5, /*  30 km/h: Aqua Mint         ( 58, 255, 198) */
    12, /*  45 km/h: Ocean Blue        (  0, 115, 254) */
    15, /*  60 km/h: Deep Cobalt       (  0,  62, 255) */
    18, /*  75 km/h: Electric Indigo   ( 81,   0, 255) */
    25, /*  90 km/h: Royal Violet      (143,   0, 255) */
    31, /* 105 km/h: Neon Magenta      (232,   0, 254) */
    36, /* 120 km/h: Hot Rose Crimson  (255,   0, 117) */
    42, /* 135 km/h: Ruby Red          (254,   0,  58) */
    45, /* 150 km/h: Fiery Orange-Red  (254,  34,   0) */
    43  /* 165+km/h: Track Red         (254,   0,  30) */
};
#define SPEED_GRADIENT_LEN ((int)(sizeof(SPEED_GRADIENT_HMC) / sizeof(SPEED_GRADIENT_HMC[0])))

static inline int speed_to_color_idx(float speed_kmh, int color_mode) {
    if (speed_kmh < 0.0f) speed_kmh = 0.0f;
    int band = (int)(speed_kmh / 15.0f);
    if (band >= SPEED_GRADIENT_LEN) band = SPEED_GRADIENT_LEN - 1;
    return map_hmc_idx((int)SPEED_GRADIENT_HMC[band], color_mode);
}

/* Complementary lower-strip accent when in dual mode with silent audio / radio */
static inline int speed_to_accent_idx(float speed_kmh, int color_mode) {
    int hmc = 15;                     /* Deep Cobalt (0, 62, 255) */
    if (speed_kmh >= 125.0f) hmc = 41; /* Crimson Glow (255, 0, 72) */
    else if (speed_kmh >= 90.0f) hmc = 28; /* Vivid Violet (176, 0, 255) */
    else if (speed_kmh >= 45.0f) hmc = 7;  /* Cyan Accent (0, 217, 245) */
    return map_hmc_idx(hmc, color_mode);
}

static inline int speed_to_brightness(float speed_kmh, int min_b, int max_b) {
    if (min_b < 1) min_b = 1;
    if (max_b > 10) max_b = 10;
    if (min_b > max_b) min_b = max_b;
    float t = speed_kmh / 140.0f;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    int b = min_b + (int)(t * (float)(max_b - min_b) + 0.5f);
    if (b < min_b) b = min_b;
    if (b > max_b) b = max_b;
    return b;
}

/*
 * Map musical spectral balance + energy (normalized 0..1) into vivid
 * IONIQ 6 New-HMC color indices:
 *   - Heavy bass drop / kick       -> Track Red / Crimson (43, 41)
 *   - Bass-heavy groove            -> Hot Pink / Neon Magenta / Royal Purple (35, 31, 24)
 *   - Bright treble / airy synth   -> Electric Cyan / Aqua Mint / Sunset Gold (6, 5, 60)
 *   - Balanced melodic / vocal     -> Indigo / Ocean Blue / Ice Blue (17, 12, 8)
 */
static inline int music_to_color_idx(float energy, float bass_n, float mid_n,
                                     float high_n, int beat, int color_mode) {
    float sum = bass_n + mid_n + high_n + 1e-4f;
    float bass_share = bass_n / sum;
    float high_share = high_n / sum;
    int hmc;

    if (beat && energy > 0.52f && bass_share > 0.40f) {
        hmc = (energy > 0.75f) ? 43 : 41; /* Track Red / Crimson punch */
    } else if (bass_share > 0.45f) {
        if (energy > 0.65f) hmc = 35;      /* Hot Pink */
        else if (energy > 0.38f) hmc = 31; /* Neon Magenta */
        else hmc = 24;                     /* Royal Purple */
    } else if (high_share > 0.35f) {
        if (energy > 0.65f) hmc = 60;      /* Warm Sunset Gold */
        else if (energy > 0.38f) hmc = 5;  /* Aqua Mint */
        else hmc = 6;                      /* Electric Cyan */
    } else {
        if (energy > 0.68f) hmc = 26;      /* Vivid Violet */
        else if (energy > 0.45f) hmc = 17; /* Electric Indigo */
        else if (energy > 0.25f) hmc = 11; /* Sky Cobalt */
        else hmc = 8;                      /* Calm Ice Blue */
    }
    return map_hmc_idx(hmc, color_mode);
}

/*
 * Charging Progress Glow by HV Battery SoC % (0..100%):
 *   0..19%: Track Red        (43)
 *  20..39%: Warm Coral-Red   (48)
 *  40..54%: Warm Amber Gold  (60)
 *  55..74%: Electric Cyan    ( 7)
 *  75..87%: Aqua Mint        ( 5)
 *  88..100%: Vivid Green-Mint( 3)
 */
static inline int charge_soc_to_color_idx(float soc_pct, int color_mode) {
    int hmc;
    if (soc_pct < 20.0f)      hmc = 43;
    else if (soc_pct < 40.0f) hmc = 48;
    else if (soc_pct < 55.0f) hmc = 60;
    else if (soc_pct < 75.0f) hmc = 7;
    else if (soc_pct < 88.0f) hmc = 5;
    else                      hmc = 3;
    return map_hmc_idx(hmc, color_mode);
}

/*
 * Live EV Regen / Acceleration Visualizer from MG1 + MG2 signed power (kW):
 *  <= -65 kW : Heavy Regen      -> Vivid Mint Green  ( 4)
 *  <= -20 kW : Moderate Regen   -> Aqua Green        ( 5)
 *  -19..+34  : Coast / Cruise   -> Calm Ice Blue     ( 8)
 *  +35..+99  : Brisk Accel      -> Deep Cobalt       (15)
 * +100..+159 : Hard Accel       -> Neon Magenta      (31)
 * +160..+199 : Sport Pull       -> Fiery Orange-Red  (45)
 * >= +200 kW : Full Send        -> Track Red         (43)
 */
static inline int power_kw_to_color_idx(int power_kw, int color_mode) {
    int hmc;
    if (power_kw <= -65)      hmc = 4;
    else if (power_kw <= -20) hmc = 5;
    else if (power_kw < 35)   hmc = 8;
    else if (power_kw < 100)  hmc = 15;
    else if (power_kw < 160)  hmc = 31;
    else if (power_kw < 200)  hmc = 45;
    else                      hmc = 43;
    return map_hmc_idx(hmc, color_mode);
}

static inline int lut_distance_sq(int idx_a, int idx_b, int color_mode) {
    if (idx_a < 0 || idx_a > 63 || idx_b < 0 || idx_b > 63) return 999999;
    const rgb8_t *lut = active_lut(color_mode);
    int dr = (int)lut[idx_a].r - (int)lut[idx_b].r;
    int dg = (int)lut[idx_a].g - (int)lut[idx_b].g;
    int db = (int)lut[idx_a].b - (int)lut[idx_b].b;
    return dr * dr + dg * dg + db * db;
}

#endif /* AMBIENT_PALETTE_H */
