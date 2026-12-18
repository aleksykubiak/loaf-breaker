/* SPDX-License-Identifier: MPL-2.0 */
/* LOAF BREAKER (16 Dec 2026: "28-57 ms de silence 16 ms après le nouveau loop" in ~3 % of the gapless break changes): the
 * app's glide as app.c does it (the next break centred in the same memory, its first bar written a frame at a time
 * beside the one playing, in at the loop's first step, its second bar written over the old one a frame at a time after
 * the swap, brk_guard as it goes), whatever calls a slice of the new break's second bar meanwhile: the generator's FILL,
 * CHAOS, BRK SEQ's PICK RANDOM, SEQ's break lane, a white key held, a REST on the loop's first step (the voice carried
 * over runs on), a reversed slice running on backwards round the break's end into its unwritten second bar, a break the
 * VST's size (wr's unit, BRK_WR_SH), HALF and FREEZE on a voice carried into a break of fewer slices: never a silence */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "brk.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (getenv("V")) { printf("  "); printf(__VA_ARGS__); printf("\n"); } if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)
#define BLOCK 256u
#define PCM_MAX 106496u                  /* (app.c's pcm_a, CH_PCM_MAX) */
#define MID (PCM_MAX / 2u)
#define GL_CHUNK 12288u                  /* (app.c: samples written a frame) */
#define WR(n) ((uint16_t)((n) >> BRK_WR_SH))   /* (app.c glide_wr: wr's unit) */
static int16_t pcm_a[PCM_MAX];
static int16_t src[2][73000u];
static brk_break_t bk[2];
static const uint32_t LEN[2] = {72993u, 64145u};   /* (145 and 165 BPM, two bars at 22,050 Hz) */
static const uint32_t BPM[2] = {14500u, 16500u};
static const int16_t LVL[2] = {16000, 12000};
static float buf[44100u * 8u];
static uint32_t at_w, seed = 1u, chaos_w;

static uint32_t rnd(void)
{
    seed = seed * 1103515245u + 12345u;
    return seed >> 16;
}
static void hdr(brk_break_t *b, uint32_t k)   /* (app.c break_hdr: centred, pcm_mid) */
{
    uint32_t i;
    static const uint8_t R[4] = {1u << BRK_ROLE_KICK, 1u << BRK_ROLE_HAT, 1u << BRK_ROLE_SNARE, 1u << BRK_ROLE_HAT};
    memset(b, 0, sizeof *b);
    b->pcm = pcm_a + MID - LEN[k] / 2u;
    b->len = LEN[k];
    b->rate = 22050u;
    b->bpm_x100 = BPM[k];
    b->bars = 2u;
    b->nslices = 16u;
    for (i = 0; i <= 16u; i++)
        b->slice[i] = LEN[k] * i / 16u;
    for (i = 0; i < 16u; i++)            /* (a kick, a hat, a snare, a hat: the Slice Map's roles, both bars) */
        b->roles[i] = R[i & 3u];
}
static void run(uint32_t n)              /* (the render, kept from at_w on) */
{
    uint32_t i;
    for (i = 0; i < n; i += BLOCK) {
        uint32_t m = n - i < BLOCK ? n - i : BLOCK;
        if (at_w + m > sizeof buf / sizeof buf[0])
            at_w = 0u;
        brk_render(buf + at_w, m);
        at_w += m;
    }
}
static uint32_t longest_quiet(uint32_t from, uint32_t to)   /* (samples in a row under a tenth of the quieter level) */
{
    uint32_t i, r = 0u, best = 0u;
    for (i = from; i < to; i++) {
        if (buf[i] * 32768.0f < 1200.0f)
            r++;
        else
            r = 0u;
        if (r > best)
            best = r;
    }
    return best;
}
static void begin(void)
{
    brk_padset_t ps;
    brk_gen_t g = {0.0f, 0.7f, 0.3f, 0.5f, 4u};
    uint32_t k, i;
    for (k = 0; k < 2u; k++)
        for (i = 0; i < LEN[k]; i++)
            src[k][i] = LVL[k];
    brk_init();
    brk_guard(0, 0x7FFFFFFF);
    hdr(&bk[0], 0u);
    memcpy((int16_t *)bk[0].pcm, src[0], 2u * LEN[0]);
    brk_set_break(&bk[0]);
    brk_tempo(145.0f);
    brk_half_time(0);
    brk_swing(0.5f);
    brk_gate(1.0f);
    brk_gen(&g);
    chaos_w = 0u;
    brk_chaos(0u);
    brk_poly_mix(0u);
    for (i = 0; i < 64u; i++) {
        brk_step_t s = {BRK_NO_SLICE, 1u, 0, 0u, 1u, 100u, {0u, 0u}};
        brk_step_set(i, &s);
    }
    brk_padset_defaults(&ps);
    brk_padset(&ps);
    brk_play(1);
}
/* one change as app.c's glide does it: the frame the main loop, `late` blocks after the swap before its next one; the
 * longest silence from the old loop's last bar to the new one's first steps */
