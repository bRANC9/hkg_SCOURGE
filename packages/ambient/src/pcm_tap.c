// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later); see the original comment below.
/*
 * libasound_module_pcm_tap.so — Zero-glitch ALSA extplug PCM tap for Gen5W_L
 *
 * Passes all S16_LE audio frames bit-for-bit untouched to the slave PCM
 * (e.g. main_48k_dmix) while mirroring stereo samples into a lock-free
 * multi-slot shared memory ring buffer (/dev/shm/ambient_pcm_ring).
 *
 * Real-time safety guarantees:
 *  - Zero mutexes, zero heap allocations, zero blocking I/O in transfer().
 *  - If /dev/shm is unavailable, audio playback still succeeds transparently.
 *  - Compatible with both snd_pcm_writei and snd_pcm_mmap_writei (CarPlay).
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "alsa_extplug_min.h"
#include "ambient_shm.h"

typedef struct {
    snd_pcm_extplug_t ext;
    ambient_shm_t *shm;
    ambient_slot_t *slot;
    int slot_idx;
    uint32_t pid;
} tap_priv_t;

static inline uint64_t monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static ambient_shm_t *tap_map_shm(void) {
    int fd = open(AMBIENT_SHM_PATH, O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    if (fd < 0) {
        return NULL;
    }
    (void)fchmod(fd, 0666);

    struct stat st;
    if (fstat(fd, &st) != 0) {
        close(fd);
        return NULL;
    }

    size_t sz = sizeof(ambient_shm_t);
    if ((size_t)st.st_size < sz) {
        if (ftruncate(fd, (off_t)sz) != 0) {
            close(fd);
            return NULL;
        }
    }

    void *mem = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    if (mem == MAP_FAILED) {
        return NULL;
    }

    ambient_shm_t *shm = (ambient_shm_t *)mem;
    if (shm->magic != AMBIENT_SHM_MAGIC || shm->version != AMBIENT_SHM_VERSION ||
        shm->max_slots != AMBIENT_MAX_SLOTS || shm->ring_frames != AMBIENT_RING_FRAMES) {
        /* First-time init (safe even under benign race on static header fields) */
        shm->version = AMBIENT_SHM_VERSION;
        shm->max_slots = AMBIENT_MAX_SLOTS;
        shm->ring_frames = AMBIENT_RING_FRAMES;
        atomic_thread_fence(memory_order_release);
        shm->magic = AMBIENT_SHM_MAGIC;
    }
    return shm;
}

static ambient_slot_t *tap_claim_slot(ambient_shm_t *shm, uint32_t my_pid, int *out_idx) {
    if (!shm) {
        return NULL;
    }
    uint64_t now = monotonic_ns();

    /* Pass 1: claim an empty slot */
    for (int i = 0; i < AMBIENT_MAX_SLOTS; i++) {
        uint32_t expected = 0;
        if (atomic_compare_exchange_strong(&shm->slots[i].owner_pid, &expected, my_pid)) {
            atomic_fetch_add(&shm->slots[i].generation, 1);
            atomic_store_explicit(&shm->slots[i].last_write_ns, now, memory_order_relaxed);
            shm->slots[i].sample_rate = 48000;
            shm->slots[i].channels = 2;
            *out_idx = i;
            return &shm->slots[i];
        }
    }

    /* Pass 2: reclaim a dead or stale (>2s silent) slot */
    for (int i = 0; i < AMBIENT_MAX_SLOTS; i++) {
        uint32_t cur = atomic_load(&shm->slots[i].owner_pid);
        if (cur == 0) {
            continue;
        }
        uint64_t last = atomic_load_explicit(&shm->slots[i].last_write_ns, memory_order_relaxed);
        int dead = (cur != my_pid) && (kill((pid_t)cur, 0) != 0 && errno == ESRCH);
        int stale = (now > last) && ((now - last) > 2000000000ULL);
        if (dead || stale) {
            if (atomic_compare_exchange_strong(&shm->slots[i].owner_pid, &cur, my_pid)) {
                atomic_fetch_add(&shm->slots[i].generation, 1);
                atomic_store_explicit(&shm->slots[i].last_write_ns, now, memory_order_relaxed);
                shm->slots[i].sample_rate = 48000;
                shm->slots[i].channels = 2;
                *out_idx = i;
                return &shm->slots[i];
            }
        }
    }

    return NULL;
}

