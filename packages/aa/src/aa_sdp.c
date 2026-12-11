/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * SDP record and responder.  See aa_sdp.h for the encoding rules, the record
 * contents and the one nesting doubt this file names.
 */

#include "aa_sdp.h"

#include <string.h>

#define AA_SDP_TYPE_NIL 0u
#define AA_SDP_TYPE_UINT 1u
#define AA_SDP_TYPE_INT 2u
#define AA_SDP_TYPE_UUID 3u
#define AA_SDP_TYPE_TEXT 4u
#define AA_SDP_TYPE_BOOL 5u
#define AA_SDP_TYPE_SEQ 6u
#define AA_SDP_TYPE_ALT 7u

#define AA_SDP_HEADER_LEN 5u
#define AA_SDP_SERVICE_NAME_TEXT "Android Auto"
#define AA_SDP_HFP_AG_SERVICE_NAME "Android Auto Hands-Free"
#define AA_SDP_UUID_L2CAP 0x0100u
#define AA_SDP_UUID_RFCOMM 0x0003u
#define AA_SDP_UUID_PUBLIC_BROWSE_ROOT 0x1002u
#define AA_SDP_PROFILE_VERSION 0x0100u

static const uint8_t aa_sdp_aa_uuid[AA_SDP_UUID_AA_LEN] = {0x4Du, 0xE1u, 0x7Au, 0x00u, 0x52u, 0xCBu,
                                                          0x11u, 0xE6u, 0xBDu, 0xF4u, 0x08u, 0x00u,
                                                          0x20u, 0x0Cu, 0x9Au, 0x66u};

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool overflow;
} aa_sdp_writer;

void aa_sdp_uuid_aa(uint8_t out[AA_SDP_UUID_AA_LEN])
{
    if (out == NULL)
        return;
    memcpy(out, aa_sdp_aa_uuid, sizeof aa_sdp_aa_uuid);
}

static void w_bytes(aa_sdp_writer *wr, const void *data, size_t len)
{
    if (wr->overflow)
        return;
    if (wr->len + len > wr->cap) {
        wr->overflow = true;
        return;
    }
    memcpy(wr->buf + wr->len, data, len);
    wr->len += len;
}

static void w_octet(aa_sdp_writer *wr, uint8_t value)
{
    w_bytes(wr, &value, 1u);
}

static void w_u16(aa_sdp_writer *wr, uint16_t value)
{
    const uint8_t bytes[2] = {(uint8_t)(value >> 8), (uint8_t)(value & 0xFFu)};

    w_bytes(wr, bytes, sizeof bytes);
}

static void w_u32(aa_sdp_writer *wr, uint32_t value)
{
    const uint8_t bytes[4] = {(uint8_t)(value >> 24), (uint8_t)((value >> 16) & 0xFFu),
                              (uint8_t)((value >> 8) & 0xFFu), (uint8_t)(value & 0xFFu)};

    w_bytes(wr, bytes, sizeof bytes);
}

static void w_uint8(aa_sdp_writer *wr, uint8_t value)
{
    w_octet(wr, (uint8_t)((AA_SDP_TYPE_UINT << 3) | 0u));
    w_octet(wr, value);
}

static void w_uint16(aa_sdp_writer *wr, uint16_t value)
{
    w_octet(wr, (uint8_t)((AA_SDP_TYPE_UINT << 3) | 1u));
    w_u16(wr, value);
}

static void w_uint32(aa_sdp_writer *wr, uint32_t value)
{
    w_octet(wr, (uint8_t)((AA_SDP_TYPE_UINT << 3) | 2u));
    w_u32(wr, value);
}

static void w_uuid16(aa_sdp_writer *wr, uint16_t value)
{
    w_octet(wr, (uint8_t)((AA_SDP_TYPE_UUID << 3) | 1u));
    w_u16(wr, value);
}

static void w_uuid128(aa_sdp_writer *wr, const uint8_t uuid[AA_SDP_UUID_AA_LEN])
{
    w_octet(wr, (uint8_t)((AA_SDP_TYPE_UUID << 3) | 4u));
    w_bytes(wr, uuid, AA_SDP_UUID_AA_LEN);
}

static void w_text(aa_sdp_writer *wr, const char *text)
{
    const size_t len = strlen(text);

    if (len < 256u) {
        w_octet(wr, (uint8_t)((AA_SDP_TYPE_TEXT << 3) | 5u));
        w_octet(wr, (uint8_t)len);
    } else {
        w_octet(wr, (uint8_t)((AA_SDP_TYPE_TEXT << 3) | 6u));
        w_u16(wr, (uint16_t)len);
    }
    w_bytes(wr, text, len);
}

