/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * RFCOMM frame layer and head-unit multiplexer.  See aa_rfcomm.h for the wire
 * facts and for the two doubts this code names instead of hiding.
 */

#include "aa_rfcomm.h"

#include <string.h>

/* CRC-8 table of GSM 07.10 (polynomial 0x07, the "reversed" table Bluedroid
 * receiver code uses).  Byte 0x00 is 0x00 and the table is XOR-linear, which is
 * why the single-bit entries below are the whole generator. */
static const uint8_t aa_rfcomm_crc[256] = {
    0x00, 0x91, 0xE3, 0x72, 0x07, 0x96, 0xE4, 0x75,
    0x0E, 0x9F, 0xED, 0x7C, 0x09, 0x98, 0xEA, 0x7B,
    0x1C, 0x8D, 0xFF, 0x6E, 0x1B, 0x8A, 0xF8, 0x69,
    0x12, 0x83, 0xF1, 0x60, 0x15, 0x84, 0xF6, 0x67,
    0x38, 0xA9, 0xDB, 0x4A, 0x3F, 0xAE, 0xDC, 0x4D,
    0x36, 0xA7, 0xD5, 0x44, 0x31, 0xA0, 0xD2, 0x43,
    0x24, 0xB5, 0xC7, 0x56, 0x23, 0xB2, 0xC0, 0x51,
    0x2A, 0xBB, 0xC9, 0x58, 0x2D, 0xBC, 0xCE, 0x5F,
    0x70, 0xE1, 0x93, 0x02, 0x77, 0xE6, 0x94, 0x05,
    0x7E, 0xEF, 0x9D, 0x0C, 0x79, 0xE8, 0x9A, 0x0B,
    0x6C, 0xFD, 0x8F, 0x1E, 0x6B, 0xFA, 0x88, 0x19,
    0x62, 0xF3, 0x81, 0x10, 0x65, 0xF4, 0x86, 0x17,
    0x48, 0xD9, 0xAB, 0x3A, 0x4F, 0xDE, 0xAC, 0x3D,
    0x46, 0xD7, 0xA5, 0x34, 0x41, 0xD0, 0xA2, 0x33,
    0x54, 0xC5, 0xB7, 0x26, 0x53, 0xC2, 0xB0, 0x21,
    0x5A, 0xCB, 0xB9, 0x28, 0x5D, 0xCC, 0xBE, 0x2F,
    0xE0, 0x71, 0x03, 0x92, 0xE7, 0x76, 0x04, 0x95,
    0xEE, 0x7F, 0x0D, 0x9C, 0xE9, 0x78, 0x0A, 0x9B,
    0xFC, 0x6D, 0x1F, 0x8E, 0xFB, 0x6A, 0x18, 0x89,
    0xF2, 0x63, 0x11, 0x80, 0xF5, 0x64, 0x16, 0x87,
    0xD8, 0x49, 0x3B, 0xAA, 0xDF, 0x4E, 0x3C, 0xAD,
    0xD6, 0x47, 0x35, 0xA4, 0xD1, 0x40, 0x32, 0xA3,
    0xC4, 0x55, 0x27, 0xB6, 0xC3, 0x52, 0x20, 0xB1,
    0xCA, 0x5B, 0x29, 0xB8, 0xCD, 0x5C, 0x2E, 0xBF,
    0x90, 0x01, 0x73, 0xE2, 0x97, 0x06, 0x74, 0xE5,
    0x9E, 0x0F, 0x7D, 0xEC, 0x99, 0x08, 0x7A, 0xEB,
    0x8C, 0x1D, 0x6F, 0xFE, 0x8B, 0x1A, 0x68, 0xF9,
    0x82, 0x13, 0x61, 0xF0, 0x85, 0x14, 0x66, 0xF7,
    0xA8, 0x39, 0x4B, 0xDA, 0xAF, 0x3E, 0x4C, 0xDD,
    0xA6, 0x37, 0x45, 0xD4, 0xA1, 0x30, 0x42, 0xD3,
    0xB4, 0x25, 0x57, 0xC6, 0xB3, 0x22, 0x50, 0xC1,
    0xBA, 0x2B, 0x59, 0xC8, 0xBD, 0x2C, 0x5E, 0xCF
};

#define AA_RFCOMM_FCS_RESIDUE 0xCFu

