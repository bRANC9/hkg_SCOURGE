/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 */
/* Read-only CAAPCtrl discovery for AppProjection in a disposable VM. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <unistd.h>

#define RVA_ONSTART 0x14b9c0UL
#define RVA_CAAP_VT 0x432ad8UL
typedef struct {
    uintptr_t lo, hi;
    int rw_anon;
} region;
static region regions[4096];
static int region_count;
static uintptr_t app_base;
static int target_pid;
static uintptr_t app_base_for_pid(void)
{
    char path[64];
    snprintf(path, sizeof path, "/proc/%d/maps", target_pid);
    int maps = open(path, O_RDONLY);
    if (maps < 0) return 0;
    unsigned long lo = 0, hi = 0;
    char perm[8] = {0}, dev[16] = {0}, name[256] = {0};
    unsigned long off = 0, inode = 0;
    ssize_t n;
    char buf[16384];
    size_t used = 0;
    while ((n = read(maps, buf + used, sizeof buf - 1 - used)) > 0) {
        used += (size_t)n;
        buf[used] = '\0';
        char *p = buf;
        char *nl;
        while ((nl = strchr(p, '\n')) != NULL) {
            *nl = '\0';
            if (sscanf(p, "%lx-%lx %7s %lx %15s %lu %255[^\n]", &lo, &hi, perm, &off, dev, &inode, name) >= 7 &&
                off == 0 && (name[0] == 0 || strcmp(name, "[stack]") != 0)) {
                char base[256];
                snprintf(base, sizeof base, "%s", name);
                if (strstr(base, "/app/bin/AppProjection")) { close(maps); return lo; }
            }
            p = nl + 1;
        }
        size_t remain = (size_t)((buf + used) - p);
        if (p != buf) memmove(buf, p, remain);
        used = remain;
        if (used == sizeof buf - 1) break;
    }
    close(maps);
    return 0;
}
int main(int argc, char **argv)
{
    if (argc != 2) { printf("AA_CAAPCTRL status=target_argument_required\n"); return 77; }
    target_pid = atoi(argv[1]);
    if (target_pid <= 0) { printf("AA_CAAPCTRL status=invalid_target\n"); return 77; }
    static const unsigned char expected[] = {
        0x41, 0x55, 0x41, 0x54, 0x55, 0x53, 0x48, 0x89, 0xfb
    };
    app_base = app_base_for_pid();
    if (!app_base) {
        printf("AA_CAAPCTRL status=no_main_base\n");
        return 77;
    }
    unsigned char prologue[sizeof expected];
    struct iovec local = {.iov_base = prologue, .iov_len = sizeof prologue};
    struct iovec remote = {.iov_base = (void *)(app_base + RVA_ONSTART), .iov_len = sizeof prologue};
    if (process_vm_readv(target_pid, &local, 1, &remote, 1, 0) != (ssize_t)sizeof prologue ||
        memcmp(prologue, expected, sizeof prologue)) {
        printf("AA_CAAPCTRL status=prologue_mismatch address=%#lx\n", (unsigned long)(app_base + RVA_ONSTART));
        return 77;
    }
    char self_maps[64];
    snprintf(self_maps, sizeof self_maps, "/proc/%d/maps", target_pid);
    int maps = open(self_maps, O_RDONLY);
    if (maps < 0) return 1;
        unsigned long offset = 0, total = 0;
    char buffer[16384];
    /* Stream the maps rather than allocating a line buffer against VM limits. */
    while ((total = read(maps, buffer + offset, sizeof buffer - offset)) > 0) {
        offset += (size_t)total;
        buffer[offset] = '\0';
        char *cursor = buffer;
        char *nl;
        while ((nl = strchr(cursor, '\n')) != NULL) {
            *nl = '\0';
            unsigned long lo, hi, file_off, inode;
            char perm[8] = {0}, dev[16] = {0};
            char path[256] = {0};
            int fields = sscanf(cursor, "%lx-%lx %7s %lx %15s %lu %255[^\n]", &lo, &hi, perm, &file_off, dev, &inode, path);
            if (fields >= 6 && perm[0] == 'r' && region_count < 4096) {
                regions[region_count].lo = lo;
                regions[region_count].hi = hi;
                regions[region_count].rw_anon = perm[1] == 'w' && inode == 0 &&
                    (path[0] == 0 || strcmp(path, "[heap]") == 0);
                region_count++;
            }
            cursor = nl + 1;
        }
        size_t remain = (size_t)((buffer + offset) - cursor);
        if (cursor != buffer) memmove(buffer, cursor, remain);
        offset = remain;
        if (offset == sizeof buffer - 1) break;
    }
    close(maps);
    if (region_count == 0) return 1;

    uintptr_t vtable = app_base + RVA_CAAP_VT;
    uintptr_t slot0_fn = 0;
    {
        struct iovec l = {.iov_base = &slot0_fn, .iov_len = sizeof slot0_fn};
        struct iovec r = {.iov_base = (void *)(app_base + RVA_CAAP_VT), .iov_len = sizeof slot0_fn};
        if (process_vm_readv(target_pid, &l, 1, &r, 1, 0) != (ssize_t)sizeof slot0_fn ||
            slot0_fn != app_base + 0x178b20UL) {
            printf("AA_CAAPCTRL status=unexpected_vtable_slot0 got=%#lx expected=%#lx\n",
                   (unsigned long)slot0_fn, (unsigned long)(app_base + 0x178b20UL));
            return 77;
        }
    }
    uintptr_t candidates = 0, validated = 0;
    uintptr_t found = 0;
    for (int i = 0; i < region_count; i++) {
        if (!regions[i].rw_anon) continue;
        static uintptr_t chunk[8192];
        for (uintptr_t base = regions[i].lo; base < regions[i].hi; base += sizeof chunk - sizeof(uintptr_t)) {
            size_t want = regions[i].hi - base < sizeof chunk ? (size_t)(regions[i].hi - base) : sizeof chunk;
            struct iovec dst = {.iov_base = chunk, .iov_len = want};
            struct iovec src = {.iov_base = (void *)base, .iov_len = want};
            if (process_vm_readv(target_pid, &dst, 1, &src, 1, 0) != (ssize_t)want) continue;
            for (size_t k = 0; k + 1 < want / sizeof chunk[0]; k++) {
                if (chunk[k] != vtable) continue;
                uintptr_t candidate = base + k * sizeof chunk[0];
                candidates++;
                uintptr_t dptr, backref;
                struct iovec l = {.iov_base = &dptr, .iov_len = sizeof dptr};
                struct iovec r = {.iov_base = (void *)(candidate + sizeof(uintptr_t)), .iov_len = sizeof dptr};
                if (process_vm_readv(target_pid, &l, 1, &r, 1, 0) != (ssize_t)sizeof dptr || !dptr) continue;
                l.iov_base = &backref;
                r.iov_base = (void *)dptr;
                if (process_vm_readv(target_pid, &l, 1, &r, 1, 0) != (ssize_t)sizeof backref || backref != candidate) continue;
                validated++;
                found = candidate;
            }
        }
    }
    int interface_present = 0;
    if (validated == 1) {
        uintptr_t interface_ptr;
        struct iovec l = {.iov_base = &interface_ptr, .iov_len = sizeof interface_ptr};
        struct iovec r = {.iov_base = (void *)(found + 0x70), .iov_len = sizeof interface_ptr};
        if (process_vm_readv(target_pid, &l, 1, &r, 1, 0) == (ssize_t)sizeof interface_ptr)
            interface_present = interface_ptr != 0;
    }
    printf("AA_CAAPCTRL status=%s candidates=%lu validated=%lu interface_present=%d\n",
           validated == 1 ? "found" : validated == 0 ? "none" : "ambiguous",
           (unsigned long)candidates, (unsigned long)validated, interface_present);
    return validated == 1 ? 0 : 77;
}