static uint32_t change(uint32_t k, uint32_t frame, uint32_t late, uint32_t key)
{
    brk_status_t st;
    brk_break_t *nb = &bk[k];
    int16_t *dst;
    uint32_t w, from, h = LEN[k] / 2u;
    do {
        run(BLOCK);
        brk_status(&st);
    } while (st.step != 24);             /* (break_poll: the loop's second bar, the first bar's write ahead of its end) */
    from = at_w;
    hdr(nb, k);
    dst = (int16_t *)nb->pcm;
    for (w = 0u; w < h; w += GL_CHUNK) { /* (stage 3: the first bar, a frame at a time, beside the old second bar) */
        uint32_t to = w + GL_CHUNK < h ? w + GL_CHUNK : h;
        memcpy(dst + w, src[k] + w, 2u * (to - w));
        run(frame);
    }
    nb->wr = WR(h);                      /* (app.c glide_hand: the first bar written, the second to write) */
    brk_swap_at_loop(nb);
    if (key)
        brk_key((int)key, 1);            /* (a white key held across: its slice snapped on the loop's first step) */
    do
        run(BLOCK);
    while (brk_swap_waiting());
    run(late * BLOCK);                   /* (the main loop's next frame) */
    brk_guard(0, (int32_t)h);            /* (stage 2: the second bar over the old one, a frame at a time) */
    for (w = h; w < LEN[k]; w += GL_CHUNK) {
        uint32_t to = w + GL_CHUNK < LEN[k] ? w + GL_CHUNK : LEN[k];
        memcpy(dst + w, src[k] + w, 2u * (to - w));
        brk_guard(0, to < LEN[k] ? (int32_t)to : 0x7FFFFFFF);
        nb->wr = to < LEN[k] ? WR(to) : 0u;
        run(frame);
    }
    run(frame);
    if (key)
        brk_key((int)key, 0);
    run(4u * frame);
    return at_w > from ? longest_quiet(from, at_w) : 0u;
}
static uint32_t changes(const char *what, uint32_t n, uint32_t key)
{
    uint32_t c, q = 0u, worst = 0u;
    for (c = 0; c < n; c++) {
        uint32_t frame = (2u + rnd() % 3u) * BLOCK, late = rnd() % 4u;   /* (frames of 12-17 ms, 0-17 ms late) */
        uint32_t d;
        if (chaos_w)                     /* (another SEED each change: other slices of the role) */
            brk_chaos(chaos_w | (c * 53u & 0xFFu) << 24);
        d = change((c + 1u) & 1u, frame, late, key);
        if (d > q)
            q = d;
        if (d >= 64u)
            worst++;
    }
    CHECK(q < 64u, "%s: %u changes, never a silence (the longest %u samples, %u changes with one)", what, n, q, worst);
    return q;
}

