// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later).
#ifndef AMBIENT_SHM_H
#define AMBIENT_SHM_H

#include <stdint.h>
#include <stdatomic.h>

#define AMBIENT_SHM_PATH      "/dev/shm/ambient_pcm_ring"
#define AMBIENT_SHM_MAGIC     0x414D4231u /* "AMB1" */
#define AMBIENT_SHM_VERSION   1u
#define AMBIENT_MAX_SLOTS     4
#define AMBIENT_RING_FRAMES   4096u       /* power of 2: ~85.3 ms @ 48 kHz */
#define AMBIENT_RING_MASK     (AMBIENT_RING_FRAMES - 1u)

/*
 * Lock-free multi-slot SPSC shared memory ring buffer.
 * Each audio producer process (CarPlay, AA, USB media, BT A2DP) claims one
 * slot atomically via CAS on owner_pid. Within a slot, only that producer
 * writes pcm[] and advances write_frames with memory_order_release; ambientd
 * reads with memory_order_acquire. Zero mutexes, zero blocking syscalls on
 * the real-time ALSA audio path.
 */
typedef struct {
    _Atomic uint32_t owner_pid;
    _Atomic uint32_t generation;
    _Atomic uint64_t write_frames;   /* total stereo frames written (monotonic) */
    _Atomic uint64_t last_write_ns;  /* CLOCK_MONOTONIC nanoseconds */
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t reserved[8];
    /* Interleaved stereo S16_LE frames: [L0, R0, L1, R1, ...] */
    int16_t pcm[AMBIENT_RING_FRAMES * 2];
} ambient_slot_t;

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t max_slots;
    uint32_t ring_frames;
    uint32_t reserved[12];
    ambient_slot_t slots[AMBIENT_MAX_SLOTS];
} ambient_shm_t;

#endif /* AMBIENT_SHM_H */
