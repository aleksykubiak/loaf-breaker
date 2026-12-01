/* SPDX-License-Identifier: MPL-2.0 */
/* RAJZEFIBER: the VOX engine's checks (dsp/vox.c): a loop encoded here as tools/prep_vox.py and the VOX page do
 * (IMA ADPCM, a seek point every VOX_CHUNK samples), read back through the seek table, played forwards, backwards,
 * frozen, gated, at half speed. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "adpcm.h"
#include "vox.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static const int8_t IDX[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};
static const int16_t STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};

/* IMA encoder (as prep_vox.py), the state before every VOX_CHUNK-th sample kept as its seek point */
static void encode(const int16_t *x, uint32_t n, uint8_t *out, uint8_t *seek)
{
    int32_t pred = 0, index = 0;
    uint32_t i;
    memset(out, 0, (n + 1u) / 2u);
    for (i = 0; i < n; i++) {
        int32_t step = STEP[index], d = x[i] - pred, code = 0, diff;
        if (i % VOX_CHUNK == 0u) {
            uint8_t *s = seek + 4u * (i / VOX_CHUNK);
            s[0] = (uint8_t)(pred & 255);
            s[1] = (uint8_t)((pred >> 8) & 255);
            s[2] = (uint8_t)index;
            s[3] = 0u;
        }
        if (d < 0) {
            code = 8;
            d = -d;
        }
        diff = step >> 3;
        if (d >= step) { code |= 4; d -= step; diff += step; }
        step >>= 1;
        if (d >= step) { code |= 2; d -= step; diff += step; }
        step >>= 1;
        if (d >= step) { code |= 1; diff += step; }
        pred += code & 8 ? -diff : diff;
        pred = pred > 32767 ? 32767 : pred < -32768 ? -32768 : pred;
        index += IDX[code];
        index = index < 0 ? 0 : index > 88 ? 88 : index;
        out[i >> 1] |= (uint8_t)(i & 1u ? code << 4 : code);
    }
}

#define LEN 44100u                       /* one bar at 120 BPM, 22.05 kHz */
static int16_t pcm[LEN], dec[LEN];
static uint8_t data[LEN / 2u + 1u], seek[4u * (LEN / VOX_CHUNK + 1u)];

static float rms(const float *y, uint32_t n)
{
    double a = 0.0;
    uint32_t i;
    for (i = 0; i < n; i++)
        a += (double)y[i] * (double)y[i];
    return (float)sqrt(a / (double)n);
}

int main(void)
{
    vox_loop_t l;
    vox_par_t p;
    vox_ev_t e;
    adpcm_state_t st = {0, 0, 0};
    static float out[44100];
    uint32_t i, bad = 0u, k;
    for (i = 0; i < LEN; i++) {          /* four beats, each its own pitch (a slice heard apart) */
        float f = 220.0f * (float)(1u + i / (LEN / 4u));
        pcm[i] = (int16_t)(12000.0f * sinf(6.2831853f * f * (float)i / 22050.0f));
    }
    encode(pcm, LEN, data, seek);
    adpcm_decode(&st, data, dec, LEN);
    memset(&l, 0, sizeof l);
    l.data = data;
    l.seek = seek;
    l.len = LEN;
    l.rate = 22050u;
    l.bpm_x100 = 12000u;
    l.nslices = 4u;
    for (i = 0; i <= 4u; i++)
        l.slice[i] = i * (LEN / 4u);
    vox_init();
    for (i = 0; i < LEN; i += 37u)       /* the seek table: anywhere read as straight through */
        if (vox_sample_at(&l, i) != dec[i])
            bad++;
    for (i = LEN; i-- > 0u;)             /* (backwards too) */
        if (i % 41u == 0u && vox_sample_at(&l, i) != dec[i])
            bad++;
    CHECK(bad == 0u, "seek reads %u differ", bad);

    memset(&p, 0, sizeof p);
    p.loop = &l;
    p.ratio = 0.5f;                      /* (22.05 kHz at 44.1) */
    p.gain = 1.0f;
    p.gate = 1.0f;
    e.at = 0u;
    e.slice = 1;
    e.rev = 0u;
    vox_render(out, 4096u, &e, 1u, &p);
    vox_render(out, 4096u, 0, 0u, &p);
    CHECK(rms(out, 4096u) > 0.1f, "slice 2 sounds: rms %.3f", (double)rms(out, 4096u));
    {
        float w;
        int s = vox_playing(&w);
        CHECK(s == 1 && w > 0.3f && w < 0.45f, "slice 2 playing, %d at %.2f", s, (double)w);
    }
    for (k = 0; k < 20u; k++)            /* past its end: quiet */
        vox_render(out, 4096u, 0, 0u, &p);
    CHECK(rms(out, 4096u) < 1e-4f, "after the slice: quiet (%.5f)", (double)rms(out, 4096u));

    e.rev = 1u;                          /* backwards from its end */
    vox_render(out, 4096u, &e, 1u, &p);
    {
        float w;
        int s = vox_playing(&w);
        CHECK(s == 1 && w > 0.75f && w < 0.9f, "reverse from the end: %d at %.2f", s, (double)w);
        CHECK(rms(out, 4096u) > 0.1f, "reverse sounds");
    }
    p.gate = 0.25f;                      /* GATE: a quarter of it */
    e.rev = 0u;
    e.slice = 0;
    vox_render(out, 4096u, &e, 1u, &p);
    for (k = 0; k < 4u; k++)
        vox_render(out, 4096u, 0, 0u, &p);
    CHECK(rms(out, 4096u) < 1e-4f, "gated at a quarter: quiet after (%.5f)", (double)rms(out, 4096u));
    p.gate = 1.0f;
    vox_render(out, 2048u, &e, 1u, &p);
    p.freeze = 1u;                       /* FREEZE: it goes round, never ends */
    for (k = 0; k < 40u; k++)
        vox_render(out, 4096u, 0, 0u, &p);
    CHECK(rms(out, 4096u) > 0.1f, "frozen: still sounding after 3.7 s");
    p.freeze = 0u;
    p.half = 1u;                         /* HALF: twice as long */
    vox_render(out, 4096u, &e, 1u, &p);
    for (k = 0; k < 8u; k++)
        vox_render(out, 4096u, 0, 0u, &p);
    CHECK(rms(out, 4096u) > 0.1f, "half speed: a slice still sounding at 0.8 s");
    e.slice = -1;                        /* out */
    vox_render(out, 4096u, &e, 1u, &p);
    CHECK(rms(out + 2048, 2048u) < 1e-4f, "out: quiet");
    printf("%d of %d checks passed\n", checks - fails, checks);
    return fails != 0;
}
