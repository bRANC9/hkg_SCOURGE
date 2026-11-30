/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Offline-only Gen5W MICOM byte encoders. See aa_cluster.h for evidence and
 * boundary: this file never sends data to the car.
 */
#include "aa_cluster.h"

#include <stdbool.h>
#include <string.h>

typedef struct {
    uint32_t aa_maneuver;
    uint8_t near_type;
    uint8_t far_type;
    uint8_t direction;
} aa_cluster_maneuver;

static const aa_cluster_maneuver k_maneuvers[] = {
    {5u, 0x0Du, 0x47u, 0x2Au},  /* slight left */
    {7u, 0x0Du, 0x46u, 0x24u},  /* left */
    {9u, 0x0Du, 0x45u, 0x1Eu},  /* sharp left */
    {6u, 0x0Du, 0x42u, 0x06u},  /* slight right */
    {8u, 0x0Du, 0x43u, 0x0Cu},  /* right */
    {10u, 0x0Du, 0x44u, 0x12u}, /* sharp right */
    {11u, 0x1Fu, 0x48u, 0x24u}, /* left U-turn */
    {25u, 0x19u, 0xAEu, 0x24u}, /* left fork */
    {26u, 0x19u, 0xADu, 0x0Cu}, /* right fork */
    {36u, 0x0Du, 0x41u, 0x00u}, /* straight */
};

static aa_cluster_status frame_begin(uint16_t id, const uint8_t data[8], uint8_t *out,
                                     size_t cap, size_t *out_len)
{
    if (data == NULL || out == NULL || out_len == NULL)
        return AA_CLUSTER_ERR_ARGUMENT;
    if (cap < AA_CLUSTER_CAN_FRAME_LEN)
        return AA_CLUSTER_ERR_BUFFER;
    out[0] = (uint8_t)(id >> 8);
    out[1] = (uint8_t)(id & 0xFFu);
    out[2] = 8u;
    memcpy(out + 3u, data, 8u);
    *out_len = AA_CLUSTER_CAN_FRAME_LEN;
    return AA_CLUSTER_OK;
}

static aa_cluster_status distance_fields(int64_t meters, uint32_t km_threshold,
                                         uint16_t *whole, uint8_t *unit, uint8_t *tenth)
{
    uint64_t value;

    if (meters < 0 || whole == NULL || unit == NULL || tenth == NULL)
        return AA_CLUSTER_ERR_RANGE;
    if ((uint64_t)meters > 100000000u)
        return AA_CLUSTER_ERR_RANGE;

    if ((uint64_t)meters > km_threshold) {
        /* Round to the nearest tenth of a kilometre without floating point. */
        const uint64_t tenths = ((uint64_t)meters + 50u) / 100u;
        value = tenths / 10u;
        if (value > 65535u)
            return AA_CLUSTER_ERR_RANGE;
        *whole = (uint16_t)value;
        *unit = 1u;
        *tenth = (uint8_t)(tenths % 10u);
    } else {
        value = (uint64_t)meters;
        if (value > 65535u)
            return AA_CLUSTER_ERR_RANGE;
        *whole = (uint16_t)value;
        *unit = 0u;
        *tenth = 0u;
    }
    return AA_CLUSTER_OK;
}

static const aa_cluster_maneuver *find_maneuver(uint32_t maneuver)
{
    for (size_t i = 0u; i < sizeof k_maneuvers / sizeof k_maneuvers[0]; i++) {
        if (k_maneuvers[i].aa_maneuver == maneuver)
            return &k_maneuvers[i];
    }
    return NULL;
}

aa_cluster_status aa_cluster_encode_turn(uint32_t maneuver, int64_t distance_meters,
                                         uint8_t *out, size_t out_cap, size_t *out_len)
{
    const aa_cluster_maneuver *mapping = find_maneuver(maneuver);
    uint8_t data[8] = {0u};
    uint16_t whole = 0u;
    uint8_t unit = 0u;
    uint8_t tenth = 0u;
    aa_cluster_status status;

    if (out == NULL || out_len == NULL)
        return AA_CLUSTER_ERR_ARGUMENT;
    if (mapping == NULL)
        return AA_CLUSTER_ERR_UNSUPPORTED;
    status = distance_fields(distance_meters, AA_CLUSTER_TURN_KM_THRESHOLD_METERS,
                             &whole, &unit, &tenth);
    if (status != AA_CLUSTER_OK)
        return status;

    data[0] = distance_meters >= (int64_t)AA_CLUSTER_NEAR_FAR_METERS ? mapping->far_type
                                                                      : mapping->near_type;
    data[3] = mapping->direction;
    data[4] = (uint8_t)(whole >> 8);
    data[5] = (uint8_t)(whole & 0xFFu);
    data[6] = (uint8_t)(unit << 4);
    data[7] = tenth;
    return frame_begin(AA_CLUSTER_ID_TURN, data, out, out_cap, out_len);
}

