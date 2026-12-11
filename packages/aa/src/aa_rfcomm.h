/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Experimental standalone RFCOMM (TS 07.10) server/frame layer. It is not
 * currently wired to the target car's vendor-owned vbtd/BSA transport.
 *
 * In this standalone path, the phone opens L2CAP PSM 3, starts RFCOMM DLCI 0,
 * and negotiates the data channel advertised by aa_sdp.h before WPP packets.
 * Do not assume the test fixture's channel 8 is the vehicle channel: an external
 * IONIQ 6 report for the same Gen5W 260128 family (CE_E prefix; local target
 * is IONIQ 5/NE_E) observed vendor ListenSPP selecting RFCOMM channel 3. The vendor-owned ListenSPP/tap route is a separate path.
 *
 * Frame, pinned from GSM 07.10 TS 101 369 and cross-checked against the
 * Bluedroid receiver (system/stack/rfcomm):
 *
 *   [address u8][control u8][length 1-2 octets][information][FCS u8]
 *   address  bits 2..7 DLCI, bit 1 C/R, bit 0 EA = 1
 *   control  bits 4 P/F, the type is the octet with bit 4 masked off
 *            (SABM 0x2F, UA 0x63, DM 0x0F, DISC 0x43, UIH 0xEF)
 *   length   one octet (len << 1 | 1) below 128, else two octets, 7 bits each,
 *            EA set on the last one
 *   FCS      CRC-8, polynomial 0x07, initial value 0xFF, transmitted as the
 *            one's complement; the receiver re-runs the CRC over data + FCS and
 *            expects the constant 0xCF ("reversed table", Bluedroid rfc_utils)
 *
 * Multiplexer commands travel as UIH frames on DLCI 0 whose first information
 * octet is the command (PN 0x83, MSC 0xE3, RPN 0x93, RLS 0x53, FCON 0xA3,
 * FCOFF 0x63, TEST 0x23, NSC 0x13).  Bit 1 of that octet is the C/R bit.
 *
 * Two things this file does not pretend to know, both named because a capture
 * would settle them in one minute:
 *   - whether a multiplexer *response* clears the C/R bit of the command octet
 *     (this code does, per the spec's command/response split) or echoes the
 *     command octet unchanged.  aa_rfcomm_server.mcc_echo_cr flips it;
 *   - which byte order the PN max-frame-size field uses (Bluedroid writes it
 *     big-endian, the Linux kernel little-endian).  The parser reads both and
 *     prefers the reading that yields a plausible MTU, the reply is written in
 *     the order the peer used.
 *
 * Order enforced on the head-unit side, because a phone that skips a step is
 * broken and guessing around it only hides the fault:
 *   SABM 0 -> UA 0 (mux up), PN -> PN reply, SABM N -> UA N, MSC -> MSC reply,
 *   then UIH data with a leading credit octet.
 *
 * Nothing here allocates or performs I/O.  The receive buffer makes the object
 * about 4 KiB, so keep it off a small stack.
 */

#ifndef AA_RFCOMM_H
#define AA_RFCOMM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AA_RFCOMM_MAX_INFO 1011u
#define AA_RFCOMM_DEFAULT_MTU 990u
#define AA_RFCOMM_MAX_FRAME (AA_RFCOMM_MAX_INFO + 5u)
#define AA_RFCOMM_BUFFER 4096u
#define AA_RFCOMM_DLCI_CONTROL 0u
#define AA_RFCOMM_MCC_LEN_PN 9u
#define AA_RFCOMM_MCC_LEN_MSC 3u
#define AA_RFCOMM_FLOW_CREDIT 0xF0u
#define AA_RFCOMM_DEFAULT_CREDITS 7u

/* How far the receiver looks ahead for a real frame when the buffered bytes do
 * not form one but a later offset does.  Without this, one false header (an
 * address octet followed by a long length) would swallow the rest of the
 * stream, because a header alone is not self-validating. */
#define AA_RFCOMM_LOOKAHEAD 4u

/* Control octets as they appear on the wire, before masking. */
#define AA_RFCOMM_SABM 0x2Fu
#define AA_RFCOMM_UA 0x63u
#define AA_RFCOMM_DM 0x0Fu
#define AA_RFCOMM_DISC 0x43u
#define AA_RFCOMM_UIH 0xEFu

#define AA_RFCOMM_TYPE_MASK 0xEFu
#define AA_RFCOMM_PF 0x10u
#define AA_RFCOMM_CR 0x02u
#define AA_RFCOMM_EA 0x01u

/* Multiplexer command octets (command form, C/R set). */
#define AA_RFCOMM_MCC_TEST 0x23u
#define AA_RFCOMM_MCC_FCON 0xA3u
#define AA_RFCOMM_MCC_FCOFF 0x63u
#define AA_RFCOMM_MCC_MSC 0xE3u
#define AA_RFCOMM_MCC_RPN 0x93u
#define AA_RFCOMM_MCC_RLS 0x53u
#define AA_RFCOMM_MCC_PN 0x83u
#define AA_RFCOMM_MCC_NSC 0x13u

typedef enum {
    AA_RFCOMM_OK = 0,
    AA_RFCOMM_END = 1,
    AA_RFCOMM_ERR_ARGUMENT = -1,
    AA_RFCOMM_ERR_STATE = -2,
    AA_RFCOMM_ERR_LENGTH = -3,
    AA_RFCOMM_ERR_BUFFER = -4,
    AA_RFCOMM_ERR_FCS = -5,
    AA_RFCOMM_ERR_UNKNOWN = -6
} aa_rfcomm_status;

typedef enum {
    AA_RFCOMM_CLOSED = 0,
    AA_RFCOMM_MUX = 1,
    AA_RFCOMM_NEGOTIATED = 2,
    AA_RFCOMM_OPEN = 3
} aa_rfcomm_state;

typedef struct {
    uint8_t address;
    uint8_t dlci;
    bool command;
    uint8_t control;
    uint8_t type;
    bool pf;
    const uint8_t *info;
    size_t info_len;
} aa_rfcomm_frame;

typedef struct {
    uint8_t octet;
    uint8_t dlci_octet;
    uint8_t dlci;
    bool address_form;
    uint8_t flow;
    uint8_t priority;
    uint8_t ack_timer;
    uint16_t mtu;
    bool mtu_big_endian;
    uint8_t max_retrans;
    uint8_t credits;
} aa_rfcomm_pn;

/* Bytes the layer above receives: RFCOMM is a stream, so several data frames in
 * one chunk arrive concatenated, exactly as a socket would deliver them. */
typedef struct {
    uint8_t *data;
    size_t cap;
    size_t len;
    uint32_t frames;
} aa_rfcomm_stream;

typedef struct {
    aa_rfcomm_state state;
    uint8_t channel;
    uint16_t mtu;
    uint8_t credits;
    uint8_t credits_left;
    uint8_t peer_credits_left;
    bool credit_mode;
    bool mcc_echo_cr;
    aa_rfcomm_pn peer;
    uint8_t v24;
    bool msc_seen;
    uint32_t frames;
    uint32_t data_frames;
    uint32_t ignored;
    uint32_t errors;
    uint32_t dropped_fcs;
    uint32_t resyncs;
    uint32_t credit_violations;
    size_t buf_len;
    uint8_t buf[AA_RFCOMM_BUFFER];
} aa_rfcomm_server;

/* CRC-8 of GSM 07.10, over everything that precedes the FCS octet. */
uint8_t aa_rfcomm_fcs(const uint8_t *data, size_t len);

/* True when frame[len - 1] is the FCS of frame[0 .. len - 2]. */
bool aa_rfcomm_fcs_ok(const uint8_t *frame, size_t len);

aa_rfcomm_status aa_rfcomm_encode(uint8_t dlci, bool command, uint8_t type, bool pf,
                                 const uint8_t *info, size_t info_len, uint8_t *out, size_t out_cap,
                                 size_t *out_len);

/* Parse exactly one frame at the start of buf: AA_RFCOMM_OK with *used set, or
 * AA_RFCOMM_END when more bytes are needed, AA_RFCOMM_ERR_FCS on a checksum
 * mismatch and AA_RFCOMM_ERR_LENGTH when the bytes do not start a frame. */
aa_rfcomm_status aa_rfcomm_decode(const uint8_t *buf, size_t len, aa_rfcomm_frame *frame,
                                 size_t *used);

aa_rfcomm_status aa_rfcomm_pn_parse(const uint8_t *info, size_t info_len, aa_rfcomm_pn *pn);

/* Reply to a peer PN: our MTU and credits, in the peer's byte order and DLCI
 * form.  info must have room for AA_RFCOMM_MCC_LEN_PN octets. */
aa_rfcomm_status aa_rfcomm_pn_reply(const aa_rfcomm_pn *peer, uint16_t mtu, uint8_t credits,
                                    bool echo_cr, uint8_t *info, size_t cap, size_t *info_len);

void aa_rfcomm_server_reset(aa_rfcomm_server *srv, uint8_t channel);

/* Consume whatever arrived, appending the frames we owe the phone to reply and
 * the user data to app.  reply_len is 0 when nothing has to go out; app->len is
 * 0 when the phone sent no user bytes.  Both may be non-zero in one call. */
aa_rfcomm_status aa_rfcomm_server_consume(aa_rfcomm_server *srv, const uint8_t *data, size_t len,
                                          uint8_t *reply, size_t reply_cap, size_t *reply_len,
                                          aa_rfcomm_stream *app);

/* Credits we are still willing to grant the peer on the data channel. */
uint8_t aa_rfcomm_server_credits(const aa_rfcomm_server *srv);

/* Write user data to the phone: one UIH frame on the data channel, with the
 * credit octet the peer asked for.  Refused before the channel is open and when
 * the peer granted us no credit. */
aa_rfcomm_status aa_rfcomm_server_send(aa_rfcomm_server *srv, const uint8_t *data, size_t len,
                                      bool pf, uint8_t *out, size_t out_cap, size_t *out_len);

const char *aa_rfcomm_state_name(aa_rfcomm_state state);
const char *aa_rfcomm_status_name(aa_rfcomm_status status);

#ifdef __cplusplus
}
#endif

#endif /* AA_RFCOMM_H */
