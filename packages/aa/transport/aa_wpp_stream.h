/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Bounded stream reassembler for WPP BT packets supplied by a transport tap.
 * This module performs no FIFO, D-Bus, BSA, socket, or credential I/O.
 */
#ifndef AA_WPP_STREAM_H
#define AA_WPP_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../src/aa_btboot.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AA_WPP_STREAM_BUFFER_CAP (AA_BTBOOT_MAX_PACKET * 16u)

typedef enum {
    AA_WPP_STREAM_OK = 0,
    AA_WPP_STREAM_PACKET = 1,
    AA_WPP_STREAM_NEED_MORE = 2,
    AA_WPP_STREAM_ERR_ARGUMENT = -1,
    AA_WPP_STREAM_ERR_BUFFER = -2,
    AA_WPP_STREAM_ERR_LENGTH = -3
} aa_wpp_stream_status;

typedef struct {
    uint8_t bytes[AA_WPP_STREAM_BUFFER_CAP];
    size_t len;
    bool length_includes_message_id;
    uint32_t packets;
    uint32_t errors;
} aa_wpp_stream;

/* Initialize with the peer's framing convention. The observed HU WPP convention
 * is body-only length (false); true is retained for compatibility peers. */
void aa_wpp_stream_reset(aa_wpp_stream *stream, bool length_includes_message_id);

/* Append bytes from a read. On buffer overflow, state is left unchanged so the
 * caller can drain complete packets and retry the unconsumed input chunk. */
aa_wpp_stream_status aa_wpp_stream_feed(aa_wpp_stream *stream, const uint8_t *data, size_t len);

/* Extract one complete packet. NEED_MORE means the buffered stream is a valid
 * partial header/body. On malformed length the buffered stream is cleared. A
 * short output buffer does not consume the packet. */
aa_wpp_stream_status aa_wpp_stream_next(aa_wpp_stream *stream, uint16_t *message_id,
                                        uint8_t *body, size_t body_cap, size_t *body_len);

const char *aa_wpp_stream_status_name(aa_wpp_stream_status status);

#ifdef __cplusplus
}
#endif
#endif /* AA_WPP_STREAM_H */