static snd_pcm_sframes_t tap_transfer(
    snd_pcm_extplug_t *ext,
    const snd_pcm_channel_area_t *dst_areas, snd_pcm_uframes_t dst_offset,
    const snd_pcm_channel_area_t *src_areas, snd_pcm_uframes_t src_offset,
    snd_pcm_uframes_t size)
{
    /* 1. Always pass audio through verbatim to slave PCM */
    snd_pcm_areas_copy(dst_areas, dst_offset, src_areas, src_offset,
                       ext->channels, size, ext->format);

    tap_priv_t *tap = (tap_priv_t *)ext;
    ambient_slot_t *slot = tap->slot;
    if (!slot || size == 0 || ext->format != SND_PCM_FORMAT_S16_LE || ext->channels == 0) {
        return (snd_pcm_sframes_t)size;
    }

    /* Verify we still own this slot (in case reclaimed after long pause) */
    uint32_t owner = atomic_load_explicit(&slot->owner_pid, memory_order_relaxed);
    if (owner != tap->pid) {
        return (snd_pcm_sframes_t)size;
    }

    uint64_t pos = atomic_load_explicit(&slot->write_frames, memory_order_relaxed);

    /* Fast path: standard interleaved stereo S16_LE */
    if (ext->channels >= 2 &&
        src_areas[0].addr == src_areas[1].addr &&
        src_areas[0].first == 0 && src_areas[0].step == 32 &&
        src_areas[1].first == 16 && src_areas[1].step == 32) {
        const int16_t *src = (const int16_t *)src_areas[0].addr + (src_offset * 2);
        snd_pcm_uframes_t rem = size;
        while (rem > 0) {
            uint32_t idx = (uint32_t)(pos & AMBIENT_RING_MASK);
            uint32_t chunk = AMBIENT_RING_FRAMES - idx;
            if (chunk > rem) {
                chunk = (uint32_t)rem;
            }
            memcpy(&slot->pcm[idx * 2], src, (size_t)chunk * 2 * sizeof(int16_t));
            src += chunk * 2;
            pos += chunk;
            rem -= chunk;
        }
    } else {
        /* General path: arbitrary channel stride or mono */
        const uint8_t *base0 = (const uint8_t *)src_areas[0].addr + (src_areas[0].first / 8);
        size_t step0 = src_areas[0].step / 8;
        const uint8_t *base1 = (ext->channels >= 2)
            ? ((const uint8_t *)src_areas[1].addr + (src_areas[1].first / 8))
            : base0;
        size_t step1 = (ext->channels >= 2) ? (src_areas[1].step / 8) : step0;

        for (snd_pcm_uframes_t i = 0; i < size; i++) {
            uint32_t idx = (uint32_t)((pos + i) & AMBIENT_RING_MASK);
            int16_t l = 0, r = 0;
            memcpy(&l, base0 + (src_offset + i) * step0, sizeof(int16_t));
            memcpy(&r, base1 + (src_offset + i) * step1, sizeof(int16_t));
            slot->pcm[idx * 2]     = l;
            slot->pcm[idx * 2 + 1] = r;
        }
        pos += size;
    }

    atomic_store_explicit(&slot->write_frames, pos, memory_order_release);
    atomic_store_explicit(&slot->last_write_ns, monotonic_ns(), memory_order_relaxed);
    return (snd_pcm_sframes_t)size;
}

static int tap_hw_params(snd_pcm_extplug_t *ext, snd_pcm_hw_params_t *params) {
    (void)params;
    tap_priv_t *tap = (tap_priv_t *)ext;
    if (tap->slot && atomic_load_explicit(&tap->slot->owner_pid, memory_order_relaxed) == tap->pid) {
        tap->slot->sample_rate = ext->rate ? ext->rate : 48000;
        tap->slot->channels = ext->channels ? ext->channels : 2;
    }
    return 0;
}

static int tap_init(snd_pcm_extplug_t *ext) {
    tap_priv_t *tap = (tap_priv_t *)ext;
    if (tap->shm && (!tap->slot || atomic_load(&tap->slot->owner_pid) != tap->pid)) {
        tap->slot = tap_claim_slot(tap->shm, tap->pid, &tap->slot_idx);
    }
    if (tap->slot && atomic_load(&tap->slot->owner_pid) == tap->pid) {
        tap->slot->sample_rate = ext->rate ? ext->rate : 48000;
        tap->slot->channels = ext->channels ? ext->channels : 2;
        atomic_store_explicit(&tap->slot->last_write_ns, monotonic_ns(), memory_order_relaxed);
    }
    return 0;
}