uint8_t aa_rfcomm_fcs(const uint8_t *data, size_t len)
{
    uint8_t fcs = 0xFFu;

    if (data == NULL)
        return 0xFFu;

    for (size_t i = 0u; i < len; i++)
        fcs = aa_rfcomm_crc[fcs ^ data[i]];

    /* GSM 07.10 transmits the one's complement of the remainder. */
    return (uint8_t)(0xFFu - fcs);
}

bool aa_rfcomm_fcs_ok(const uint8_t *frame, size_t len)
{
    uint8_t fcs = 0xFFu;

    if (frame == NULL || len < 1u)
        return false;

    for (size_t i = 0u; i + 1u < len; i++)
        fcs = aa_rfcomm_crc[fcs ^ frame[i]];

    fcs = aa_rfcomm_crc[fcs ^ frame[len - 1u]];

    return fcs == AA_RFCOMM_FCS_RESIDUE;
}

aa_rfcomm_status aa_rfcomm_encode(uint8_t dlci, bool command, uint8_t type, bool pf,
                                 const uint8_t *info, size_t info_len, uint8_t *out, size_t out_cap,
                                 size_t *out_len)
{
    uint8_t control;
    size_t length_octets;
    size_t total;
    size_t pos = 0u;

    if (out == NULL || out_len == NULL)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (info == NULL && info_len != 0u)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (dlci > 63u || info_len > AA_RFCOMM_MAX_INFO)
        return AA_RFCOMM_ERR_LENGTH;

    control = (uint8_t)(type & AA_RFCOMM_TYPE_MASK);
    /* UIH encodes its type in bit 4 as well, so setting P/F on it would produce
     * an undefined frame; only the supervisory frames take the bit. */
    if (pf && control != AA_RFCOMM_UIH)
        control = (uint8_t)(control | AA_RFCOMM_PF);

    length_octets = info_len < 128u ? 1u : 2u;
    total = 2u + length_octets + info_len + 1u;
    if (out_cap < total)
        return AA_RFCOMM_ERR_BUFFER;

    out[pos++] = (uint8_t)((dlci << 2) | (command ? AA_RFCOMM_CR : 0u) | AA_RFCOMM_EA);
    out[pos++] = control;
    if (length_octets == 1u) {
        out[pos++] = (uint8_t)((info_len << 1) | AA_RFCOMM_EA);
    } else {
        out[pos++] = (uint8_t)((info_len & 0x7Fu) << 1);
        out[pos++] = (uint8_t)(((info_len >> 7) << 1) | AA_RFCOMM_EA);
    }
    if (info_len != 0u) {
        memcpy(out + pos, info, info_len);
        pos += info_len;
    }
    out[pos] = aa_rfcomm_fcs(out, pos);
    pos += 1u;
    *out_len = pos;

    return AA_RFCOMM_OK;
}

aa_rfcomm_status aa_rfcomm_pn_parse(const uint8_t *info, size_t info_len, aa_rfcomm_pn *pn)
{
    uint16_t big;
    uint16_t little;
    bool big_ok;
    bool little_ok;

    if (info == NULL || pn == NULL)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (info_len < AA_RFCOMM_MCC_LEN_PN)
        return AA_RFCOMM_ERR_LENGTH;

    memset(pn, 0, sizeof *pn);
    pn->octet = info[0];
    pn->dlci_octet = info[1];
    pn->address_form = (info[1] & AA_RFCOMM_EA) != 0u;
    pn->dlci = pn->address_form ? (uint8_t)(info[1] >> 2) : info[1];
    pn->flow = info[2];
    pn->priority = info[3];
    pn->ack_timer = info[4];

    big = (uint16_t)(((uint16_t)info[5] << 8) | (uint16_t)info[6]);
    little = (uint16_t)(((uint16_t)info[6] << 8) | (uint16_t)info[5]);
    big_ok = big != 0u && big <= AA_RFCOMM_MAX_INFO;
    little_ok = little != 0u && little <= AA_RFCOMM_MAX_INFO;
    pn->mtu_big_endian = big_ok || !little_ok;
    pn->mtu = pn->mtu_big_endian ? big : little;

    pn->max_retrans = info[7];
    pn->credits = info[8];

    return AA_RFCOMM_OK;
}

