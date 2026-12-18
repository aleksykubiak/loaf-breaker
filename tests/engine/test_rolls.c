/* SPDX-License-Identifier: MPL-2.0 */
/* LOAF BREAKER (15 Dec 2026, FLEXOR: "des micro coupures en utilisant les touches noires de rolls"): a roll key never cuts the break */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "brk.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (getenv("V")) { printf("  "); printf(__VA_ARGS__); printf("\n"); } if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)
#define BLOCK 256u
static int16_t pcm[2u * 80000u];
static brk_break_t bk[2];
static float buf[44100u * 12u];

/* a break as the bank's (22,050 Hz, 145 BPM, two bars, 16 slices of two steps); kind 0 a steady level (the output then
 * the voices' summed level), 1 a ramp (the output stands still only when the tape does) */
static void mk(brk_break_t *b, int16_t *at, int kind)
{
    uint32_t i, len = 72993u;
    memset(b, 0, sizeof *b);
    for (i = 0; i < len; i++)
        at[i] = kind ? (int16_t)((int32_t)(i % 509u) * 50 - 12700) : (int16_t)16000;
    b->pcm = at;
    b->len = len;
    b->rate = 22050u;
    b->bpm_x100 = 14500u;
    b->bars = 2u;
    b->nslices = 16u;
    for (i = 0; i <= 16u; i++)
        b->slice[i] = len * i / 16u;
    brk_auto_roles(b);
}
static void start(int kind, float tempo, int bt, float gate)
{
    brk_padset_t ps;
    brk_init();
    mk(&bk[0], pcm, kind);
    brk_set_break(&bk[0]);
    brk_tempo(tempo);
    brk_half_time(bt);
    brk_swing(0.5f);
    brk_gate(gate);
    brk_padset_defaults(&ps);
    brk_padset(&ps);
    brk_play(1);
}
static void run(uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i += BLOCK)
        brk_render(buf + i, n - i < BLOCK ? n - i : BLOCK);
}
static float level(uint32_t from, uint32_t n)   /* (the steady break's level: 1 one voice at full) */
{
    float m = 10.0f;
    uint32_t i;
    for (i = from; i < from + n; i++)
        if (buf[i] < m)
            m = buf[i];
    return m * 32768.0f / 16000.0f;
}
static uint32_t longest_quiet(uint32_t from, uint32_t n)   /* (samples in a row under a tenth of the level) */
{
    uint32_t i, r = 0u, best = 0u;
    for (i = from; i < from + n; i++) {
        if (buf[i] * 32768.0f < 1600.0f)
            r++;
        else
            r = 0u;
        if (r > best)
            best = r;
    }
    return best;
}
static uint32_t longest_still(uint32_t from, uint32_t n)
{
    uint32_t i, r = 0u, best = 0u;
    for (i = from + 1u; i < from + n; i++) {
        if (buf[i] == buf[i - 1u])
            r++;
        else
            r = 0u;
        if (r > best)
            best = r;
    }
    return best;
}

