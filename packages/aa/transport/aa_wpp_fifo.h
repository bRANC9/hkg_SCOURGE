/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * POSIX FD/FIFO adapter for the transport-neutral WPP stream decoder. It does
 * not register vendor ListenSPP or issue BSA/UIPC_RX_READY ioctls.
 */
#ifndef AA_WPP_FIFO_H
#define AA_WPP_FIFO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "aa_wpp_stream.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AA_WPP_FIFO_OK = 0,
    AA_WPP_FIFO_TIMEOUT = 1,
    AA_WPP_FIFO_CLOSED = 2,
    AA_WPP_FIFO_ERR_ARGUMENT = -1,
    AA_WPP_FIFO_ERR_IO = -2,
    AA_WPP_FIFO_ERR_BUFFER = -3,
    AA_WPP_FIFO_ERR_PROTOCOL = -4
} aa_wpp_fifo_status;

typedef struct {
    int rx_fd;
    int tx_fd;
    bool owns_rx;
    bool owns_tx;
    aa_wpp_stream rx_stream;
    uint32_t packets_read;
    uint32_t packets_written;
    uint32_t errors;
} aa_wpp_fifo;

/* Use caller-owned descriptors (socketpair/pipe/FIFO tests). */
aa_wpp_fifo_status aa_wpp_fifo_init_fds(aa_wpp_fifo *fifo, int rx_fd, int tx_fd,
                                        bool length_includes_message_id);

/* Open existing FIFO paths nonblocking and own the resulting descriptors. */
aa_wpp_fifo_status aa_wpp_fifo_open_paths(aa_wpp_fifo *fifo, const char *rx_path,
                                          const char *tx_path,
                                          bool length_includes_message_id);
void aa_wpp_fifo_close(aa_wpp_fifo *fifo);

/* Return one decoded packet, timeout, EOF, or an I/O/protocol error. timeout_ms
 * is a total deadline for this call; a negative timeout waits indefinitely. */
aa_wpp_fifo_status aa_wpp_fifo_read_packet(aa_wpp_fifo *fifo, int timeout_ms,
                                           uint16_t *message_id, uint8_t *body,
                                           size_t body_cap, size_t *body_len);

/* Pack and write one WPP packet. The caller should ignore SIGPIPE for FIFO use. */
aa_wpp_fifo_status aa_wpp_fifo_write_packet(aa_wpp_fifo *fifo, uint16_t message_id,
                                            const uint8_t *body, size_t body_len,
                                            int timeout_ms);

const char *aa_wpp_fifo_status_name(aa_wpp_fifo_status status);

#ifdef __cplusplus
}
#endif
#endif /* AA_WPP_FIFO_H */