aa_rfcomm_status aa_rfcomm_pn_reply(const aa_rfcomm_pn *peer, uint16_t mtu, uint8_t credits,
                                    bool echo_cr, uint8_t *info, size_t cap, size_t *info_len)
{
    if (peer == NULL || info == NULL || info_len == NULL)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (cap < AA_RFCOMM_MCC_LEN_PN)
        return AA_RFCOMM_ERR_BUFFER;

    info[0] = echo_cr ? peer->octet : (uint8_t)(peer->octet & (uint8_t)~AA_RFCOMM_CR);
    info[1] = peer->dlci_octet;
    info[2] = peer->flow;
    info[3] = peer->priority;
    info[4] = peer->ack_timer;
    if (peer->mtu_big_endian) {
        info[5] = (uint8_t)(mtu >> 8);
        info[6] = (uint8_t)(mtu & 0xFFu);
    } else {
        info[5] = (uint8_t)(mtu & 0xFFu);
        info[6] = (uint8_t)(mtu >> 8);
    }
    info[7] = peer->max_retrans;
    info[8] = credits;
    *info_len = AA_RFCOMM_MCC_LEN_PN;

    return AA_RFCOMM_OK;
}

void aa_rfcomm_server_reset(aa_rfcomm_server *srv, uint8_t channel)
{
    if (srv == NULL)
        return;

    memset(srv, 0, sizeof *srv);
    srv->channel = channel;
    srv->mtu = (uint16_t)AA_RFCOMM_DEFAULT_MTU;
    srv->credits = (uint8_t)AA_RFCOMM_DEFAULT_CREDITS;
    srv->credits_left = srv->credits;
    srv->state = AA_RFCOMM_CLOSED;
}

uint8_t aa_rfcomm_server_credits(const aa_rfcomm_server *srv)
{
    return srv == NULL ? 0u : srv->credits_left;
}

static aa_rfcomm_status emit(uint8_t *reply, size_t reply_cap, size_t *pos, uint8_t dlci,
                             bool command, uint8_t type, bool pf, const uint8_t *info,
                             size_t info_len)
{
    aa_rfcomm_status status;
    size_t written = 0u;

    status = aa_rfcomm_encode(dlci, command, type, pf, info, info_len, reply + *pos,
                              reply_cap - *pos, &written);
    if (status != AA_RFCOMM_OK)
        return status;

    *pos += written;
    return AA_RFCOMM_OK;
}

/* One multiplexer command from the phone, already unpacked from UIH DLCI 0. */
static aa_rfcomm_status handle_mcc(aa_rfcomm_server *srv, const uint8_t *info, size_t info_len,
                                   uint8_t *reply, size_t reply_cap, size_t *pos)
{
    uint8_t kind;

    if (info_len == 0u) {
        srv->ignored++;
        return AA_RFCOMM_OK;
    }

    kind = (uint8_t)(info[0] & (uint8_t)~AA_RFCOMM_CR);

    if (kind == (uint8_t)(AA_RFCOMM_MCC_PN & (uint8_t)~AA_RFCOMM_CR)) {
        aa_rfcomm_pn pn;
        uint8_t answer[AA_RFCOMM_MCC_LEN_PN];
        size_t answer_len = 0u;

        if (aa_rfcomm_pn_parse(info, info_len, &pn) != AA_RFCOMM_OK) {
            srv->errors++;
            return AA_RFCOMM_OK;
        }
        if (pn.dlci != srv->channel) {
            /* A channel we never advertised: answer, but do not open it. */
            srv->ignored++;
            return AA_RFCOMM_OK;
        }
        srv->peer = pn;
        srv->credit_mode = pn.flow == AA_RFCOMM_FLOW_CREDIT;
        srv->credits_left = srv->credits;
        if (srv->state == AA_RFCOMM_MUX)
            srv->state = AA_RFCOMM_NEGOTIATED;
        if (aa_rfcomm_pn_reply(&pn, srv->mtu, srv->credits, srv->mcc_echo_cr, answer, sizeof answer,
                               &answer_len) != AA_RFCOMM_OK) {
            srv->errors++;
            return AA_RFCOMM_OK;
        }
        return emit(reply, reply_cap, pos, AA_RFCOMM_DLCI_CONTROL, false, AA_RFCOMM_UIH, false,
                    answer, answer_len);
    }

    if (kind == (uint8_t)(AA_RFCOMM_MCC_MSC & (uint8_t)~AA_RFCOMM_CR)) {
        uint8_t answer[AA_RFCOMM_MCC_LEN_MSC];

        if (info_len < AA_RFCOMM_MCC_LEN_MSC) {
            srv->errors++;
            return AA_RFCOMM_OK;
        }
        answer[0] = srv->mcc_echo_cr ? info[0] : (uint8_t)(info[0] & (uint8_t)~AA_RFCOMM_CR);
        answer[1] = info[1];
        answer[2] = info[2];
        srv->v24 = info[2];
        srv->msc_seen = true;
        return emit(reply, reply_cap, pos, AA_RFCOMM_DLCI_CONTROL, false, AA_RFCOMM_UIH, false,
                    answer, sizeof answer);
    }

    if (kind == (uint8_t)(AA_RFCOMM_MCC_TEST & (uint8_t)~AA_RFCOMM_CR)) {
        uint8_t answer[8];
        size_t copy = info_len < sizeof answer ? info_len : sizeof answer;

        memcpy(answer, info, copy);
        if (!srv->mcc_echo_cr)
            answer[0] = (uint8_t)(answer[0] & (uint8_t)~AA_RFCOMM_CR);
        return emit(reply, reply_cap, pos, AA_RFCOMM_DLCI_CONTROL, false, AA_RFCOMM_UIH, false,
                    answer, copy);
    }

    /* Everything else (RPN, RLS, FCON, FCOFF, ...) is not needed by this
     * profile, so it is answered as unsupported instead of silently dropped. */
    srv->ignored++;
    {
        uint8_t answer[2];

        answer[0] = AA_RFCOMM_MCC_NSC & (uint8_t)~AA_RFCOMM_CR;
        answer[1] = info[0];
        if (srv->mcc_echo_cr)
            answer[0] = AA_RFCOMM_MCC_NSC;
        return emit(reply, reply_cap, pos, AA_RFCOMM_DLCI_CONTROL, false, AA_RFCOMM_UIH, false,
                    answer, sizeof answer);
    }
}