int main(void)
{
    uint32_t k, worst_k = 0u;
    float worst = 10.0f;
    /* 1. a tap (let go before its step): its roll over at the next step, the break back: never a voice cut while loud
     * (the roll's repeat lands a sample before that step: it was overwritten at full, a click and 1 ms of nothing) */
    {
        static const float T[4] = {145.0f, 230.0f, 170.0f, 160.0f};
        static const int BT[4] = {0, 1, 1, 0};
        uint32_t t;
        for (t = 0; t < 4u; t++) {
            uint32_t sl16 = (uint32_t)(44100.0f * 15.0f / T[t]);
            start(0, T[t], BT[t], 1.0f);
            run(sl16 * 4u);
            for (k = 0; k < 48u; k++) {  /* (taps at every place in a step, R16 and R32, one block held) */
                uint32_t at = (sl16 * 4u + (k * 997u) % (sl16 * 2u)) / BLOCK * BLOCK, p = k & 1u ? PAD_ROLL32 : PAD_ROLL16;
                float m;
                run(at - (at / BLOCK * BLOCK) + (k * 4099u) % (sl16 * 3u) / BLOCK * BLOCK + BLOCK);
                brk_pad((int)p, 1);
                run(BLOCK);
                brk_pad((int)p, 0);
                run(sl16 * 6u);
                m = level(0u, sl16 * 6u);
                if (m < worst)
                    worst = m, worst_k = k + 100u * t;
            }
        }
        CHECK(worst > 0.5f, "a roll tapped never cuts the break: its level at least half (%.3f, tap %u)", worst, worst_k);
    }
    /* 2. GATE under 100 %: a roll owns its voice, the gate never silences it until its first repeat (R8 at the break's
     * own tempo: up to 2.2 steps of nothing) */
    {
        uint32_t sl16 = (uint32_t)(44100.0f * 15.0f / 145.0f), q = 0u, d;
        start(0, 145.0f, 0, 0.9f);
        run(sl16 * 4u);
        for (k = 0; k < 16u; k++) {
            run(sl16 + (k * 1531u) % sl16 / BLOCK * BLOCK);
            brk_pad(PAD_ROLL8, 1);
            run((sl16 + sl16 * (k % 8u) / 10u) / BLOCK * BLOCK + sl16 / 2u / BLOCK * BLOCK);   /* (1.1-1.8 steps held) */
            brk_pad(PAD_ROLL8, 0);
            run(sl16 * 4u);
            d = longest_quiet(0u, sl16 * 4u);
            if (d > q)
                q = d;
        }
        CHECK(q < sl16 / 3u, "GATE 90 %%: a roll never leaves the break quiet longer than the gate does (%u samples)", q);
    }
    /* 3. BRK SEQ's STOP (a tape stop to the next hit): a roll begun on it is not frozen with it */
    {
        uint32_t sl16 = (uint32_t)(44100.0f * 15.0f / 145.0f), s = 0u, w, j;
        start(1, 145.0f, 0, 1.0f);
        for (j = 0; j < 4u; j++)
            brk_poly(j, 16u);
        brk_poly_steps(3u, 0u, 0xFFFFu);  /* (the LOOP lane on every 16th) */
        brk_poly(4u, 16u);
        for (w = 0; w < 16u; w++)          /* (the FX row: a STOP on the 16th 12) */
            brk_poly_fx(w, w == 3u ? 7u : 0u);
        brk_poly_mix(1u);
        run(sl16 * 4u);
        for (k = 0; k < 12u; k++) {
            brk_status_t st;
            do {                          /* (pressed in the 16th before the STOP: the roll begins on it) */
                run(BLOCK);
                brk_status(&st);
            } while ((st.step & 15) != 11 || st.phase < 0.3f + 0.05f * (float)(k % 8u));
            brk_pad(k & 1u ? PAD_ROLL16 : PAD_ROLL8, 1);
            run(sl16 * 4u / BLOCK * BLOCK);
            brk_pad(k & 1u ? PAD_ROLL16 : PAD_ROLL8, 0);
            w = longest_still(0u, sl16 * 4u / BLOCK * BLOCK);
            if (w > s)
                s = w;
            run(sl16 * 3u);
        }
        CHECK(s < 200u, "STOP: a roll begun on it plays on, never frozen (%u samples standing still)", s);
    }
    /* 4. the break changed at the loop (the app's gapless change: brk_swap_at_loop, its second bar silent while written,
     * brk_guard) with a roll held across: the roll goes on, on the new break */
    {
        uint32_t sl16 = (uint32_t)(44100.0f * 15.0f / 145.0f), q = 0u, d;
        brk_status_t st;
        start(0, 145.0f, 0, 1.0f);
        mk(&bk[1], pcm + 80000u, 0);
        for (k = 0; k < 6u; k++) {
            brk_break_t *nb = &bk[(k + 1u) & 1u];
            do {
                run(BLOCK);
                brk_status(&st);
            } while (st.step != 29);
            brk_swap_at_loop(nb);
            brk_pad(k & 1u ? PAD_ROLL16 : PAD_ROLL8, 1);
            do {
                run(BLOCK);
                brk_status(&st);
            } while (brk_swap_waiting());
            brk_guard(0, (int32_t)(nb->len / 2u));   /* (its second bar being written: silent meanwhile) */
            run(sl16 * 3u / BLOCK * BLOCK);
            d = longest_quiet(0u, sl16 * 3u / BLOCK * BLOCK);
            if (d > q)
                q = d;
            brk_guard(0, 0x7FFFFFFF);
            brk_pad(k & 1u ? PAD_ROLL16 : PAD_ROLL8, 0);
            run(sl16 * 4u);
        }
        CHECK(q < 64u, "a roll held across the break's change at the loop goes on (quiet %u samples)", q);
    }
    printf("%d of %d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