aa_cluster_status aa_cluster_encode_turn_clear(uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t data[8] = {0u};

    if (out == NULL || out_len == NULL)
        return AA_CLUSTER_ERR_ARGUMENT;
    data[0] = 0x08u;
    data[7] = 0xF0u;
    return frame_begin(AA_CLUSTER_ID_TURN, data, out, out_cap, out_len);
}

aa_cluster_status aa_cluster_encode_bar(int64_t distance_meters, uint8_t *out, size_t out_cap,
                                        size_t *out_len)
{
    uint8_t data[8] = {0u, 0u, 0u, 0u, 0xFFu, 0xFFu, 0u, 0u};

    if (out == NULL || out_len == NULL)
        return AA_CLUSTER_ERR_ARGUMENT;
    if (distance_meters < 0)
        return AA_CLUSTER_ERR_RANGE;
    if (distance_meters < (int64_t)AA_CLUSTER_NEAR_FAR_METERS) {
        uint64_t level = ((uint64_t)distance_meters * 100u + 399u) / 400u;
        if (level == 0u)
            level = 1u;
        if (level > 100u)
            level = 100u;
        data[7] = (uint8_t)level;
    }
    return frame_begin(AA_CLUSTER_ID_BAR, data, out, out_cap, out_len);
}

static bool parse_eta(const char *text, uint8_t *hour, uint8_t *minute)
{
    if (text == NULL || hour == NULL || minute == NULL || strlen(text) != 5u ||
        text[2] != ':' || text[0] < '0' || text[0] > '9' || text[1] < '0' || text[1] > '9' ||
        text[3] < '0' || text[3] > '9' || text[4] < '0' || text[4] > '9')
        return false;
    *hour = (uint8_t)((uint8_t)(text[0] - '0') * 10u + (uint8_t)(text[1] - '0'));
    *minute = (uint8_t)((uint8_t)(text[3] - '0') * 10u + (uint8_t)(text[4] - '0'));
    return *hour < 24u && *minute < 60u;
}

aa_cluster_status aa_cluster_encode_destination(int64_t distance_meters, const char *eta_hhmm,
                                                uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t data[8] = {0u};
    uint16_t whole = 0u;
    uint8_t unit = 0u;
    uint8_t tenth = 0u;
    uint8_t hour = 0u;
    uint8_t minute = 0u;
    aa_cluster_status status;

    if (out == NULL || out_len == NULL)
        return AA_CLUSTER_ERR_ARGUMENT;
    if (distance_meters < 0)
        return AA_CLUSTER_ERR_RANGE;
    if (!parse_eta(eta_hhmm, &hour, &minute))
        return AA_CLUSTER_ERR_ETA;
    status = distance_fields(distance_meters, AA_CLUSTER_DEST_KM_THRESHOLD_METERS,
                             &whole, &unit, &tenth);
    if (status != AA_CLUSTER_OK)
        return status;

    data[0] = (uint8_t)((unit << 4) | tenth);
    data[1] = hour;
    data[2] = minute;
    data[3] = 0u;
    data[4] = (uint8_t)(whole >> 8);
    data[5] = (uint8_t)(whole & 0xFFu);
    data[6] = 0x09u;
    data[7] = 0u;
    return frame_begin(AA_CLUSTER_ID_DESTINATION, data, out, out_cap, out_len);
}

