// SPDX-FileCopyrightText: 2026 The SCOURGE Project contributors
// SPDX-License-Identifier: AGPL-3.0-only
// Derived from luce by LocalPaperAI (GPL-3.0-or-later).
#ifndef ALSA_EXTPLUG_MIN_H
#define ALSA_EXTPLUG_MIN_H

/*
 * Minimal ALSA libasound 1.2.x extplug ABI definitions, verified directly
 * against Gen5W_L target /usr/lib/libasound.so.2.0.0 (ALSA_0.9 symbols,
 * x86_64 LP64). Allows cross-compiling ALSA extplug plugins cleanly with
 * zig cc without needing target distro -dev headers.
 */

#include <stddef.h>

typedef struct _snd_pcm snd_pcm_t;
typedef struct _snd_pcm_hw_params snd_pcm_hw_params_t;
typedef struct _snd_config snd_config_t;
typedef struct _snd_config_iterator *snd_config_iterator_t;
typedef struct _snd_output snd_output_t;
typedef struct snd_pcm_chmap snd_pcm_chmap_t;
typedef struct snd_pcm_chmap_query snd_pcm_chmap_query_t;

typedef unsigned long snd_pcm_uframes_t;
typedef long snd_pcm_sframes_t;

typedef enum _snd_pcm_stream {
    SND_PCM_STREAM_PLAYBACK = 0,
    SND_PCM_STREAM_CAPTURE  = 1
} snd_pcm_stream_t;

typedef enum _snd_pcm_format {
    SND_PCM_FORMAT_UNKNOWN = -1,
    SND_PCM_FORMAT_S8      = 0,
    SND_PCM_FORMAT_U8      = 1,
    SND_PCM_FORMAT_S16_LE  = 2,
    SND_PCM_FORMAT_S16_BE  = 3
} snd_pcm_format_t;

typedef enum _snd_pcm_subformat {
    SND_PCM_SUBFORMAT_STD = 0
} snd_pcm_subformat_t;

typedef struct _snd_pcm_channel_area {
    void *addr;
    unsigned int first; /* offset to first sample in bits */
    unsigned int step;  /* distance between frames in bits */
} snd_pcm_channel_area_t;

enum {
    SND_PCM_EXTPLUG_HW_FORMAT   = 0,
    SND_PCM_EXTPLUG_HW_CHANNELS = 1,
    SND_PCM_EXTPLUG_HW_PARAMS   = 2
};

#define SND_PCM_EXTPLUG_VERSION_MAJOR 1
#define SND_PCM_EXTPLUG_VERSION_MINOR 0
#define SND_PCM_EXTPLUG_VERSION_TINY  2
#define SND_PCM_EXTPLUG_VERSION \
    ((SND_PCM_EXTPLUG_VERSION_MAJOR << 16) | \
     (SND_PCM_EXTPLUG_VERSION_MINOR << 8)  | \
     (SND_PCM_EXTPLUG_VERSION_TINY))

typedef struct snd_pcm_extplug snd_pcm_extplug_t;
typedef struct snd_pcm_extplug_callback snd_pcm_extplug_callback_t;

struct snd_pcm_extplug {
    unsigned int version;                       /* 0x00 */
    const char *name;                           /* 0x08 */
    const snd_pcm_extplug_callback_t *callback; /* 0x10 */
    void *private_data;                         /* 0x18 */
    snd_pcm_t *pcm;                             /* 0x20 */
    snd_pcm_stream_t stream;                    /* 0x28 */
    snd_pcm_format_t format;                    /* 0x2c */
    snd_pcm_subformat_t subformat;              /* 0x30 */
    unsigned int channels;                      /* 0x34 */
    unsigned int rate;                          /* 0x38 */
    snd_pcm_format_t slave_format;              /* 0x3c */
    snd_pcm_subformat_t slave_subformat;        /* 0x40 */
    unsigned int slave_channels;                /* 0x44 */
};

