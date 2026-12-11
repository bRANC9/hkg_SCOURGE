/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Android Auto native-path TCP relay. The phone connects to the AP-facing
 * listener; the relay opens the vendor AppProjection TCP server only after the
 * phone arrives. Payload bytes are forwarded without inspection or logging.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "aa_event_log.h"

#define RELAY_DEFAULT_BIND "0.0.0.0"
#define RELAY_DEFAULT_LISTEN_PORT 5277u
#define RELAY_DEFAULT_CORE_ADDRESS "127.0.0.1"
#define RELAY_DEFAULT_CORE_PORT 5278u
#define RELAY_BUFFER_SIZE 16384u
#define RELAY_POLL_MS 500
#define RELAY_DEFAULT_IDLE_SECONDS 90u
#define RELAY_CONNECT_MS 5000

typedef struct {
    int source_fd;
    int dest_fd;
    uint8_t bytes[RELAY_BUFFER_SIZE];
    size_t offset;
    size_t length;
    bool source_eof;
    bool write_shutdown;
    uint64_t forwarded;
    int read_error;
    int write_error;
} relay_direction;

static volatile sig_atomic_t g_stop;

static void on_signal(int signum)
{
    (void)signum;
    g_stop = 1;
}

static bool parse_port(const char *text, uint16_t *port)
{
    if (text == NULL || text[0] == '\0' || port == NULL)
        return false;
    char *end = NULL;
    errno = 0;
    const unsigned long value = strtoul(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value == 0u || value > 65535u)
        return false;
    *port = (uint16_t)value;
    return true;
}

static bool set_nonblock(int fd)
{
    const int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static int connect_ipv4(const char *address, uint16_t port)
{
    struct sockaddr_in peer;
    memset(&peer, 0, sizeof peer);
    peer.sin_family = AF_INET;
    peer.sin_port = htons(port);
    if (inet_pton(AF_INET, address, &peer.sin_addr) != 1) {
        errno = EINVAL;
        return -1;
    }
    const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    int rc = set_nonblock(fd) ? connect(fd, (const struct sockaddr *)&peer, sizeof peer) : -1;
    if (rc < 0 && errno == EINPROGRESS) {
        struct pollfd ready = { .fd = fd, .events = POLLOUT };
        rc = poll(&ready, 1u, RELAY_CONNECT_MS);
        if (rc == 0) {
            errno = ETIMEDOUT;
            rc = -1;
        } else if (rc > 0) {
            int error = 0;
            socklen_t len = sizeof error;
            rc = getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &len);
            if (rc == 0 && error != 0) { errno = error; rc = -1; }
        }
    }
    if (rc < 0) {
        const int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}

static void compact(relay_direction *direction)
{
    if (direction->offset == 0u)
        return;
    if (direction->length != 0u)
        memmove(direction->bytes, direction->bytes + direction->offset,
                direction->length);
    direction->offset = 0u;
}

static void read_direction(relay_direction *direction)
{
    if (direction->source_eof)
        return;
    compact(direction);
    const size_t space = sizeof direction->bytes - direction->length;
    if (space == 0u)
        return;
    const ssize_t n = recv(direction->source_fd, direction->bytes + direction->length,
                          space, 0);
    if (n == 0) {
        direction->source_eof = true;
    } else if (n > 0) {
        direction->length += (size_t)n;
    } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        direction->read_error = errno;
        direction->source_eof = true;
    }
}

static void write_direction(relay_direction *direction)
{
    if (direction->length == 0u)
        return;
    const ssize_t n = send(direction->dest_fd, direction->bytes + direction->offset,
                           direction->length, MSG_NOSIGNAL);
    if (n > 0) {
        direction->forwarded += (uint64_t)n;
        direction->offset += (size_t)n;
        direction->length -= (size_t)n;
        if (direction->length == 0u)
            direction->offset = 0u;
    } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
        direction->write_error = errno;
        direction->source_eof = true;
        direction->length = 0u;
        direction->offset = 0u;
    }
}

static void propagate_half_close(relay_direction *direction)
{
    if (direction->source_eof && direction->length == 0u && !direction->write_shutdown) {
        (void)shutdown(direction->dest_fd, SHUT_WR);
        direction->write_shutdown = true;
    }
}