static aa_rfcomm_status handle_uih(aa_rfcomm_server *srv, const aa_rfcomm_frame *frame,
                                   uint8_t *reply, size_t reply_cap, size_t *pos,
                                   aa_rfcomm_stream *app)
{
    const uint8_t *info = frame->info;
    size_t info_len = frame->info_len;
    size_t skip = 0u;

    if (frame->dlci == AA_RFCOMM_DLCI_CONTROL)
        return handle_mcc(srv, info, info_len, reply, reply_cap, pos);

    if (frame->dlci != srv->channel) {
        srv->ignored++;
        return AA_RFCOMM_OK;
    }
    if (srv->state != AA_RFCOMM_OPEN && srv->state != AA_RFCOMM_NEGOTIATED) {
        srv->errors++;
        return AA_RFCOMM_OK;
    }
    if (info_len == 0u) {
        srv->ignored++;
        return AA_RFCOMM_OK;
    }

    if (srv->credit_mode) {
        const uint8_t granted = info[0];

        skip = 1u;
        if (granted > 0u) {
            const uint16_t total = (uint16_t)((uint16_t)srv->peer_credits_left + (uint16_t)granted);
            srv->peer_credits_left = (uint8_t)(total > 255u ? 255u : total);
        }
        if (srv->credits_left > 0u)
            srv->credits_left--;
        else
            srv->credit_violations++;
    }

    srv->data_frames++;
    if (info_len > skip) {
        const size_t payload = info_len - skip;

        if (app == NULL || app->data == NULL || app->len + payload > app->cap) {
            srv->errors++;
            return AA_RFCOMM_ERR_BUFFER;
        }
        memcpy(app->data + app->len, info + skip, payload);
        app->len += payload;
        app->frames++;
    }

    return AA_RFCOMM_OK;
}

