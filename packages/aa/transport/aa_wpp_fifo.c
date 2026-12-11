/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#define _GNU_SOURCE
#include "aa_wpp_fifo.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define AA_WPP_FIFO_READ_CHUNK 1024u

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return -1;
    return (int64_t)ts.tv_sec * 1000 + (int64_t)(ts.tv_nsec / 1000000L);
}

static int remaining_ms(int timeout_ms, int64_t started)
{
    if (timeout_ms < 0)
        return -1;
    if (started < 0)
        return timeout_ms;
    const int64_t now = monotonic_ms();
    if (now < 0)
        return timeout_ms;
    const int64_t elapsed = now - started;
    if (elapsed >= timeout_ms)
        return 0;
    return timeout_ms - (int)elapsed;
}

static aa_wpp_fifo_status wait_fd(int fd, short events, int timeout_ms)
{
    struct pollfd pfd = { .fd = fd, .events = events, .revents = 0 };
    int rc;
    do {
        rc = poll(&pfd, 1u, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0)
        return AA_WPP_FIFO_TIMEOUT;
    if (rc < 0 || (pfd.revents & POLLNVAL) != 0)
        return AA_WPP_FIFO_ERR_IO;
    if ((pfd.revents & events) == 0 && (pfd.revents & (POLLERR | POLLHUP)) != 0)
        return AA_WPP_FIFO_CLOSED;
    return AA_WPP_FIFO_OK;
}

aa_wpp_fifo_status aa_wpp_fifo_init_fds(aa_wpp_fifo *fifo, int rx_fd, int tx_fd,
                                        bool length_includes_message_id)
{
    if (fifo == NULL || rx_fd < 0 || tx_fd < 0)
        return AA_WPP_FIFO_ERR_ARGUMENT;
    memset(fifo, 0, sizeof *fifo);
    fifo->rx_fd = rx_fd;
    fifo->tx_fd = tx_fd;
    aa_wpp_stream_reset(&fifo->rx_stream, length_includes_message_id);
    return AA_WPP_FIFO_OK;
}

aa_wpp_fifo_status aa_wpp_fifo_open_paths(aa_wpp_fifo *fifo, const char *rx_path,
                                          const char *tx_path,
                                          bool length_includes_message_id)
{
    if (fifo == NULL || rx_path == NULL || tx_path == NULL)
        return AA_WPP_FIFO_ERR_ARGUMENT;
    struct stat st;
    if (lstat(rx_path, &st) != 0 || !S_ISFIFO(st.st_mode) ||
        lstat(tx_path, &st) != 0 || !S_ISFIFO(st.st_mode))
        return AA_WPP_FIFO_ERR_IO;

    const int rx = open(rx_path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (rx < 0)
        return AA_WPP_FIFO_ERR_IO;
    const int tx = open(tx_path, O_WRONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (tx < 0) {
        (void)close(rx);
        return AA_WPP_FIFO_ERR_IO;
    }
    const aa_wpp_fifo_status status =
        aa_wpp_fifo_init_fds(fifo, rx, tx, length_includes_message_id);
    if (status != AA_WPP_FIFO_OK) {
        (void)close(rx);
        (void)close(tx);
        return status;
    }
    fifo->owns_rx = true;
    fifo->owns_tx = true;
    return AA_WPP_FIFO_OK;
}

void aa_wpp_fifo_close(aa_wpp_fifo *fifo)
{
    if (fifo == NULL)
        return;
    if (fifo->owns_rx && fifo->rx_fd >= 0)
        (void)close(fifo->rx_fd);
    if (fifo->owns_tx && fifo->tx_fd >= 0)
        (void)close(fifo->tx_fd);
    memset(fifo, 0, sizeof *fifo);
    fifo->rx_fd = -1;
    fifo->tx_fd = -1;
}

aa_wpp_fifo_status aa_wpp_fifo_read_packet(aa_wpp_fifo *fifo, int timeout_ms,
                                           uint16_t *message_id, uint8_t *body,
                                           size_t body_cap, size_t *body_len)
{
    if (fifo == NULL || fifo->rx_fd < 0 || message_id == NULL || body_len == NULL)
        return AA_WPP_FIFO_ERR_ARGUMENT;
    *body_len = 0u;
    const int64_t started = monotonic_ms();
    uint8_t chunk[AA_WPP_FIFO_READ_CHUNK];

    for (;;) {
        const aa_wpp_stream_status parsed = aa_wpp_stream_next(
            &fifo->rx_stream, message_id, body, body_cap, body_len);
        if (parsed == AA_WPP_STREAM_PACKET) {
            fifo->packets_read++;
            return AA_WPP_FIFO_OK;
        }
        if (parsed == AA_WPP_STREAM_ERR_BUFFER)
            return AA_WPP_FIFO_ERR_BUFFER;
        if (parsed == AA_WPP_STREAM_ERR_LENGTH) {
            fifo->errors++;
            return AA_WPP_FIFO_ERR_PROTOCOL;
        }
        if (parsed != AA_WPP_STREAM_NEED_MORE)
            return AA_WPP_FIFO_ERR_PROTOCOL;

        const int remaining = remaining_ms(timeout_ms, started);
        if (remaining == 0)
            return AA_WPP_FIFO_TIMEOUT;
        const aa_wpp_fifo_status ready = wait_fd(fifo->rx_fd, POLLIN, remaining);
        if (ready != AA_WPP_FIFO_OK)
            return ready;
        ssize_t got;
        do {
            got = read(fifo->rx_fd, chunk, sizeof chunk);
        } while (got < 0 && errno == EINTR);
        if (got == 0)
            return AA_WPP_FIFO_CLOSED;
        if (got < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            fifo->errors++;
            return AA_WPP_FIFO_ERR_IO;
        }
        if (aa_wpp_stream_feed(&fifo->rx_stream, chunk, (size_t)got) != AA_WPP_STREAM_OK) {
            fifo->errors++;
            return AA_WPP_FIFO_ERR_BUFFER;
        }
    }
}

aa_wpp_fifo_status aa_wpp_fifo_write_packet(aa_wpp_fifo *fifo, uint16_t message_id,
                                            const uint8_t *body, size_t body_len,
                                            int timeout_ms)
{
    if (fifo == NULL || fifo->tx_fd < 0 || (body == NULL && body_len != 0u))
        return AA_WPP_FIFO_ERR_ARGUMENT;
    uint8_t packet[AA_BTBOOT_MAX_PACKET];
    size_t packet_len = 0u;
    if (aa_btboot_pack(message_id, body, body_len,
                       fifo->rx_stream.length_includes_message_id, packet,
                       sizeof packet, &packet_len) != AA_BTBOOT_OK)
        return AA_WPP_FIFO_ERR_BUFFER;

    const int64_t started = monotonic_ms();
    size_t offset = 0u;
    while (offset < packet_len) {
        const int remaining = remaining_ms(timeout_ms, started);
        if (remaining == 0)
            return AA_WPP_FIFO_TIMEOUT;
        const aa_wpp_fifo_status ready = wait_fd(fifo->tx_fd, POLLOUT, remaining);
        if (ready != AA_WPP_FIFO_OK)
            return ready;
        ssize_t wrote;
        do {
            wrote = write(fifo->tx_fd, packet + offset, packet_len - offset);
        } while (wrote < 0 && errno == EINTR);
        if (wrote < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            fifo->errors++;
            return AA_WPP_FIFO_ERR_IO;
        }
        if (wrote == 0) {
            fifo->errors++;
            return AA_WPP_FIFO_ERR_IO;
        }
        offset += (size_t)wrote;
    }
    fifo->packets_written++;
    return AA_WPP_FIFO_OK;
}

const char *aa_wpp_fifo_status_name(aa_wpp_fifo_status status)
{
    switch (status) {
    case AA_WPP_FIFO_OK: return "ok";
    case AA_WPP_FIFO_TIMEOUT: return "timeout";
    case AA_WPP_FIFO_CLOSED: return "closed";
    case AA_WPP_FIFO_ERR_ARGUMENT: return "argument";
    case AA_WPP_FIFO_ERR_IO: return "io";
    case AA_WPP_FIFO_ERR_BUFFER: return "buffer";
    case AA_WPP_FIFO_ERR_PROTOCOL: return "protocol";
    }
    return "unknown";
}
