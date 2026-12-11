/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
#ifndef AA_EVENT_LOG_H
#define AA_EVENT_LOG_H

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define AA_EVENT_LOG_LIMIT (1024 * 1024)

/* One daemon per file in the installer's private state directory. Journal
 * output remains authoritative if the local UI copy cannot be written. */
static const char *aa_event_log_path;

static void aa_event_log_append(const char *event)
{
    char ts[32] = "unknown-time";
    const time_t now = time(NULL);
    struct tm utc;
    if (gmtime_r(&now, &utc) != NULL)
        (void)strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%SZ", &utc);
    char line[545];
    const int n = snprintf(line, sizeof line, "%s %s", ts, event);
    if (n <= 0 || (size_t)n >= sizeof line) return;

    const int fd = open(aa_event_log_path, O_WRONLY | O_APPEND | O_CREAT |
                        O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) return;
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
        st.st_nlink == 1 && (st.st_mode & 077) == 0 &&
        (st.st_size <= AA_EVENT_LOG_LIMIT - n || ftruncate(fd, 0) == 0)) {
        size_t used = 0;
        while (used < (size_t)n) {
            const ssize_t count = write(fd, line + used, (size_t)n - used);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) break;
            used += (size_t)count;
        }
    }
    (void)close(fd);
}

static void aa_event_log(const char *format, ...)
{
    const int saved_errno = errno;
    char event[512];
    va_list ap;
    va_start(ap, format);
    const int length = vsnprintf(event, sizeof event, format, ap);
    va_end(ap);
    if (length >= 0 && (size_t)length < sizeof event) {
        fputs(event, stderr);
        if (aa_event_log_path != NULL) aa_event_log_append(event);
    }
    errno = saved_errno;
}

#endif
