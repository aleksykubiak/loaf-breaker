/* SPDX-License-Identifier: MPL-2.0 */
/* RAJZEFIBER's VOX: one-bar loops (vocals and the like) cut in four, played on the break's beats straight from the
 * flash (IMA ADPCM, never decoded whole: the pool has no room for a second break). Each loop carries a seek table, the
 * decoder's state every VOX_CHUNK samples, so a voice reads anywhere (reverse, freeze, rolls) through a small cache.
 * Platform-free, as the rest of dsp/. */
#pragma once
#include <stdint.h>

#define VOX_CHUNK 512u                   /* samples between two seek points (256 bytes of ADPCM) */
#define VOX_MAX_SLICES 8u

typedef struct {
    const uint8_t *data;                 /* IMA ADPCM, low nibble first */
    const uint8_t *seek;                 /* per chunk: pred (int16 LE), index, 0 */
    uint32_t len;                        /* samples */
    uint32_t rate;                       /* Hz */
    uint32_t bpm_x100;                   /* its tempo: one bar = four beats of it */
    uint32_t nslices;                    /* 1..VOX_MAX_SLICES */
    uint32_t bars;                       /* (RAJZEFIBER 17 Dec, a break-like loop: its bars, 1, 2 or 4) */
    uint32_t tempo;                      /* 1: break-like, at the tempo (its parts on the loop's quarters); 0: a sample */
    uint32_t slice[VOX_MAX_SLICES + 1u]; /* sample offsets, slice[nslices] = len */
} vox_loop_t;

/* an event in a block: a slice starts at `at` (samples into the block); slice -1 the voice out (a 3 ms fade) */
typedef struct {
    uint16_t at;
    int8_t slice;
    uint8_t rev;                         /* 1: played backwards, from its end */
} vox_ev_t;

/* what the render needs every block (the main loop's settings, the black keys) */
typedef struct {
    const vox_loop_t *loop;              /* 0: silence */
    float ratio;                         /* source samples per output sample: its rate, the tempo, the pitch */
    float gain;                          /* 0..1.x, eased */
    float gate;                          /* how much of each slice sounds, 0.05..1 */
    uint8_t freeze;                      /* 1: the voice loops a 1/16 window where it is */
    uint8_t half;                        /* 1: half speed (an octave down, twice as long) */
    uint8_t rsv[2];
} vox_par_t;

void vox_init(void);
void vox_render(float *out, uint32_t n, const vox_ev_t *ev, uint32_t nev, const vox_par_t *p);
/* the slice sounding (-1 none) and where in it (0..1), for the screen */
int vox_playing(float *where);
/* sample i of a loop decoded (the screen's waveform; slow: a chunk at a time, cached apart) */
int16_t vox_sample_at(const vox_loop_t *l, uint32_t i);
