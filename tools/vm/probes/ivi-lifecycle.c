/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/* Synthetic, EGL-independent IVI lifecycle probe for a disposable VM.
 * No video, controller operations or overlapping owners. */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static void fail(const char *msg)
{
    fprintf(stderr, "ivi-lifecycle: %s\n", msg);
    exit(1);
}

static void transfer(int fd, void *data, size_t size, int sending)
{
    unsigned char *p = data;
    while (size) {
        ssize_t n = sending ? send(fd, p, size, MSG_NOSIGNAL) : recv(fd, p, size, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) fail(sending ? "send failed" : "reply timed out or disconnected");
        p += n;
        size -= (size_t)n;
    }
}

static void request(int fd, uint32_t object, uint32_t opcode, const void *args, size_t size)
{
    uint32_t head[2] = {object, ((uint32_t)(size + sizeof head) << 16) | opcode};
    transfer(fd, head, sizeof head, 1);
    if (size) transfer(fd, (void *)args, size, 1);
}

static void sync_to(int fd, uint32_t callback, uint32_t globals[2])
{
    request(fd, 1, 0, &callback, sizeof callback);
    for (unsigned i = 0; i < 512; i++) {
        uint32_t head[2], body[1024];
        transfer(fd, head, sizeof head, 0);
        const uint32_t size = head[1] >> 16, op = head[1] & 0xffff;
        if (size < sizeof head || size - sizeof head > sizeof body) fail("invalid reply size");
        transfer(fd, body, size - sizeof head, 0);
        if (head[0] == 1 && op == 0) fail("Wayland protocol error");
        if (head[0] == callback && op == 0) return;
        if (globals && head[0] == 2 && op == 0 && size >= 20) {
            size_t len = body[1];
            if (len > size - 20 || len == 0) continue;
            const char *name = (const char *)(body + 2);
            if (len == sizeof "wl_compositor" && !memcmp(name, "wl_compositor", len)) globals[0] = body[0];
            if (len == sizeof "ivi_application" && !memcmp(name, "ivi_application", len)) globals[1] = body[0];
        }
    }
    fail("callback not received");
}

static void bind_global(int fd, uint32_t global, const char *interface, uint32_t object)
{
    uint32_t args[10] = {global, (uint32_t)strlen(interface) + 1};
    size_t words = (args[1] + 3u) / 4u;
    memcpy(args + 2, interface, args[1]);
    args[2 + words] = 1;
    args[3 + words] = object;
    request(fd, 2, 0, args, (words + 4) * sizeof args[0]);
}

int main(void)
{
    const char *socket_path = "/tmp/aa-ivi-drm/wayland-aa-vm";
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s", socket_path);
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct timeval limit = {.tv_sec = 2};
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit) ||
        connect(fd, (struct sockaddr *)&addr, sizeof addr)) fail("VM Wayland socket unavailable");
    const uint32_t registry = 2;
    uint32_t globals[2] = {0};
    request(fd, 1, 1, &registry, sizeof registry);
    sync_to(fd, 3, globals);
    if (!globals[0] || !globals[1]) fail("missing compositor or IVI application");
    bind_global(fd, globals[0], "wl_compositor", 4);
    bind_global(fd, globals[1], "ivi_application", 5);
    for (uint32_t i = 0; i < 2; i++) {
        const uint32_t surface = 6 + 4 * i, role = surface + 1;
        const uint32_t args[] = {4010, surface, role};
        request(fd, 4, 0, &surface, sizeof surface);
        request(fd, 5, 0, args, sizeof args);
        sync_to(fd, surface + 2, NULL);
        printf("IVI_CREATE_ACK id=4010 cycle=%u\n", i + 1);
        request(fd, role, 0, NULL, 0);
        request(fd, surface, 0, NULL, 0);
        sync_to(fd, surface + 3, NULL);
        printf("IVI_DESTROY_ACK id=4010 cycle=%u\n", i + 1);
    }
    close(fd);
    return 0;
}
