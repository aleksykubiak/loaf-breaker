/* SPDX-License-Identifier: MPL-2.0 */
/* RAJZEFIBER's VOX engine (vox.h): two voices (a new slice fades the old one out), each reading its loop's ADPCM
 * through a cache of one chunk, decoded from the chunk's seek point when the read leaves it. 4-point Hermite, as the
 * break's voices. */
#include "vox.h"
#include "adpcm.h"
#include "brk_math.h"

#define VOX_NV 2u
#define CACHE_N (VOX_CHUNK + 4u)         /* (a chunk and the next one's first samples: Hermite's x1, x2 at the edge) */
#define ATT_STEP (1.0f / 88.0f)          /* 2 ms in */
#define REL_STEP (1.0f / 132.0f)         /* 3 ms out */

typedef struct {
    const vox_loop_t *l;
    int32_t base;                        /* the cache's first sample (-1: empty) */
    uint32_t cn;                         /* samples in it */
    float pos, dir, start, lo, hi;       /* the read, its way, where it began, the slice's bounds */
    float frz_lo, frz_hi;                /* FREEZE's window */
    float env;
    uint8_t on, out, frz;                /* sounding; fading out; frozen */
    int8_t slice;
    int16_t cache[CACHE_N];
} voice_t;

static voice_t vv[VOX_NV] BRK_POOL;
static uint32_t v_last;                  /* the voice started last */
static float g_now;

typedef struct {
    const vox_loop_t *l;
    int32_t base;
    uint32_t cn;
    int16_t cache[CACHE_N];
} cache_t;
static cache_t scr BRK_POOL;             /* (the screen's, the main loop's own) */

static void chunk_load(const vox_loop_t *l, int32_t *base, uint32_t *cn, int16_t *dst, uint32_t i)
{
    uint32_t c = i / VOX_CHUNK, from = c * VOX_CHUNK, n = l->len - from;
    const uint8_t *s = l->seek + 4u * c;
    adpcm_state_t st;
    st.pred = (int16_t)((uint32_t)s[0] | (uint32_t)s[1] << 8);
    st.index = (uint8_t)(s[2] > 88u ? 88u : s[2]);
    st.rsv = 0u;
    n = n < CACHE_N ? n : CACHE_N;
    adpcm_decode(&st, l->data + from / 2u, dst, n);
    *base = (int32_t)from;
    *cn = n;
}

static inline float vget(voice_t *v, int32_t i)
{
    const vox_loop_t *l = v->l;
    if (i < 0)
        i = 0;
    if ((uint32_t)i >= l->len)
        i = (int32_t)l->len - 1;
    if (i < v->base || (uint32_t)(i - v->base) >= v->cn)
        chunk_load(l, &v->base, &v->cn, v->cache, (uint32_t)i);
    return (float)v->cache[i - v->base];
}