static aa_rfcomm_status handle_frame(aa_rfcomm_server *srv, const aa_rfcomm_frame *frame,
                                     uint8_t *reply, size_t reply_cap, size_t *pos,
                                     aa_rfcomm_stream *app)
{
    srv->frames++;

    if (frame->type == AA_RFCOMM_SABM) {
        if (frame->dlci == AA_RFCOMM_DLCI_CONTROL) {
            srv->state = AA_RFCOMM_MUX;
            return emit(reply, reply_cap, pos, frame->dlci, false, AA_RFCOMM_UA, frame->pf, NULL, 0u);
        }
        if (frame->dlci != srv->channel) {
            srv->ignored++;
            return emit(reply, reply_cap, pos, frame->dlci, false, AA_RFCOMM_DM, frame->pf, NULL, 0u);
        }
        if (srv->state == AA_RFCOMM_CLOSED) {
            srv->errors++;
            return emit(reply, reply_cap, pos, frame->dlci, false, AA_RFCOMM_DM, frame->pf, NULL, 0u);
        }
        srv->state = AA_RFCOMM_OPEN;
        return emit(reply, reply_cap, pos, frame->dlci, false, AA_RFCOMM_UA, frame->pf, NULL, 0u);
    }

    if (frame->type == AA_RFCOMM_DISC) {
        if (frame->dlci == AA_RFCOMM_DLCI_CONTROL) {
            srv->state = AA_RFCOMM_CLOSED;
        } else if (frame->dlci == srv->channel) {
            srv->state = AA_RFCOMM_MUX;
            srv->msc_seen = false;
        } else {
            srv->ignored++;
        }
        return emit(reply, reply_cap, pos, frame->dlci, false, AA_RFCOMM_UA, frame->pf, NULL, 0u);
    }

    if (frame->type == AA_RFCOMM_UIH)
        return handle_uih(srv, frame, reply, reply_cap, pos, app);

    srv->ignored++;
    return AA_RFCOMM_OK;
}

/* Returns 1 when a frame was parsed (used is set), 0 when more bytes are needed,
 * -1 when the buffer does not start with a plausible frame and one byte has to
 * be skipped, -2 on an FCS mismatch (also a one-byte resync). */
static int parse_one(const uint8_t *buf, size_t len, aa_rfcomm_frame *frame, size_t *used,
                     bool *need_more)
{
    size_t pos = 2u;
    uint32_t length;
    size_t total;

    *need_more = false;
    *used = 0u;

    if (len < 1u) {
        *need_more = true;
        return 0;
    }
    if ((buf[0] & AA_RFCOMM_EA) == 0u)
        return -1;
    if (len < 2u) {
        *need_more = true;
        return 0;
    }
    if ((buf[pos] & AA_RFCOMM_EA) != 0u) {
        length = (uint32_t)(buf[pos] >> 1);
        pos += 1u;
    } else {
        if (len < pos + 2u) {
            *need_more = true;
            return 0;
        }
        if ((buf[pos + 1u] & AA_RFCOMM_EA) == 0u)
            return -1;
        length = (uint32_t)(buf[pos] >> 1) | ((uint32_t)(buf[pos + 1u] >> 1) << 7);
        pos += 2u;
    }
    if (length > AA_RFCOMM_MAX_INFO)
        return -1;

    total = pos + (size_t)length + 1u;
    if (len < total) {
        *need_more = true;
        return 0;
    }
    if (!aa_rfcomm_fcs_ok(buf, total))
        return -2;

    frame->address = buf[0];
    frame->dlci = (uint8_t)(buf[0] >> 2);
    frame->command = (buf[0] & AA_RFCOMM_CR) != 0u;
    frame->control = buf[1];
    frame->type = (uint8_t)(buf[1] & AA_RFCOMM_TYPE_MASK);
    frame->pf = (buf[1] & AA_RFCOMM_PF) != 0u;
    frame->info = buf + pos;
    frame->info_len = (size_t)length;

    *used = total;
    return 1;
}

aa_rfcomm_status aa_rfcomm_decode(const uint8_t *buf, size_t len, aa_rfcomm_frame *frame,
                                 size_t *used)
{
    bool need_more = false;
    size_t consumed = 0u;
    const int verdict = parse_one(buf, len, frame, &consumed, &need_more);

    if (used != NULL)
        *used = consumed;
    if (verdict == 1)
        return AA_RFCOMM_OK;
    if (verdict == 0)
        return AA_RFCOMM_END;
    if (verdict == -2)
        return AA_RFCOMM_ERR_FCS;

    return AA_RFCOMM_ERR_LENGTH;
}