/* Attribute ids are uint16 values, so they carry the uint16 header too. */
static void w_attr_id(aa_sdp_writer *wr, uint16_t id)
{
    w_uint16(wr, id);
}

/* A sequence reserves one length octet, which the caller patches once the body
 * is complete.  256 octets is ample for this record; a longer body is reported
 * rather than silently truncated. */
static size_t seq_begin(aa_sdp_writer *wr)
{
    const size_t at = wr->len;

    w_octet(wr, (uint8_t)((AA_SDP_TYPE_SEQ << 3) | 5u));
    w_octet(wr, 0u);

    return at;
}

static void seq_end(aa_sdp_writer *wr, size_t at)
{
    const size_t body = wr->len - (at + 2u);

    if (wr->overflow)
        return;
    if (body > 255u) {
        wr->overflow = true;
        return;
    }
    wr->buf[at + 1u] = (uint8_t)body;
}

aa_sdp_status aa_sdp_build_aa_record(const aa_sdp_record *record, uint8_t *out, size_t cap,
                                     size_t *out_len)
{
    aa_sdp_writer wr;
    size_t at;

    if (record == NULL || out == NULL || out_len == NULL)
        return AA_SDP_ERR_ARGUMENT;
    if (cap < 8u)
        return AA_SDP_ERR_BUFFER;

    wr.buf = out;
    wr.cap = cap;
    wr.len = 0u;
    wr.overflow = false;

    at = seq_begin(&wr);

    w_attr_id(&wr, AA_SDP_ATTR_SERVICE_RECORD_HANDLE);
    w_uint32(&wr, record->handle);

    w_attr_id(&wr, AA_SDP_ATTR_SERVICE_CLASS_ID_LIST);
    {
        const size_t list = seq_begin(&wr);

        w_uuid128(&wr, aa_sdp_aa_uuid);
        seq_end(&wr, list);
    }

    w_attr_id(&wr, AA_SDP_ATTR_PROTOCOL_DESCRIPTOR_LIST);
    {
        const size_t outer = seq_begin(&wr);

        {
            const size_t l2cap = seq_begin(&wr);

            w_uuid16(&wr, AA_SDP_UUID_L2CAP);
            w_uint16(&wr, (uint16_t)AA_SDP_L2CAP_PSM_RFCOMM);
            seq_end(&wr, l2cap);
        }
        {
            const size_t rfcomm = seq_begin(&wr);

            w_uuid16(&wr, AA_SDP_UUID_RFCOMM);
            w_uint8(&wr, record->channel);
            seq_end(&wr, rfcomm);
        }
        seq_end(&wr, outer);
    }

    w_attr_id(&wr, AA_SDP_ATTR_BROWSE_GROUP_LIST);
    {
        const size_t list = seq_begin(&wr);

        w_uuid16(&wr, AA_SDP_UUID_PUBLIC_BROWSE_ROOT);
        seq_end(&wr, list);
    }

    w_attr_id(&wr, AA_SDP_ATTR_LANGUAGE_BASE);
    {
        const size_t list = seq_begin(&wr);

        w_uint16(&wr, 0x656Eu);
        w_uint16(&wr, 0x006Au);
        w_uint16(&wr, 0x0100u);
        seq_end(&wr, list);
    }

    w_attr_id(&wr, AA_SDP_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST);
    {
        const size_t outer = seq_begin(&wr);

        {
            const size_t profile = seq_begin(&wr);

            w_uuid128(&wr, aa_sdp_aa_uuid);
            w_uint16(&wr, (uint16_t)AA_SDP_PROFILE_VERSION);
            seq_end(&wr, profile);
        }
        seq_end(&wr, outer);
    }

    w_attr_id(&wr, AA_SDP_ATTR_SERVICE_NAME);
    w_text(&wr, AA_SDP_SERVICE_NAME_TEXT);

    seq_end(&wr, at);

    if (wr.overflow)
        return AA_SDP_ERR_BUFFER;

    *out_len = wr.len;
    return AA_SDP_OK;
}