int main(void)
{
    uint32_t i;
    /* 1. the generator's FILL (every bar a phrase's last: a random slice, a repeat of the last one or the one next to it,
     * any step) */
    {
        brk_gen_t g = {0.6f, 0.0f, 0.5f, 1.0f, 1u};
        begin();
        brk_gen(&g);
        changes("FILL", 24u, 0u);
    }
    /* 2. CHAOS (a hit swapped for another of its role, reversed, rolled) */
    {
        begin();
        chaos_w = 100u | 60u << 16;
        changes("CHAOS", 24u, 0u);
    }
    /* 3. BRK SEQ, PICK RANDOM (each hit any slice of its role), CHAOS on its hits */
    {
        begin();
        brk_poly(0u, 32u);
        brk_poly(1u, 32u);
        brk_poly(2u, 32u);
        brk_poly_steps(0u, 0u, 0x01010101u);
        brk_poly_steps(1u, 0u, 0x10101011u);
        brk_poly_steps(2u, 0u, 0x44444444u);
        brk_poly_mix(1u | 3u << 2);
        chaos_w = 40u | 30u << 16;
        changes("BRK SEQ PICK RANDOM", 24u, 0u);
    }
    /* 4. SEQ's break lane: the loop's first steps slices of the second bar (a ratchet, a step's ROLL) */
    {
        brk_step_t s;
        begin();
        for (i = 0; i < 4u; i++) {
            brk_step_get(i, &s);
            s.slice = (int8_t)(15 - (int)i);
            s.on = 1u;
            s.ratchet = i == 1u ? 3u : 1u;
            s.rsv[0] = i == 2u ? (uint8_t)BRK_SROLL_32 : 0u;
            brk_step_set(i, &s);
        }
        changes("SEQ's break lane", 16u, 0u);
    }
    /* 5. a REST on the loop's first step: the voice carried over runs on */
    {
        brk_step_t s;
        begin();
        brk_step_get(0u, &s);
        s.on = 0u;
        brk_step_set(0u, &s);
        changes("a REST on the loop's first step", 16u, 0u);
    }
    /* 6. a white key held across the change (its slice in the second bar) */
    {
        brk_keyset_t ks;
        begin();
        brk_keyset_defaults(&ks);
        ks.len = 3u;
        brk_keyset(13u, &ks);
        changes("a white key held", 12u, 13u);
    }
    /* 7. what plays: the slice asked in the second bar (15) as its twin a bar earlier (7) while the bar is written, the
     * one asked once written */
    {
        brk_step_t s;
        brk_status_t st;
        brk_break_t *nb = &bk[1];
        uint32_t h = LEN[1] / 2u;
        int32_t first, next;
        begin();
        brk_step_get(0u, &s);
        s.slice = 15;
        brk_step_set(0u, &s);
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 24);
        hdr(nb, 1u);
        memcpy((int16_t *)nb->pcm, src[1], 2u * h);
        nb->wr = WR(h);
        brk_swap_at_loop(nb);
        do
            run(BLOCK);
        while (brk_swap_waiting());
        brk_status(&st);
        first = st.slice;
        memcpy((int16_t *)nb->pcm + h, src[1] + h, 2u * (LEN[1] - h));
        brk_guard(0, 0x7FFFFFFF);
        nb->wr = 0u;
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 31);
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 0);
        next = st.slice;
        CHECK(first == 7 && next == 15, "the second bar's slice 15 asked: its twin 7 while written (%d), 15 after (%d)",
              (int)first, (int)next);
    }
    /* 8. no glide's mark (wr 0: a break whole): every start as asked, even under a guard, as before */
    {
        brk_step_t s;
        brk_status_t st;
        begin();
        brk_step_get(0u, &s);
        s.slice = 12;
        brk_step_set(0u, &s);
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 30);
        brk_guard(0, (int32_t)(LEN[0] / 2u));
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 0);
        CHECK(st.slice == 12, "a guard alone (no glide): the slice asked (%d)", st.slice);
        brk_guard(0, 0x7FFFFFFF);
    }
    /* 9. a slice reversed on the loop's first step, the steps after it RESTs: it runs on backwards round the break's
     * start into the second bar's end, not written yet with slow frames (the main loop 139 ms apart): the first bar's
     * end there, never a silence */
    {
        brk_step_t s;
        begin();
        brk_step_get(0u, &s);
        s.slice = 0;
        s.flags = STEP_REVERSE;
        brk_step_set(0u, &s);
        for (i = 1u; i < 8u; i++) {
            brk_step_get(i, &s);
            s.on = 0u;
            brk_step_set(i, &s);
        }
        {
            uint32_t c, q = 0u, d;
            for (c = 0; c < 8u; c++) {
                d = change((c + 1u) & 1u, 24u * BLOCK, rnd() % 4u, 0u);
                if (d > q)
                    q = d;
            }
            CHECK(q < 64u, "a reversed slice round the break's start, slow frames: never a silence (the longest %u)", q);
        }
    }
    /* 10. a break as long as the VST's (2^20 samples of memory, its two bars 300,000 samples here: wr's unit holds them):
     * the second bar's slice 15 asked on the loop's first step plays its twin 7, never a silence */
    {
        static int16_t big[1u << 20];
        static brk_break_t lb[2];
        static const uint32_t L[2] = {300000u, 280000u};
        brk_step_t s;
        brk_status_t st;
        uint32_t k, w, from, q;
        int32_t first;
        begin();
        for (k = 0; k < 2u; k++) {
            memset(&lb[k], 0, sizeof lb[k]);
            lb[k].pcm = big + (1u << 19) - L[k] / 2u;
            lb[k].len = L[k];
            lb[k].rate = 44100u;
            lb[k].bpm_x100 = k ? 7560u : 7056u;   /* (two bars of 280,000 / 300,000 samples at 44.1 kHz) */
            lb[k].bars = 2u;
            lb[k].nslices = 16u;
            for (i = 0; i <= 16u; i++)
                lb[k].slice[i] = L[k] * i / 16u;
        }
        for (i = 0; i < L[0]; i++)
            ((int16_t *)lb[0].pcm)[i] = 16000;
        brk_set_break(&lb[0]);
        brk_tempo(140.0f);
        brk_step_get(0u, &s);
        s.slice = 15;
        brk_step_set(0u, &s);
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 24);
        at_w = from = 0u;
        for (i = 0; i < L[1] / 2u; i++)  /* (the first bar, beside the old second) */
            ((int16_t *)lb[1].pcm)[i] = 12000;
        lb[1].wr = WR(L[1] / 2u);
        brk_swap_at_loop(&lb[1]);
        do
            run(BLOCK);
        while (brk_swap_waiting());
        brk_status(&st);
        first = st.slice;
        brk_guard(0, (int32_t)(L[1] / 2u));
        for (w = L[1] / 2u; w < L[1]; w += GL_CHUNK) {
            uint32_t to = w + GL_CHUNK < L[1] ? w + GL_CHUNK : L[1];
            for (i = w; i < to; i++)
                ((int16_t *)lb[1].pcm)[i] = 12000;
            brk_guard(0, to < L[1] ? (int32_t)to : 0x7FFFFFFF);
            lb[1].wr = to < L[1] ? WR(to) : 0u;
            run(3u * BLOCK);
        }
        run(8u * BLOCK);
        q = longest_quiet(from, at_w);
        CHECK(first == 7 && q < 64u, "a break of 280,000 samples: slice 15 asked, its twin 7 (%d), never a silence (%u)",
              (int)first, q);
        brk_set_break(&bk[0]);
    }
    /* 11. a voice carried over from a break of more slices (32) into one of fewer (16), HALF holding the sequencer, no
     * glide's mark to move it (wr 0): its slice the new break's at its place, so FREEZE then loops a slice of this break,
     * never one past its end (a loop of 2^32 samples: silence until let go) */
    {
        brk_step_t s;
        brk_status_t st;
        uint32_t from, q;
        begin();
        hdr(&bk[1], 1u);                 /* (the shorter break first: the voice's place falls within the longer one) */
        memcpy((int16_t *)bk[1].pcm, src[1], 2u * LEN[1]);
        bk[1].nslices = 32u;
        for (i = 0; i <= 32u; i++)
            bk[1].slice[i] = LEN[1] * i / 32u;
        for (i = 0; i < 32u; i++)
            bk[1].roles[i] = 1u << BRK_ROLE_HAT;
        brk_set_break(&bk[1]);
        brk_step_get(30u, &s);
        s.slice = 30;
        brk_step_set(30u, &s);
        do {
            run(BLOCK);
            brk_status(&st);
        } while (st.step != 30);
        brk_pad(PAD_HALF, 1);            /* (the slice 30 runs on, slowed, the sequencer quiet) */
        run(BLOCK);
        hdr(&bk[0], 0u);
        memcpy((int16_t *)bk[0].pcm, src[0], 2u * LEN[0]);   /* (whole: wr 0) */
        brk_swap_at_loop(&bk[0]);
        do
            run(BLOCK);
        while (brk_swap_waiting());
        run(4u * BLOCK);
        brk_pad(PAD_FREEZE, 1);
        from = at_w;
        run(40u * BLOCK);
        brk_status(&st);
        q = longest_quiet(from, at_w);
        brk_pad(PAD_FREEZE, 0);
        brk_pad(PAD_HALF, 0);
        CHECK(st.slice >= 0 && st.slice < 16 && q < 64u, "HALF across a change to fewer slices, then FREEZE: a slice of "
              "the new break (%d), never a silence (%u)", (int)st.slice, q);
    }
    printf("%d of %d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