static inline float hermite(voice_t *v, float pos)
{
    int32_t i = (int32_t)pos;
    float t = pos - (float)i, xm = vget(v, i - 1), x0 = vget(v, i), x1 = vget(v, i + 1), x2 = vget(v, i + 2);
    float c1 = 0.5f * (x1 - xm), c2 = xm - 2.5f * x0 + 2.0f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

BRK_COLD void vox_init(void)
{
    uint32_t k;
    for (k = 0; k < VOX_NV; k++) {
        vv[k].l = 0;
        vv[k].on = 0u;
        vv[k].base = -1;
        vv[k].cn = 0u;
    }
    scr.l = 0;
    scr.base = -1;
    scr.cn = 0u;
    g_now = 0.0f;
    v_last = 0u;
}

static void voice_start(const vox_loop_t *l, int32_t s, int rev)
{
    voice_t *v;
    uint32_t k;
    for (k = 0; k < VOX_NV; k++)         /* (what sounds: out, faded) */
        if (vv[k].on)
            vv[k].out = 1u;
    if (!l || s < 0 || (uint32_t)s >= l->nslices)
        return;
    v_last = (v_last + 1u) % VOX_NV;
    v = &vv[v_last];
    if (v->l != l)
        v->base = -1;
    v->l = l;
    v->lo = (float)l->slice[s];
    v->hi = (float)l->slice[s + 1];
    if (v->hi - v->lo < 8.0f)
        return;
    v->dir = rev ? -1.0f : 1.0f;
    v->pos = v->start = rev ? v->hi - 1.0f : v->lo;
    v->env = 0.0f;
    v->on = 1u;
    v->out = 0u;
    v->frz = 0u;
    v->slice = (int8_t)s;
}

void vox_render(float *out, uint32_t n, const vox_ev_t *ev, uint32_t nev, const vox_par_t *p)
{
    uint32_t i, k, e = 0u;
    float inc = p->ratio * (p->half ? 0.5f : 1.0f), sc = 1.0f / 32768.0f;
    for (i = 0; i < n; i++) {
        float y = 0.0f;
        while (e < nev && ev[e].at <= i) {
            voice_start(p->loop, ev[e].slice, ev[e].rev);
            e++;
        }
        g_now += (p->gain - g_now) * 0.002f;
        for (k = 0; k < VOX_NV; k++) {
            voice_t *v = &vv[k];
            if (!v->on)
                continue;
            if (v->l != p->loop)         /* (the loop gone or changed: out) */
                v->out = 1u;
            if (p->freeze && !v->frz && !v->out) {   /* FREEZE: a 1/16 of the bar where it is, round */
                float w = (v->hi - v->lo) * 0.25f;
                v->frz = 1u;
                v->frz_lo = v->dir > 0.0f ? v->pos : v->pos - w;
                v->frz_hi = v->frz_lo + w;
                if (v->frz_lo < v->lo) {
                    v->frz_lo = v->lo;
                    v->frz_hi = v->lo + w;
                }
                if (v->frz_hi > v->hi) {
                    v->frz_hi = v->hi;
                    v->frz_lo = v->hi - w;
                }
            } else if (!p->freeze && v->frz)
                v->frz = 0u;
            if (v->out) {
                v->env -= REL_STEP;
                if (v->env <= 0.0f) {
                    v->on = 0u;
                    continue;
                }
            } else if (v->env < 1.0f)
                v->env = v->env + ATT_STEP > 1.0f ? 1.0f : v->env + ATT_STEP;
            y += hermite(v, v->pos) * v->env;
            v->pos += inc * v->dir;
            if (v->frz) {
                float w = v->frz_hi - v->frz_lo;
                if (v->pos >= v->frz_hi)
                    v->pos -= w;
                else if (v->pos < v->frz_lo)
                    v->pos += w;
            } else if (v->pos >= v->hi - 1.0f || v->pos < v->lo ||
                       (v->pos - v->start) * v->dir > (v->hi - v->lo) * p->gate)
                v->out = 1u;             /* (its end, or GATE's) */
        }
        out[i] = y * sc * g_now;
    }
    while (e < nev) {                    /* (events past the block: none expected; taken at its end) */
        voice_start(p->loop, ev[e].slice, ev[e].rev);
        e++;
    }
}

int vox_playing(float *where)
{
    const voice_t *v = &vv[v_last];
    if (!v->on || v->out || v->hi <= v->lo) {
        *where = 0.0f;
        return -1;
    }
    *where = (v->pos - v->lo) / (v->hi - v->lo);
    return v->slice;
}

BRK_COLD int16_t vox_sample_at(const vox_loop_t *l, uint32_t i)
{
    if (!l || !l->len)
        return 0;
    if (i >= l->len)
        i = l->len - 1u;
    if (scr.l != l)
        scr.base = -1;
    scr.l = l;
    if ((int32_t)i < scr.base || i - (uint32_t)scr.base >= scr.cn)
        chunk_load(l, &scr.base, &scr.cn, scr.cache, i);
    return scr.cache[i - (uint32_t)scr.base];
}