static int64_t monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) return 0;
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void relay_pair(int phone, int core, uint64_t session, uint16_t idle_seconds)
{
    relay_direction phone_to_core = {
        .source_fd = phone, .dest_fd = core
    };
    relay_direction core_to_phone = {
        .source_fd = core, .dest_fd = phone
    };
    int poll_error = 0;
    const char *reason = "stopped";
    int64_t last_progress = monotonic_ms();
    while (!g_stop) {
        if (monotonic_ms() - last_progress >= (int64_t)idle_seconds * 1000) {
            reason = "idle_timeout";
            break;
        }
        propagate_half_close(&phone_to_core);
        propagate_half_close(&core_to_phone);
        if (phone_to_core.source_eof && core_to_phone.source_eof &&
            phone_to_core.length == 0u && core_to_phone.length == 0u) {
            reason = phone_to_core.read_error || phone_to_core.write_error ||
                     core_to_phone.read_error || core_to_phone.write_error ? "io_error" : "eof";
            break;
        }

        struct pollfd fds[2];
        fds[0].fd = phone;
        fds[0].events = 0;
        fds[0].revents = 0;
        if (!phone_to_core.source_eof && phone_to_core.length < sizeof phone_to_core.bytes)
            fds[0].events |= POLLIN;
        if (core_to_phone.length != 0u)
            fds[0].events |= POLLOUT;
        fds[1].fd = core;
        fds[1].events = 0;
        fds[1].revents = 0;
        if (!core_to_phone.source_eof && core_to_phone.length < sizeof core_to_phone.bytes)
            fds[1].events |= POLLIN;
        if (phone_to_core.length != 0u)
            fds[1].events |= POLLOUT;

        if (!fds[0].events) fds[0].fd = -1;
        if (!fds[1].events) fds[1].fd = -1;
        const uint64_t forwarded = phone_to_core.forwarded + core_to_phone.forwarded;
        const int ready = poll(fds, 2u, RELAY_POLL_MS);
        if (ready < 0) {
            if (errno == EINTR) continue;
            poll_error = errno;
            reason = "poll_error";
            break;
        }
        if (ready == 0)
            continue;
        if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
            read_direction(&phone_to_core);
        if ((fds[1].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
            read_direction(&core_to_phone);
        if ((fds[0].revents & POLLOUT) != 0)
            write_direction(&core_to_phone);
        if ((fds[1].revents & POLLOUT) != 0)
            write_direction(&phone_to_core);
        if (phone_to_core.forwarded + core_to_phone.forwarded != forwarded)
            last_progress = monotonic_ms();
        if ((fds[0].revents | fds[1].revents) & POLLNVAL) {
            poll_error = EBADF;
            reason = "poll_error";
            break;
        }
    }
    aa_event_log("event=session_closed session=%" PRIu64 " reason=%s poll_errno=%d"
            " phone_to_core_bytes=%" PRIu64 " core_to_phone_bytes=%" PRIu64
            " phone_read_errno=%d core_write_errno=%d core_read_errno=%d phone_write_errno=%d\n",
            session, reason, poll_error, phone_to_core.forwarded, core_to_phone.forwarded,
            phone_to_core.read_error, phone_to_core.write_error,
            core_to_phone.read_error, core_to_phone.write_error);
}

static void usage(const char *program)
{
    fprintf(stderr, "usage: %s [--bind IPv4] [--listen-port N] [--core-address IPv4] [--core-port N] [--event-log FILE] [--idle-seconds N]\n", program);
}

int main(int argc, char **argv)
{
    const char *bind_address = RELAY_DEFAULT_BIND;
    const char *core_address = RELAY_DEFAULT_CORE_ADDRESS;
    uint16_t listen_port = RELAY_DEFAULT_LISTEN_PORT;
    uint16_t core_port = RELAY_DEFAULT_CORE_PORT;
    uint16_t idle_seconds = RELAY_DEFAULT_IDLE_SECONDS;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
        if (i + 1 >= argc) {
            usage(argv[0]);
            return 2;
        }
        const char *value = argv[++i];
        if (strcmp(argv[i - 1], "--bind") == 0)
            bind_address = value;
        else if (strcmp(argv[i - 1], "--listen-port") == 0) {
            if (!parse_port(value, &listen_port)) return 2;
        } else if (strcmp(argv[i - 1], "--event-log") == 0)
            aa_event_log_path = value;
        else if (strcmp(argv[i - 1], "--core-address") == 0)
            core_address = value;
        else if (strcmp(argv[i - 1], "--core-port") == 0) {
            if (!parse_port(value, &core_port)) return 2;
        } else if (strcmp(argv[i - 1], "--idle-seconds") == 0) {
            if (!parse_port(value, &idle_seconds)) return 2;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    struct sockaddr_in local;
    memset(&local, 0, sizeof local);
    local.sin_family = AF_INET;
    local.sin_port = htons(listen_port);
    if (inet_pton(AF_INET, bind_address, &local.sin_addr) != 1)
        return 2;
    const int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listener < 0) {
        aa_event_log("event=listener_failed stage=socket errno=%d\n", errno);
        return 1;
    }
    int reuse = 1;
    (void)setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
    if (bind(listener, (const struct sockaddr *)&local, sizeof local) != 0 ||
        listen(listener, 8) != 0 || !set_nonblock(listener)) {
        aa_event_log("event=listener_failed stage=setup errno=%d\n", errno);
        close(listener);
        return 1;
    }
    (void)signal(SIGPIPE, SIG_IGN);
    (void)signal(SIGTERM, on_signal);
    (void)signal(SIGINT, on_signal);
    aa_event_log("event=listening listen_port=%u core_port=%u\n",
            (unsigned)listen_port, (unsigned)core_port);
    uint64_t session = 0u;
    while (!g_stop) {
        struct pollfd pfd = { .fd = listener, .events = POLLIN, .revents = 0 };
        const int ready = poll(&pfd, 1u, RELAY_POLL_MS);
        if (ready < 0) {
            if (errno == EINTR) continue;
            aa_event_log("event=listener_failed stage=poll errno=%d\n", errno);
            break;
        }
        if (ready == 0 || (pfd.revents & POLLIN) == 0)
            continue;
        const int phone = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
        if (phone < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            aa_event_log("event=listener_failed stage=accept errno=%d\n", errno);
            break;
        }
        /* Connect-on-accept avoids the vendor core sending its first WPP bytes
         * before the phone has a socket ready to receive them. */
        session++;
        aa_event_log("event=phone_accepted session=%" PRIu64 "\n", session);
        const int core = connect_ipv4(core_address, core_port);
        if (core < 0) {
            aa_event_log("event=session_closed session=%" PRIu64
                    " reason=core_connect_failed errno=%d\n", session, errno);
        } else {
            aa_event_log("event=core_connected session=%" PRIu64 "\n", session);
            if (set_nonblock(phone)) {
                relay_pair(phone, core, session, idle_seconds);
            } else {
                aa_event_log("event=session_closed session=%" PRIu64
                        " reason=phone_setup_failed errno=%d\n", session, errno);
            }
            close(core);
        }
        close(phone);
    }
    close(listener);
    return 0;
}