aa_rfcomm_status aa_rfcomm_server_consume(aa_rfcomm_server *srv, const uint8_t *data, size_t len,
                                          uint8_t *reply, size_t reply_cap, size_t *reply_len,
                                          aa_rfcomm_stream *app)
{
    aa_rfcomm_status status = AA_RFCOMM_OK;
    size_t pos = 0u;

    if (srv == NULL || reply == NULL || reply_len == NULL)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (data == NULL && len != 0u)
        return AA_RFCOMM_ERR_ARGUMENT;

    *reply_len = 0u;
    if (app != NULL) {
        app->len = 0u;
        app->frames = 0u;
    }

    if (len != 0u) {
        if (len > sizeof srv->buf - srv->buf_len) {
            srv->errors++;
            return AA_RFCOMM_ERR_BUFFER;
        }
        memcpy(srv->buf + srv->buf_len, data, len);
        srv->buf_len += len;
    }

    for (;;) {
        aa_rfcomm_frame frame;
        bool need_more = false;
        size_t used = 0u;
        const int verdict = parse_one(srv->buf, srv->buf_len, &frame, &used, &need_more);

        if (verdict == 0) {
            /* Either a partial frame (wait) or a false header that would eat the
             * stream (skip to the first offset that does parse a whole frame). */
            size_t skip = 0u;
            bool found = false;

            (void)need_more;
            for (size_t probe = 1u; probe < AA_RFCOMM_LOOKAHEAD; probe++) {
                aa_rfcomm_frame candidate;
                bool more = false;
                size_t candidate_used = 0u;

                if (probe >= srv->buf_len)
                    break;
                if (parse_one(srv->buf + probe, srv->buf_len - probe, &candidate, &candidate_used,
                              &more) == 1) {
                    skip = probe;
                    found = true;
                    break;
                }
            }
            if (!found)
                break;
            memmove(srv->buf, srv->buf + skip, srv->buf_len - skip);
            srv->buf_len -= skip;
            srv->resyncs++;
            continue;
        }
        if (verdict < 0) {
            if (verdict == -2)
                srv->dropped_fcs++;
            else
                srv->errors++;
            memmove(srv->buf, srv->buf + 1u, srv->buf_len - 1u);
            srv->buf_len--;
            continue;
        }

        status = handle_frame(srv, &frame, reply, reply_cap, &pos, app);
        memmove(srv->buf, srv->buf + used, srv->buf_len - used);
        srv->buf_len -= used;
        if (status != AA_RFCOMM_OK)
            break;
    }

    *reply_len = pos;
    return status;
}

aa_rfcomm_status aa_rfcomm_server_send(aa_rfcomm_server *srv, const uint8_t *data, size_t len,
                                       bool pf, uint8_t *out, size_t out_cap, size_t *out_len)
{
    uint8_t info[AA_RFCOMM_MAX_INFO];
    size_t info_len = 0u;

    if (srv == NULL || out == NULL || out_len == NULL)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (data == NULL && len != 0u)
        return AA_RFCOMM_ERR_ARGUMENT;
    if (srv->state != AA_RFCOMM_OPEN && srv->state != AA_RFCOMM_NEGOTIATED)
        return AA_RFCOMM_ERR_STATE;

    if (srv->credit_mode) {
        /* Refresh the whole window with every write: over-granting is legal and
         * never stalls the phone, which matters more here than an exact count. */
        srv->credits_left = srv->credits;
        info[info_len++] = srv->credits;
        if (srv->peer_credits_left > 0u)
            srv->peer_credits_left--;
        else
            return AA_RFCOMM_ERR_STATE;
    }
    if (len != 0u) {
        if (len > sizeof info - info_len)
            return AA_RFCOMM_ERR_LENGTH;
        memcpy(info + info_len, data, len);
        info_len += len;
    }

    return aa_rfcomm_encode(srv->channel, true, AA_RFCOMM_UIH, pf, info, info_len, out, out_cap,
                            out_len);
}

const char *aa_rfcomm_state_name(aa_rfcomm_state state)
{
    switch (state) {
    case AA_RFCOMM_CLOSED:
        return "closed";
    case AA_RFCOMM_MUX:
        return "mux";
    case AA_RFCOMM_NEGOTIATED:
        return "negotiated";
    case AA_RFCOMM_OPEN:
        return "open";
    }
    return "unknown";
}

const char *aa_rfcomm_status_name(aa_rfcomm_status status)
{
    switch (status) {
    case AA_RFCOMM_OK:
        return "ok";
    case AA_RFCOMM_END:
        return "end";
    case AA_RFCOMM_ERR_ARGUMENT:
        return "argument";
    case AA_RFCOMM_ERR_STATE:
        return "state";
    case AA_RFCOMM_ERR_LENGTH:
        return "length";
    case AA_RFCOMM_ERR_BUFFER:
        return "buffer";
    case AA_RFCOMM_ERR_FCS:
        return "fcs";
    case AA_RFCOMM_ERR_UNKNOWN:
        return "unknown";
    }
    return "unknown";
}