static aa_cluster_status utf8_next(const uint8_t *text, size_t len, size_t *offset,
                                   uint32_t *codepoint)
{
    uint8_t b0;
    uint32_t cp;
    size_t extra;

    if (text == NULL || offset == NULL || codepoint == NULL || *offset >= len)
        return AA_CLUSTER_ERR_TEXT;
    b0 = text[(*offset)++];
    if (b0 < 0x80u) {
        cp = b0;
        extra = 0u;
    } else if (b0 >= 0xC2u && b0 <= 0xDFu) {
        cp = (uint32_t)(b0 & 0x1Fu);
        extra = 1u;
    } else if (b0 >= 0xE0u && b0 <= 0xEFu) {
        cp = (uint32_t)(b0 & 0x0Fu);
        extra = 2u;
    } else if (b0 >= 0xF0u && b0 <= 0xF4u) {
        cp = (uint32_t)(b0 & 0x07u);
        extra = 3u;
    } else {
        return AA_CLUSTER_ERR_TEXT;
    }

    if (len - *offset < extra)
        return AA_CLUSTER_ERR_TEXT;
    for (size_t i = 0u; i < extra; i++) {
        const uint8_t bx = text[(*offset)++];
        if ((bx & 0xC0u) != 0x80u)
            return AA_CLUSTER_ERR_TEXT;
        cp = (cp << 6) | (uint32_t)(bx & 0x3Fu);
    }
    if ((extra == 1u && cp < 0x80u) || (extra == 2u && cp < 0x800u) ||
        (extra == 3u && cp < 0x10000u) || cp > 0x10FFFFu ||
        (cp >= 0xD800u && cp <= 0xDFFFu) || cp == 0u)
        return AA_CLUSTER_ERR_TEXT;
    *codepoint = cp;
    return AA_CLUSTER_OK;
}

aa_cluster_status aa_cluster_encode_text(aa_cluster_text_kind kind, const char *utf8,
                                        aa_cluster_tp_payload *out)
{
    const uint8_t *text = (const uint8_t *)utf8;
    const size_t len = utf8 == NULL ? 0u : strlen(utf8);
    size_t offset = 0u;
    size_t pos = 0u;

    if (utf8 == NULL || out == NULL)
        return AA_CLUSTER_ERR_ARGUMENT;
    if (kind != AA_CLUSTER_TEXT_STREET && kind != AA_CLUSTER_TEXT_DESTINATION)
        return AA_CLUSTER_ERR_ARGUMENT;
    if (len > AA_CLUSTER_TEXT_MAX_UTF8)
        return AA_CLUSTER_ERR_RANGE;

    memset(out, 0, sizeof *out);
    out->message_id = AA_CLUSTER_ID_TEXT;
    if (kind == AA_CLUSTER_TEXT_STREET) {
        out->data[pos++] = 0xF0u;
    } else {
        out->data[pos++] = 0xF4u;
        out->data[pos++] = 0u;
    }

    while (offset < len) {
        uint32_t cp = 0u;
        aa_cluster_status status = utf8_next(text, len, &offset, &cp);

        if (status != AA_CLUSTER_OK)
            return status;
        if (cp <= 0xFFFFu) {
            out->data[pos++] = (uint8_t)(cp & 0xFFu);
            out->data[pos++] = (uint8_t)(cp >> 8);
        } else {
            const uint32_t supplementary = cp - 0x10000u;
            const uint16_t high = (uint16_t)(0xD800u + (supplementary >> 10));
            const uint16_t low = (uint16_t)(0xDC00u + (supplementary & 0x3FFu));

            out->data[pos++] = (uint8_t)(high & 0xFFu);
            out->data[pos++] = (uint8_t)(high >> 8);
            out->data[pos++] = (uint8_t)(low & 0xFFu);
            out->data[pos++] = (uint8_t)(low >> 8);
        }
    }
    out->len = pos;
    return AA_CLUSTER_OK;
}

const char *aa_cluster_status_name(aa_cluster_status status)
{
    switch (status) {
    case AA_CLUSTER_OK:
        return "ok";
    case AA_CLUSTER_ERR_ARGUMENT:
        return "argument";
    case AA_CLUSTER_ERR_BUFFER:
        return "buffer";
    case AA_CLUSTER_ERR_UNSUPPORTED:
        return "unsupported";
    case AA_CLUSTER_ERR_RANGE:
        return "range";
    case AA_CLUSTER_ERR_TEXT:
        return "text";
    case AA_CLUSTER_ERR_ETA:
        return "eta";
    }
    return "unknown";
}