aa_sdp_status aa_sdp_build_hfp_ag_record(const aa_sdp_record *record, uint8_t *out, size_t cap,
                                         size_t *out_len)
{
    aa_sdp_writer wr;
    size_t at;

    if (record == NULL || out == NULL || out_len == NULL)
        return AA_SDP_ERR_ARGUMENT;
    if (record->channel == 0u || record->channel > 30u)
        return AA_SDP_ERR_ARGUMENT;
    if (cap < 8u)
        return AA_SDP_ERR_BUFFER;

    wr.buf = out;
    wr.cap = cap;
    wr.len = 0u;
    wr.overflow = false;

    at = seq_begin(&wr);

    w_attr_id(&wr, AA_SDP_ATTR_SERVICE_RECORD_HANDLE);
    w_uint32(&wr, record->handle);

    w_attr_id(&wr, AA_SDP_ATTR_SERVICE_CLASS_ID_LIST);
    {
        const size_t list = seq_begin(&wr);
        w_uuid16(&wr, AA_SDP_UUID_HFP_AG);
        seq_end(&wr, list);
    }

    w_attr_id(&wr, AA_SDP_ATTR_PROTOCOL_DESCRIPTOR_LIST);
    {
        const size_t outer = seq_begin(&wr);
        {
            const size_t l2cap = seq_begin(&wr);
            w_uuid16(&wr, AA_SDP_UUID_L2CAP);
            seq_end(&wr, l2cap);
        }
        {
            const size_t rfcomm = seq_begin(&wr);
            w_uuid16(&wr, AA_SDP_UUID_RFCOMM);
            w_uint8(&wr, record->channel);
            seq_end(&wr, rfcomm);
        }
        seq_end(&wr, outer);
    }

    w_attr_id(&wr, AA_SDP_ATTR_BROWSE_GROUP_LIST);
    {
        const size_t list = seq_begin(&wr);
        w_uuid16(&wr, AA_SDP_UUID_PUBLIC_BROWSE_ROOT);
        seq_end(&wr, list);
    }

    w_attr_id(&wr, AA_SDP_ATTR_LANGUAGE_BASE);
    {
        const size_t list = seq_begin(&wr);
        w_uint16(&wr, 0x656Eu);
        w_uint16(&wr, 0x006Au);
        w_uint16(&wr, 0x0100u);
        seq_end(&wr, list);
    }

    w_attr_id(&wr, AA_SDP_ATTR_BLUETOOTH_PROFILE_DESCRIPTOR_LIST);
    {
        const size_t outer = seq_begin(&wr);
        const size_t profile = seq_begin(&wr);
        w_uuid16(&wr, AA_SDP_UUID_HFP_PROFILE);
        w_uint16(&wr, AA_SDP_HFP_VERSION_1_8);
        seq_end(&wr, profile);
        seq_end(&wr, outer);
    }

    w_attr_id(&wr, AA_SDP_ATTR_SERVICE_NAME);
    w_text(&wr, AA_SDP_HFP_AG_SERVICE_NAME);

    seq_end(&wr, at);
    if (wr.overflow)
        return AA_SDP_ERR_BUFFER;
    *out_len = wr.len;
    return AA_SDP_OK;
}

aa_sdp_status aa_sdp_parse_pdu(const uint8_t *buf, size_t len, aa_sdp_pdu *pdu)
{
    if (buf == NULL || pdu == NULL)
        return AA_SDP_ERR_ARGUMENT;
    if (len < AA_SDP_HEADER_LEN)
        return AA_SDP_ERR_LENGTH;

    pdu->id = buf[0];
    pdu->transaction = (uint16_t)(((uint16_t)buf[1] << 8) | (uint16_t)buf[2]);
    pdu->params_len = (size_t)(((size_t)buf[3] << 8) | (size_t)buf[4]);
    if (pdu->params_len > len - AA_SDP_HEADER_LEN)
        return AA_SDP_ERR_LENGTH;
    pdu->params = buf + AA_SDP_HEADER_LEN;

    return AA_SDP_OK;
}

