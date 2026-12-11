/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Passive observer for Wi-Fi callback and WifiInfo setter entry points. It logs
 * only AppProjection pointer metadata to a private file; it never records the
 * socket path or WifiInfo contents, and never constructs a callback.
 * Diagnostic only; not included in any payload.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/uio.h>
#include <unistd.h>

#ifndef AA_WIFI_OBSERVER_LOG_PATH
#define AA_WIFI_OBSERVER_LOG_PATH "/rw_data/aa-native-wifi-callback-observer.log"
#endif

typedef void (*setter_fn)(void *, void *);
typedef void (*wifi_info_fn)(void *, const void *, const void *);

static int is_app_projection(void)
{
    char path[512];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1u);
    if (n <= 0)
        return 0;
    path[n] = '\0';
    size_t len = (size_t)n;
    static const char suffix[] = "/AppProjection";
    return len >= sizeof suffix - 1u &&
           strcmp(path + len - (sizeof suffix - 1u), suffix) == 0;
}

static int guarded_first_word(void *address, uintptr_t *word)
{
    if (address == NULL)
        return 0;
    struct iovec local = { .iov_base = word, .iov_len = sizeof *word };
    struct iovec remote = { .iov_base = address, .iov_len = sizeof *word };
    return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) ==
           (ssize_t)sizeof *word;
}

static void emit_line(const char *line, size_t length)
{
    int fd = open(AA_WIFI_OBSERVER_LOG_PATH,
                  O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0)
        fd = STDERR_FILENO;
    size_t offset = 0u;
    while (offset < length) {
        ssize_t n = write(fd, line + offset, length - offset);
        if (n > 0) {
            offset += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        break;
    }
    if (fd != STDERR_FILENO)
        (void)close(fd);
}

__attribute__((constructor))
static void observer_loaded(void)
{
    int target = is_app_projection();
    const char *trace = getenv("AA_WIFI_OBSERVER_TRACE_LOADS");
    if (!target && (trace == NULL || strcmp(trace, "1") != 0))
        return;
    char path[512];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1u);
    if (n <= 0)
        return;
    path[n] = '\0';
    char line[640];
    int len = snprintf(line, sizeof line,
                       "aa-wifi-callback-observer: loaded target=%d pid=%ld exe=%s\n",
                       target, (long)getpid(), path);
    if (len > 0) {
        size_t used = (size_t)len < sizeof line ? (size_t)len : sizeof line - 1u;
        emit_line(line, used);
    }
}

static void observe(const char *name, void *self, void *callback, setter_fn next,
                    void *caller)
{
    if (!is_app_projection()) {
        if (next != NULL)
            next(self, callback);
        return;
    }
    uintptr_t word0 = 0u;
    int readable = guarded_first_word(callback, &word0);
    char line[320];
    int len = snprintf(line, sizeof line,
                       "aa-wifi-callback-observer: %s self=%p callback=%p word0=%p readable=%d caller=%p\n",
                       name, self, callback, (void *)word0, readable, caller);
    if (len > 0) {
        size_t used = (size_t)len < sizeof line ? (size_t)len : sizeof line - 1u;
        emit_line(line, used);
    }
    if (next != NULL)
        next(self, callback);
}

static void observe_wifi_info(const char *name, void *self, const void *path_ref,
                              const void *info_ref, wifi_info_fn next, void *caller)
{
    if (!is_app_projection()) {
        if (next != NULL)
            next(self, path_ref, info_ref);
        return;
    }
    char line[320];
    int len = snprintf(line, sizeof line,
                       "aa-wifi-callback-observer: %s self=%p path_ref=%p info_ref=%p caller=%p\n",
                       name, self, path_ref, info_ref, caller);
    if (len > 0) {
        size_t used = (size_t)len < sizeof line ? (size_t)len : sizeof line - 1u;
        emit_line(line, used);
    }
    if (next != NULL)
        next(self, path_ref, info_ref);
}

__attribute__((visibility("default")))
void _ZN21CAndroidAutoInterface35setInstanceIWifiProjectionServiceCBEP24IWifiProjectionServiceCB(
    void *self, void *callback)
{
    setter_fn next = (setter_fn)dlsym(RTLD_NEXT,
        "_ZN21CAndroidAutoInterface35setInstanceIWifiProjectionServiceCBEP24IWifiProjectionServiceCB");
    observe("CAndroidAutoInterface", self, callback, next,
            __builtin_return_address(0));
}

__attribute__((visibility("default")))
void _ZN16CAndroidAutoMain35setInstanceIWifiProjectionServiceCBEP24IWifiProjectionServiceCB(
    void *self, void *callback)
{
    setter_fn next = (setter_fn)dlsym(RTLD_NEXT,
        "_ZN16CAndroidAutoMain35setInstanceIWifiProjectionServiceCBEP24IWifiProjectionServiceCB");
    observe("CAndroidAutoMain", self, callback, next,
            __builtin_return_address(0));
}

__attribute__((visibility("default")))
void _ZN16CAndroidAutoMain21setWifiConnectionInfoERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERK8WifiInfo(
    void *self, const void *path_ref, const void *info_ref)
{
    wifi_info_fn next = (wifi_info_fn)dlsym(RTLD_NEXT,
        "_ZN16CAndroidAutoMain21setWifiConnectionInfoERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERK8WifiInfo");
    observe_wifi_info("CAndroidAutoMain::setWifiConnectionInfo", self, path_ref, info_ref,
                      next, __builtin_return_address(0));
}

__attribute__((visibility("default")))
void _ZN31CWifiProjectionServiceInterface21setWifiConnectionInfoERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERK8WifiInfo(
    void *self, const void *path_ref, const void *info_ref)
{
    wifi_info_fn next = (wifi_info_fn)dlsym(RTLD_NEXT,
        "_ZN31CWifiProjectionServiceInterface21setWifiConnectionInfoERKNSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEERK8WifiInfo");
    observe_wifi_info("CWifiProjectionServiceInterface::setWifiConnectionInfo",
                      self, path_ref, info_ref, next, __builtin_return_address(0));
}