static int tap_close(snd_pcm_extplug_t *ext) {
    tap_priv_t *tap = (tap_priv_t *)ext;
    if (tap->slot) {
        uint32_t expected = tap->pid;
        (void)atomic_compare_exchange_strong(&tap->slot->owner_pid, &expected, 0);
        tap->slot = NULL;
    }
    if (tap->shm) {
        munmap(tap->shm, sizeof(ambient_shm_t));
        tap->shm = NULL;
    }
    free(tap);
    return 0;
}

static const snd_pcm_extplug_callback_t tap_callback = {
    .transfer  = tap_transfer,
    .close     = tap_close,
    .hw_params = tap_hw_params,
    .init      = tap_init,
};

/*
 * ALSA plugin entry point: loaded via pcm_type.tap { lib ".../libasound_module_pcm_tap.so" }
 */
__attribute__((visibility("default")))
int _snd_pcm_tap_open(snd_pcm_t **pcmp, const char *name,
                      snd_config_t *root, snd_config_t *conf,
                      snd_pcm_stream_t stream, int mode)
{
    snd_config_t *sconf = NULL;
    snd_config_iterator_t i, next;

    if (stream != SND_PCM_STREAM_PLAYBACK) {
        return -EINVAL;
    }

    for (i = snd_config_iterator_first(conf), next = snd_config_iterator_next(i);
         i != snd_config_iterator_end(conf);
         i = next, next = snd_config_iterator_next(i)) {
        snd_config_t *n = snd_config_iterator_entry(i);
        const char *id = NULL;
        if (snd_config_get_id(n, &id) < 0 || !id) {
            continue;
        }
        if (strcmp(id, "comment") == 0 || strcmp(id, "type") == 0 || strcmp(id, "hint") == 0) {
            continue;
        }
        if (strcmp(id, "slave") == 0) {
            sconf = n;
            continue;
        }
        return -EINVAL;
    }

    if (!sconf) {
        return -EINVAL;
    }

    tap_priv_t *tap = (tap_priv_t *)calloc(1, sizeof(*tap));
    if (!tap) {
        return -ENOMEM;
    }

    tap->ext.version      = SND_PCM_EXTPLUG_VERSION;
    tap->ext.name         = "Gen5W Ambient PCM Tap";
    tap->ext.callback     = &tap_callback;
    tap->ext.private_data = tap;
    tap->pid              = (uint32_t)getpid();
    tap->slot_idx         = -1;

    int err = snd_pcm_extplug_create(&tap->ext, name, root, sconf, stream, mode);
    if (err < 0) {
        free(tap);
        return err;
    }

    /* Enforce S16_LE passthrough and 1..2 channels linked directly to slave */
    static const unsigned int fmt_list[1] = { SND_PCM_FORMAT_S16_LE };
    snd_pcm_extplug_set_param_list(&tap->ext, SND_PCM_EXTPLUG_HW_FORMAT, 1, fmt_list);
    snd_pcm_extplug_set_slave_param_list(&tap->ext, SND_PCM_EXTPLUG_HW_FORMAT, 1, fmt_list);
    snd_pcm_extplug_set_param_minmax(&tap->ext, SND_PCM_EXTPLUG_HW_CHANNELS, 1, 2);
    snd_pcm_extplug_set_slave_param_minmax(&tap->ext, SND_PCM_EXTPLUG_HW_CHANNELS, 1, 2);
    snd_pcm_extplug_set_param_link(&tap->ext, SND_PCM_EXTPLUG_HW_CHANNELS, 1);

    /* Attach shared memory (best-effort; never breaks audio playback) */
    tap->shm = tap_map_shm();
    if (tap->shm) {
        tap->slot = tap_claim_slot(tap->shm, tap->pid, &tap->slot_idx);
    }

    *pcmp = tap->ext.pcm;
    return 0;
}

/* Required ALSA dlsym version marker symbol (SND_PCM_PLUGIN_SYMBOL(tap)) */
__attribute__((visibility("default")))
void *__snd_pcm_tap_open_dlsym_pcm_001;