/* Read one data element header and locate its body. */
static aa_sdp_status ded_read(const uint8_t *buf, size_t len, uint8_t *type, const uint8_t **body,
                              size_t *body_len, size_t *used)
{
    uint8_t header;
    uint8_t index;
    size_t head = 1u;
    size_t size;

    if (buf == NULL || len < 1u)
        return AA_SDP_ERR_LENGTH;

    header = buf[0];
    if (type != NULL)
        *type = (uint8_t)(header >> 3);
    index = (uint8_t)(header & 0x07u);

    if (index < 5u) {
        static const size_t sizes[5] = {1u, 2u, 4u, 8u, 16u};

        size = sizes[index];
    } else if (index == 5u) {
        if (len < 2u)
            return AA_SDP_ERR_LENGTH;
        size = buf[1];
        head = 2u;
    } else if (index == 6u) {
        if (len < 3u)
            return AA_SDP_ERR_LENGTH;
        size = (size_t)(((size_t)buf[1] << 8) | (size_t)buf[2]);
        head = 3u;
    } else {
        if (len < 5u)
            return AA_SDP_ERR_LENGTH;
        size = (size_t)(((size_t)buf[1] << 24) | ((size_t)buf[2] << 16) | ((size_t)buf[3] << 8) |
                        (size_t)buf[4]);
        head = 5u;
    }

    if (size > len - head)
        return AA_SDP_ERR_LENGTH;
    if (body != NULL)
        *body = buf + head;
    if (body_len != NULL)
        *body_len = size;
    if (used != NULL)
        *used = head + size;

    return AA_SDP_OK;
}

/* Does the search pattern ask for our UUID?  The pattern is a sequence holding
 * UUIDs; a bare UUID is accepted too, because both forms exist in the wild. */
static bool pattern_is_aa(const uint8_t *body, size_t len)
{
    size_t offset = 0u;

    while (offset < len) {
        uint8_t type = 0u;
        const uint8_t *inner = NULL;
        size_t inner_len = 0u;
        size_t used = 0u;

        if (ded_read(body + offset, len - offset, &type, &inner, &inner_len, &used) != AA_SDP_OK)
            return false;
        if (type == AA_SDP_TYPE_UUID && inner_len == AA_SDP_UUID_AA_LEN &&
            memcmp(inner, aa_sdp_aa_uuid, AA_SDP_UUID_AA_LEN) == 0)
            return true;
        offset += used;
    }

    return false;
}

static aa_sdp_status pdu_begin(aa_sdp_writer *wr, uint8_t id, uint16_t transaction)
{
    wr->len = 0u;
    wr->overflow = false;
    w_octet(wr, id);
    w_u16(wr, transaction);
    w_octet(wr, 0u);
    w_octet(wr, 0u);

    return AA_SDP_OK;
}

static aa_sdp_status pdu_finish(aa_sdp_writer *wr, size_t *out_len)
{
    const size_t params = wr->len - AA_SDP_HEADER_LEN;

    if (wr->overflow)
        return AA_SDP_ERR_BUFFER;
    if (params > 0xFFFFu)
        return AA_SDP_ERR_LENGTH;

    wr->buf[3] = (uint8_t)(params >> 8);
    wr->buf[4] = (uint8_t)(params & 0xFFu);
    *out_len = wr->len;

    return AA_SDP_OK;
}

static aa_sdp_status build_error(aa_sdp_writer *wr, uint16_t transaction, uint16_t code,
                                 size_t *out_len)
{
    pdu_begin(wr, AA_SDP_PDU_ERROR_RESPONSE, transaction);
    w_u16(wr, code);

    return pdu_finish(wr, out_len);
}

static aa_sdp_status build_search_response(aa_sdp_writer *wr, uint16_t transaction, bool found,
                                           uint32_t handle, size_t *out_len)
{
    pdu_begin(wr, AA_SDP_PDU_SERVICE_SEARCH_RESPONSE, transaction);
    w_u16(wr, found ? 1u : 0u);
    w_u16(wr, found ? 1u : 0u);
    if (found)
        w_u32(wr, handle);
    w_octet(wr, 0u);

    return pdu_finish(wr, out_len);
}

/* One attribute list, either alone (ServiceAttributeResponse) or inside the
 * sequence of lists a search-attribute response carries. */
static aa_sdp_status build_attribute_response(aa_sdp_writer *wr, uint8_t id, uint16_t transaction,
                                              const aa_sdp_record *record, bool nested,
                                              size_t *out_len)
{
    uint8_t scratch[AA_SDP_MAX_RECORD];
    size_t record_len = 0u;
    aa_sdp_status status;

    status = aa_sdp_build_aa_record(record, scratch, sizeof scratch, &record_len);
    if (status != AA_SDP_OK)
        return status;

    pdu_begin(wr, id, transaction);
    if (nested) {
        const size_t outer = seq_begin(wr);

        w_bytes(wr, scratch, record_len);
        seq_end(wr, outer);
    } else {
        w_bytes(wr, scratch, record_len);
    }
    w_octet(wr, 0u);

    return pdu_finish(wr, out_len);
}