struct snd_pcm_extplug_callback {
    snd_pcm_sframes_t (*transfer)(snd_pcm_extplug_t *ext,
        const snd_pcm_channel_area_t *dst_areas, snd_pcm_uframes_t dst_offset,
        const snd_pcm_channel_area_t *src_areas, snd_pcm_uframes_t src_offset,
        snd_pcm_uframes_t size);                /* 0x00 */
    int (*close)(snd_pcm_extplug_t *ext);       /* 0x08 */
    int (*hw_params)(snd_pcm_extplug_t *ext, snd_pcm_hw_params_t *params); /* 0x10 */
    int (*hw_free)(snd_pcm_extplug_t *ext);     /* 0x18 */
    int (*init)(snd_pcm_extplug_t *ext);        /* 0x20 */
    void (*dump)(snd_pcm_extplug_t *ext, snd_output_t *out); /* 0x28 */
    snd_pcm_chmap_query_t **(*query_chmaps)(snd_pcm_extplug_t *ext); /* 0x30 */
    snd_pcm_chmap_t *(*get_chmap)(snd_pcm_extplug_t *ext);           /* 0x38 */
    int (*set_chmap)(snd_pcm_extplug_t *ext, const snd_pcm_chmap_t *map); /* 0x40 */
};

_Static_assert(offsetof(snd_pcm_extplug_t, callback) == 0x10, "extplug callback offset");
_Static_assert(offsetof(snd_pcm_extplug_t, stream) == 0x28, "extplug stream offset");
_Static_assert(offsetof(snd_pcm_extplug_t, format) == 0x2c, "extplug format offset");
_Static_assert(offsetof(snd_pcm_extplug_t, subformat) == 0x30, "extplug subformat offset");
_Static_assert(offsetof(snd_pcm_extplug_t, channels) == 0x34, "extplug channels offset");
_Static_assert(offsetof(snd_pcm_extplug_t, rate) == 0x38, "extplug rate offset");
_Static_assert(offsetof(snd_pcm_extplug_t, slave_format) == 0x3c, "extplug slave_format offset");
_Static_assert(offsetof(snd_pcm_extplug_t, slave_channels) == 0x44, "extplug slave_channels offset");

/* Exported by libasound.so.2 (ALSA_0.9) */
int snd_pcm_extplug_create(snd_pcm_extplug_t *ext, const char *name,
                           snd_config_t *root, snd_config_t *slave_conf,
                           snd_pcm_stream_t stream, int mode);
int snd_pcm_extplug_delete(snd_pcm_extplug_t *ext);
int snd_pcm_extplug_set_param_list(snd_pcm_extplug_t *extplug, int type,
                                   unsigned int num_list, const unsigned int *list);
int snd_pcm_extplug_set_param_minmax(snd_pcm_extplug_t *extplug, int type,
                                     unsigned int min, unsigned int max);
int snd_pcm_extplug_set_slave_param_list(snd_pcm_extplug_t *extplug, int type,
                                         unsigned int num_list, const unsigned int *list);
int snd_pcm_extplug_set_slave_param_minmax(snd_pcm_extplug_t *extplug, int type,
                                           unsigned int min, unsigned int max);
int snd_pcm_extplug_set_param_link(snd_pcm_extplug_t *extplug, int type, int keep_link);

int snd_pcm_areas_copy(const snd_pcm_channel_area_t *dst_channels,
                       snd_pcm_uframes_t dst_offset,
                       const snd_pcm_channel_area_t *src_channels,
                       snd_pcm_uframes_t src_offset,
                       unsigned int channels, snd_pcm_uframes_t frames,
                       snd_pcm_format_t format);

snd_config_iterator_t snd_config_iterator_first(const snd_config_t *node);
snd_config_iterator_t snd_config_iterator_next(const snd_config_iterator_t iterator);
snd_config_iterator_t snd_config_iterator_end(const snd_config_t *node);
snd_config_t *snd_config_iterator_entry(const snd_config_iterator_t iterator);
int snd_config_get_id(const snd_config_t *config, const char **value);

#endif /* ALSA_EXTPLUG_MIN_H */
