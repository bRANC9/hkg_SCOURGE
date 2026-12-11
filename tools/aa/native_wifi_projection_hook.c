/* SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
 * SPDX-License-Identifier: AGPL-3.0-only
 *
 * Opt-in experiment: register the vendor's CWifiProjectionServiceInterface
 * before CAndroidAutoInterface::init() so the native Wi-Fi projection endpoint
 * can initialize. This is not field-ready and must not be added to the stick
 * until the pinned build-ID and target-ABI tests pass.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define TARGET_BUILD_ID "1426a62bcaa73c2cb20fbc7e61a931f3a39997fc"
#define ENABLE_MARKER "/rw_data/aa/native_projection_enable"
#define WIFI_INTERFACE_CTOR 0x6c280u  /* ELF VMA; Ghidra address is +0x100000. */
#define SET_WIFI_CALLBACK  0x69c10u   /* ELF VMA; Ghidra address is +0x100000. */
/* Do not invoke this private callback until its interface object ABI is proven. */
#define CALLBACK_ABI_CONFIRMED 0

typedef int (*init_fn)(void *, unsigned int);
static unsigned char callback_storage[16] __attribute__((aligned(16)));
static void *registered_interface;
static int attempted;

struct build_id_query { uintptr_t base; int matched; };
static int find_build_id(struct dl_phdr_info *info, size_t size, void *opaque)
{
    (void)size;
    struct build_id_query *q = opaque;
    if ((uintptr_t)info->dlpi_addr != q->base) return 0;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_NOTE) continue;
        const unsigned char *p = (const unsigned char *)(info->dlpi_addr + ph->p_vaddr);
        const unsigned char *end = p + ph->p_memsz;
        while ((size_t)(end - p) >= sizeof(ElfW(Nhdr))) {
            const ElfW(Nhdr) *n = (const ElfW(Nhdr) *)p;
            p += sizeof(*n);
            size_t namesz = (n->n_namesz + 3u) & ~3u;
            size_t descsz = (n->n_descsz + 3u) & ~3u;
            if ((size_t)(end - p) < namesz || (size_t)(end - p - namesz) < descsz) break;
            const unsigned char *name = p;
            const unsigned char *desc = p + namesz;
            if (n->n_type == NT_GNU_BUILD_ID && n->n_namesz == 4 &&
                !memcmp(name, "GNU", 4) && n->n_descsz == 20) {
                static const unsigned char expected[20] = {
                    0x14,0x26,0xa6,0x2b,0xca,0xa7,0x3c,0x2c,0xb2,0x0f,
                    0xbc,0x7e,0x61,0xa9,0x31,0xf3,0xa3,0x99,0x97,0xfc
                };
                q->matched = !memcmp(desc, expected, sizeof(expected));
                return 1;
            }
            p += namesz + descsz;
        }
    }
    return 1;
}

static int is_app_projection(void)
{
    char path[512];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n <= 0) return 0;
    path[n] = '\0';
    size_t len = strlen(path);
    return len >= 14 && !strcmp(path + len - 14, "/AppProjection");
}

static void register_native_callback(void *self, init_fn original)
{
    if (!CALLBACK_ABI_CONFIRMED || attempted || !self || !original || !is_app_projection() ||
        access(ENABLE_MARKER, F_OK) != 0) return;
    attempted = 1;
    Dl_info dli;
    if (!dladdr((void *)original, &dli) || !dli.dli_fbase) return;
    struct build_id_query q = { (uintptr_t)dli.dli_fbase, 0 };
    dl_iterate_phdr(find_build_id, &q);
    if (!q.matched) {
        { static const char msg[] = "aa-native-hook: vendor build ID mismatch; disabled\n"; (void)write(STDERR_FILENO, msg, sizeof(msg) - 1); }
        return;
    }
    uintptr_t base = (uintptr_t)dli.dli_fbase;
    typedef void (*ctor_fn)(void *, void *);
    typedef void (*setter_fn)(void *, void *);
    ctor_fn ctor = (ctor_fn)(base + WIFI_INTERFACE_CTOR);
    setter_fn setter = (setter_fn)(base + SET_WIFI_CALLBACK);
    ctor(callback_storage, self);
    setter(self, callback_storage);
    registered_interface = self;
    (void)registered_interface;
    { static const char msg[] = "aa-native-hook: vendor Wi-Fi callback registered\n"; (void)write(STDERR_FILENO, msg, sizeof(msg) - 1); }
}

/* CAndroidAutoInterface::init(unsigned int), Itanium ABI symbol. */
__attribute__((visibility("default")))
int _ZN21CAndroidAutoInterface4initEj(void *self, unsigned int window_id)
{
    static init_fn original;
    if (!original) original = (init_fn)dlsym(RTLD_NEXT, "_ZN21CAndroidAutoInterface4initEj");
    register_native_callback(self, original);
    return original ? original(self, window_id) : 0;
}