/* Empty attribute list: a valid answer for "this record is not mine". */
static aa_sdp_status build_empty_response(aa_sdp_writer *wr, uint8_t id, uint16_t transaction,
                                          bool nested, size_t *out_len)
{
    pdu_begin(wr, id, transaction);
    if (nested) {
        const size_t outer = seq_begin(wr);

        seq_end(wr, outer);
    } else {
        const size_t empty = seq_begin(wr);

        seq_end(wr, empty);
    }
    w_octet(wr, 0u);

    return pdu_finish(wr, out_len);
}

aa_sdp_status aa_sdp_respond(const uint8_t *request, size_t len, const aa_sdp_record *record,
                             uint8_t *out, size_t cap, size_t *out_len)
{
    aa_sdp_pdu pdu;
    aa_sdp_writer wr;
    aa_sdp_status status;
    uint8_t type = 0u;
    const uint8_t *body = NULL;
    size_t body_len = 0u;
    size_t used = 0u;

    if (request == NULL || record == NULL || out == NULL || out_len == NULL)
        return AA_SDP_ERR_ARGUMENT;
    if (cap < AA_SDP_HEADER_LEN)
        return AA_SDP_ERR_BUFFER;

    wr.buf = out;
    wr.cap = cap;
    wr.len = 0u;
    wr.overflow = false;

    status = aa_sdp_parse_pdu(request, len, &pdu);
    if (status != AA_SDP_OK)
        return build_error(&wr, 0u, AA_SDP_ERROR_INVALID_SYNTAX, out_len);

    if (pdu.id == AA_SDP_PDU_SERVICE_SEARCH_REQUEST) {
        /* pattern, maximum record count, continuation state */
        status = ded_read(pdu.params, pdu.params_len, &type, &body, &body_len, &used);
        if (status != AA_SDP_OK || type != AA_SDP_TYPE_SEQ)
            return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_SYNTAX, out_len);
        if (pdu.params_len < used + 2u)
            return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_SYNTAX, out_len);
        return build_search_response(&wr, pdu.transaction, pattern_is_aa(body, body_len),
                                     record->handle, out_len);
    }

    if (pdu.id == AA_SDP_PDU_SERVICE_ATTRIBUTE_REQUEST) {
        uint32_t handle;

        if (pdu.params_len < 4u + 2u)
            return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_SYNTAX, out_len);
        handle = ((uint32_t)pdu.params[0] << 24) | ((uint32_t)pdu.params[1] << 16) |
                 ((uint32_t)pdu.params[2] << 8) | (uint32_t)pdu.params[3];
        if (handle != record->handle)
            return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_HANDLE, out_len);
        return build_attribute_response(&wr, AA_SDP_PDU_SERVICE_ATTRIBUTE_RESPONSE, pdu.transaction,
                                        record, false, out_len);
    }

    if (pdu.id == AA_SDP_PDU_SERVICE_SEARCH_ATTRIBUTE_REQUEST) {
        status = ded_read(pdu.params, pdu.params_len, &type, &body, &body_len, &used);
        if (status != AA_SDP_OK || type != AA_SDP_TYPE_SEQ)
            return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_SYNTAX, out_len);
        if (pdu.params_len < used + 2u)
            return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_SYNTAX, out_len);
        if (!pattern_is_aa(body, body_len))
            return build_empty_response(&wr, AA_SDP_PDU_SERVICE_SEARCH_ATTRIBUTE_RESPONSE,
                                        pdu.transaction, true, out_len);
        return build_attribute_response(&wr, AA_SDP_PDU_SERVICE_SEARCH_ATTRIBUTE_RESPONSE,
                                        pdu.transaction, record, true, out_len);
    }

    return build_error(&wr, pdu.transaction, AA_SDP_ERROR_INVALID_SYNTAX, out_len);
}

const char *aa_sdp_status_name(aa_sdp_status status)
{
    switch (status) {
    case AA_SDP_OK:
        return "ok";
    case AA_SDP_ERR_ARGUMENT:
        return "argument";
    case AA_SDP_ERR_LENGTH:
        return "length";
    case AA_SDP_ERR_BUFFER:
        return "buffer";
    case AA_SDP_ERR_SYNTAX:
        return "syntax";
    case AA_SDP_ERR_UNSUPPORTED:
        return "unsupported";
    }
    return "unknown";
}
