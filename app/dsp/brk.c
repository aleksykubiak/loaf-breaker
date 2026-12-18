/* SPDX-License-Identifier: MPL-2.0 */
/* CHOPPAH's break engine (brk.h): the sequencer, the generator, the pads and two crossfading slice voices. */
#include "brk.h"
#include "brk_math.h"

#define FADE_IN 44.0f                    /* samples: 1 ms in, 2 ms out on every cut (PRD A-6) */
#define FADE_OUT 88.0f
#define GATE_FADE 132.0f                 /* samples: a gated slice's 3 ms fade */
#define QLEN 32u                         /* key events between two renders */

/* ---------------------------------------------------------------- shared --- */
/* written by the main loop, read by the render (single words) */
static const brk_break_t *volatile brk_now;
static const brk_break_t *volatile p_swap;   /* a break waiting for the next step (brk_swap_break) */
static const brk_break_t *volatile p_swap_loop;   /* (8 Dec 2026) a break waiting for the loop's first step, its voices
                                          * carried over (brk_swap_at_loop) */
static const brk_break_t *swap_keep(float *po);
static volatile int p_mute;              /* the break silent (brk_mute), still running */
static float mute_amp = 1.0f;
static volatile float p_tempo = 136.9f, p_pitch, p_swing = 0.5f;
static volatile int p_playing;
static volatile uint32_t p_pads;         /* bit PAD_*: held */
static volatile uint32_t p_pad_off;      /* RAJZEFIBER: the pads the break leaves alone (their target the VOX alone) */
static volatile uint32_t p_reset;        /* a count: changed = reset at the next render */
static volatile int p_keep;              /* pitch keeps the length (granular), not the speed */
static volatile int p_half_mt = 1;       /* GLOUPI BREAKS: HALF SPEED keeps the pitch (master tempo) */
static volatile uint8_t p_bhalf;  /* LOAF BREAKER (0.256, FLEXOR): the break at half the tempo (a step every two
                                          * 16ths, at its own speed: a 115 break under a 230 terror kick), the drums
                                          * and the clock at the tempo */
static volatile uint8_t p_bslow;           /* (2 Dec 2026, FLEXOR) HALF: BRK SEQ, its rolls and STOP and a SEQ step's ROLL in
                                          * the break's own 16ths; HALF FAST (0): in the tempo's, as before 0.9.110 (the
                                          * break's steps on the even ones only: BRK SEQ twice as fast, one step in two) */
static volatile uint8_t p_bdbl;            /* (13 Dec 2026, FLEXOR: "une 4eme option pour le break time : DOUBLE") the break
                                          * at twice the tempo: two of its steps a 16th (the second at the 16th's middle,
                                          * dbl_p), BRK SEQ and the rolls in its own 16ths; the drums and the clock at
                                          * the tempo */
static uint8_t dbl_p;                    /* (DOUBLE: 1 while the 16th's second step waits: on at to_next <= step_in_len) */
static uint8_t dbl_h;                    /* (DOUBLE: 1 during that second step) */
static volatile int p_vinyl = 1;         /* LOAF BREAKER: the VINYL BREAK pad slows the break (0: the drums alone) */
static volatile float p_gate = 1.0f;     /* how much of each of the loop's slices sounds */
static volatile float p_snap = 0.5f;     /* where a key pressed while playing begins: slices (0 at once) */
static volatile float p_grain = 1323.0f; /* its grains, samples (30 ms) */
static brk_gen_t p_gen;
static brk_padset_t p_ps;                /* the pads' settings (brk_padset) */
static brk_step_t pat[BRK_MAX_STEPS];
static volatile uint32_t p_keys[BRK_KEYS];   /* the white keys' settings, a brk_keyset_t a word */
static volatile uint32_t p_slx[BRK_KEYS];    /* each slice's effect, a brk_slicefx_t a word */
typedef union { uint32_t w; brk_slicefx_t f; } slxword_t;
const char *const BRK_SLX_NAME[BRK_SLX] = {"OFF", "LO-PASS", "HI-PASS", "CRUNCH", "DRIVE", "RING MOD", "ECHO", "VERB"};
static float *send_echo, *send_verb;     /* the render's throws (brk_sends) */
typedef union { uint32_t w; brk_keyset_t k; } keyword_t;

const char *const BRK_ROLL_DIV_NAME[BRK_ROLL_DIVS] = {"1/4", "1/8", "1/16", "1/32", "1/64", "1/8T", "1/16T", "1/32T",
                                                           "3/8", "3/16", "3/32"};
const uint8_t BRK_ROLL_ORDER[BRK_ROLL_DIVS] = {8u, 0u, 9u, 1u, 10u, 2u, 3u, 4u, 5u, 6u, 7u};
const char *const BRK_GATE_DIV_NAME[BRK_GATE_DIVS] = {"1/8", "1/16", "1/32"};
static const float ROLL_STEPS[BRK_ROLL_DIVS] = {4.0f, 2.0f, 1.0f, 0.5f, 0.25f, 4.0f / 3.0f, 2.0f / 3.0f, 1.0f / 3.0f,
                                                    6.0f, 3.0f, 1.5f};
static const float GATE_STEPS[BRK_GATE_DIVS] = {2.0f, 1.0f, 0.5f};
const float BRK_KEY_SLICES[BRK_KEY_LENS] = {0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f, 1.5f, 3.0f, 0.75f};
const uint8_t BRK_KEY_ORDER[BRK_KEY_LENS] = {0u, 1u, 2u, 10u, 3u, 8u, 4u, 9u, 5u, 6u, 7u};
const char *const BRK_KEY_MODE_NAME[BRK_KEY_MODES] = {"LOOP", "PING-PONG", "REVERSE", "ONE SHOT"};

typedef struct { int8_t slice; uint8_t down; } kev_t;
static kev_t q[QLEN];
static volatile uint32_t q_w, q_r;       /* the main loop writes q_w, the render q_r */

/* ----------------------------------------------------------------- render --- */
typedef struct {
    float pos, dir;                      /* dir +1 / -1 */
    float lo, hi;                        /* bounds: it stops (or loops) there */
    float amp, amp_to, amp_step;
    float env, env_k;                    /* (0.9.50: a key's DECAY, from 1 down a sample at a time; env_k 1: none) */
    int32_t slice;
    uint8_t active, loop;
    uint8_t wrap;                        /* runs on round the whole loop (playing, forwards) */
    float g_pos[2], g_age;               /* KEEP LENGTH: the two grains' read positions, samples into the cycle */
    float gate_left;                     /* the gate: the break's samples left before it fades (< 0: no gate) */
    /* the slice's own effect (brk_slicefx), set as it starts */
    uint8_t fxt, kk;                     /* (kk: begun on a step with a kick, BREAK MIX's ON KICK) */
    float lvl, echo, verb;               /* its level; its throws */
    float f1, f2, fa1, fa2, fa3, fk;     /* LO-PASS / HI-PASS: a TPT state-variable filter */
    float fq, fstep, fph, fhold;         /* CRUNCH: levels, the rate's step, phase, held; RING: fstep, fph, fq = mix */
    float fg;                            /* DRIVE: gain */
} voice_t;

static voice_t v[2];
static int cur;                          /* the voice that plays; the other fades out */
static voice_t lv[2];                    /* the layer's two voices (a key held in the split's other half, PRD S-032) */
static int lcur;
static int32_t step = -1, last_slice = -1;
static uint32_t bar, held_mask, reset_seen, pads_now, rng = 0x1234567u;
static float to_next;                    /* samples to the next step */
static float tape = 1.0f;                /* tape stop: 1 running .. 0 stopped */
static float gate_amp = 1.0f;
/* rolls (beat repeat), ratchets */
static float roll_len, roll_left, roll_pos;
static float bc_tape = 1.0f, bc_tdec;   /* (BRKCORE / BRK SEQ's tape stop: 1 running, its fall) */
static int32_t roll_slice = -1;
static uint8_t roll_arm;                 /* a roll pressed while playing starts at the next step (quantised) */
static int32_t roll_pad = -1;            /* the roll pad whose rate rolls (the last pressed) */
static uint32_t roll_n;                  /* repeats since the roll began */
static uint8_t roll_hold;                /* (6 Dec 2026: START NEXT 1/8 / BEAT: armed, waiting past this step) */
static uint32_t roll_start(void)         /* (the roll pad's START, BRK_RS_*) */
{
    uint32_t r = p_ps.rsv[1];
    return roll_pad >= 0 && (r & 0xC0u) == BRK_RS_TAG ? r >> (2 * roll_pad) & 3u : BRK_RS_GRID;
}
static uint8_t roll_tap;                 /* (3 Dec 2026, FLEXOR: "les input des rolls sont incohérents") the roll pads
                                          * let go before its step came: the roll all the same, for that one step */
static float roll_gain = 1.0f;           /* this repeat's level (the decay) */
static float gate_pos;                   /* samples into the gate's cycle */
static float rat_len, rat_left;
static uint32_t rat_count;
static float sr_len, sr_left, sr_pitch;  /* (29 Nov 2026: a step's ROLL: its length in samples, the next hit's, pitch) */
static int32_t sr_slice = -1;            /* (the slice it rolls, -1 none) */
static int sr_rev;
static int32_t rat_slice;
static int rat_rev;
static float rat_pitch, step_pitch, rat_dp;   /* (rat_dp, 0.9.95: a big roll's pitch a repeat) */
static uint32_t step_in_len;             /* the length of the step playing, for the gate */
static float step_age;
static brk_status_t status;
/* the key loops (brk_keyset), two lanes. Lane 0: the key held last loops its window on the loop's own voices
 * (the sequencer quiet meanwhile), restarting every steps 16ths. Lane 1, the layer (PRD S-032): with a split
 * (brk_split), a key held in the half lane 0's key isn't in loops on voices of its own, on top; one a half, the last
 * key pressed in a half winning */
typedef struct {
    voice_t *pv;                         /* its two voices */
    int *pc;                             /* which of them plays */
    int32_t slice;                       /* the key looping, -1 none */
    int32_t pending;                     /* a key pressed while playing, waiting for its snap point (BRK_NO_SLICE) */
    uint32_t pending_at;                 /* the snap: the step (counted from the reset) it begins on */
    float pending_wait;                  /* or, less than a step apart, the samples until it does (< 0: a step) */
    brk_keyset_t set;                    /* its settings, as the repeat playing began */
    float steps;                         /* its length in 16ths of the tempo */
    float left;                          /* samples to the next repeat */
    float lo, w;                         /* its window in the break's samples */
    float pitch;                         /* semitones, while its sound plays */
    uint32_t n;                          /* repeats since the key went down */
} lane_t;
static lane_t kl[2] = {{v, &cur, -1, BRK_NO_SLICE, 0u, -1.0f, {3u, 0, 0u, 0u}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0u},
                       {lv, &lcur, -1, BRK_NO_SLICE, 0u, -1.0f, {3u, 0, 0u, 0u}, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0u}};
#define K0 (&kl[0])
#define K1 (&kl[1])
/* the split (PRD S-030): brk_break_t.split (its half alone, 0.9.71-0.9.72, out since: no half latched) */
static volatile uint32_t p_spm;          /* (8 Dec 2026, FLEXOR: the split's DISPO) a bit a 16th of the loop: 1 B, 0 A */
static volatile uint8_t p_spon;          /* (0: none, the loop as it lies, A then B) */
static volatile float p_splv = 1.0f;     /* (the split's B LEVEL) */
/* MIDI clock */
#define CLK_MAX 32u
static uint16_t clk_off[CLK_MAX];        /* the last render's ticks: their sample offsets */
static uint32_t clk_cnt;
static float clk_left;                   /* samples to the next tick */
static uint32_t clk_k = 12u;             /* ticks given in this pair of 16ths (12: done until the next pair) */
#define EV_MAX 8u
static uint16_t ev_off[EV_MAX];          /* the last render's steps: offsets and places in the bar */
static uint8_t ev_idx[EV_MAX];
static uint16_t hs_off[EV_MAX];          /* (5 Dec 2026, FLEXOR: crossbreed, the kick's attack under a snare) the slices begun
                                          * on the last render's steps: their offsets and roles (brk_hit_events) */
static uint8_t hs_role[EV_MAX], hs_cnt, hs_new;
static uint32_t ev_cnt;
static uint32_t steps_total;             /* steps begun since the reset (the outside clock counts from its start) */
static uint32_t pat_org;                 /* LOAF BREAKER: steps_total at the pattern's first step (brk_rewind): the
                                          * steps' places (the drums' bars, bar16, bar64) count from it */
/* the break's own 16ths since the pattern began (HALF: one every two of the tempo's; DOUBLE: two each), and the
 * length of one against the tempo's */
static uint32_t bpos(void)
{
    uint32_t q = steps_total - pat_org;
    return p_bslow ? q >> 1 : p_bdbl ? 2u * q + dbl_h : q;
}
static float bfac(void) { return p_bslow ? 2.0f : p_bdbl ? 0.5f : 1.0f; }
static volatile uint32_t p_rewind;       /* a count: changed = the next step is the pattern's first */
static uint32_t rewind_seen;
static int was_playing;                  /* the transport at the last render: a stop fades the break out */
static volatile uint32_t n_renders;

static volatile int32_t p_glo = 0, p_ghi = 0x7FFFFFFF;   /* (29 Nov 2026: brk_guard: the samples the break may read) */
/* (16 Dec 2026) a read past what the gapless change has written of the new break's second bar (a voice carried over
 * that runs on there, one wrapping backwards round the break's end, one crossing into it from the first bar, a key's
 * or FREEZE's loop): the same place a bar earlier (the second bar's place times the first bar's length over the
 * second's), written, instead of silence; -1: none (no glide, or not in the second bar) */
BRK_COLD static int32_t pcm_twin(const brk_break_t *b, int32_t i)
{
    int32_t h, m, x;
    if (!b->wr || i < 0 || b->bars != 2u)
        return -1;
    if ((uint32_t)i >= b->len)
        i = (int32_t)b->len - 1;
    h = (int32_t)(b->split ? b->slice[b->split] : b->len / 2u);
    m = (int32_t)b->len - h;
    if (i < h || m < 1)
        return -1;
    x = m == h ? i - h : (int32_t)((float)(i - h) * (float)h / (float)m);
    return x >= 0 && x < h && x >= p_glo && x < p_ghi ? x : -1;
}
static inline float pcm_at(const brk_break_t *b, int32_t i)
{
    if ((i < p_glo || i >= p_ghi) && (i = pcm_twin(b, i)) < 0)   /* (the new break being written round them: silence,
                                          * never its samples; 16 Dec 2026: a glide's twin, written) */
        return 0.0f;
    if (i < 0)
        i = 0;
    else if ((uint32_t)i >= b->len)
        i = (int32_t)b->len - 1;
    return (float)b->pcm[i];
}

/* 4-point Hermite (PRD E-1) */
static inline float hermite(const brk_break_t *b, float pos)
{
    int32_t i = (int32_t)pos, glo = p_glo, ghi = p_ghi;
    float t = pos - (float)i, xm1, x0, x1, x2;
    if (i >= 1 && i - 1 >= glo && i + 2 < ghi && (uint32_t)i + 2u < b->len) {   /* (16 Dec 2026: the four inside the
                                          * break and its guard, read straight: pcm_at's own values, four checks fewer) */
        const int16_t *q = b->pcm + i;
        xm1 = (float)q[-1];
        x0 = (float)q[0];
        x1 = (float)q[1];
        x2 = (float)q[2];
    } else {
        xm1 = pcm_at(b, i - 1);
        x0 = pcm_at(b, i);
        x1 = pcm_at(b, i + 1);
        x2 = pcm_at(b, i + 2);
    }
    float c1 = 0.5f * (x1 - xm1);
    float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

static float step_len(void)              /* a 16th at the tempo, in samples */
{
    float t = brk_clampf(p_tempo, 40.0f, 300.0f);
    return (float)BRK_SR * 60.0f / (t * 4.0f);
}

static uint32_t loop_steps(const brk_break_t *b)
{
    uint32_t n = (b ? b->bars : 1u) * BRK_STEPS_PER_BAR;
    return n < 1u ? 1u : n > BRK_MAX_STEPS ? BRK_MAX_STEPS : n;
}

/* a voice's slice effect, from the slice's settings as it starts (voice_start_in's: the shared maths, brk_math.c) */
static void voice_fx(voice_t *n, const brk_break_t *b, int32_t s)
{
    slxword_t u;
    float a, t;
    (void)b;
    u.w = (s >= 0 && (uint32_t)s < BRK_KEYS) ? p_slx[s] : 0x64000000u;   /* (off, level 100) */
    a = (float)(u.f.amount > 100u ? 100u : u.f.amount) * 0.01f;
    t = (float)(u.f.tone > 100u ? 100u : u.f.tone) * 0.01f;
    n->fxt = u.f.type < BRK_SLX ? u.f.type : SLX_OFF;
    n->lvl = (float)(u.f.level > 100u ? 100u : u.f.level) * 0.01f;
    n->echo = n->verb = 0.0f;
    n->f1 = n->f2 = n->fph = n->fhold = 0.0f;
    switch (n->fxt) {
    case SLX_LOPASS:
    case SLX_HIPASS: {                   /* LO-PASS 16 kHz down to 150 Hz, HI-PASS 30 Hz up to 5 kHz */
        float hz = n->fxt == SLX_LOPASS ? 16000.0f * brk_exp2f_c(-a * 6.74f) : 30.0f * brk_exp2f_c(a * 7.38f);
        float g = brk_tan_pi_c(hz / (float)BRK_SR);
        n->fk = 2.0f - 1.9f * t;
        n->fa1 = 1.0f / (1.0f + g * (g + n->fk));
        n->fa2 = g * n->fa1;
        n->fa3 = g * n->fa2;
        break;
    }
    case SLX_CRUNCH:                     /* 16 bits at 44.1 kHz down to 3 bits at 2.8 kHz */
        n->fq = brk_exp2f_c(15.0f - 12.0f * a);
        n->fstep = brk_exp2f_c(-a * 4.0f);
        break;
    case SLX_DRIVE:
        n->fg = 1.0f + 24.0f * a * a;
        break;
    case SLX_RING:                       /* 40 Hz .. 2 kHz, mixed by tone (0: half) */
        n->fstep = 40.0f * brk_exp2f_c(a * 5.64f) / (float)BRK_SR;
        n->fq = 0.5f + 0.5f * t;
        break;
    case SLX_ECHO:
        n->echo = a;
        break;
    case SLX_VERB:
        n->verb = a;
        break;
    default:
        break;
    }
}

/* the voice's sample through its slice effect (the ECHO and VERB throws are taken from it after) */
static inline float voice_fx_run(voice_t *o, float x)
{
    switch (o->fxt) {
    case SLX_LOPASS:
    case SLX_HIPASS: {
        float v3 = x - o->f2, v1 = o->fa1 * o->f1 + o->fa2 * v3, v2 = o->f2 + o->fa2 * o->f1 + o->fa3 * v3;
        o->f1 = 2.0f * v1 - o->f1;
        o->f2 = 2.0f * v2 - o->f2;
        x = o->fxt == SLX_LOPASS ? v2 : x - o->fk * v1 - v2;
        break;
    }
    case SLX_CRUNCH:                     /* (x in the PCM's units, +-32768) */
        o->fph += o->fstep;
        if (o->fph >= 1.0f) {
            o->fph -= 1.0f;
            o->fhold = (float)(int32_t)(x * (1.0f / 32768.0f) * o->fq) / o->fq * 32768.0f;
        }
        x = o->fhold;
        break;
    case SLX_DRIVE: {
        float y = x * (1.0f / 32768.0f) * o->fg;
        x = y / (1.0f + brk_absf(y)) * 32768.0f * (1.0f + 0.15f * o->fg / 25.0f);
        break;
    }
    case SLX_RING:
        x = x * (1.0f - o->fq) + x * brk_sin_turns(o->fph) * o->fq;
        o->fph += o->fstep;
        if (o->fph >= 1.0f)
            o->fph -= 1.0f;
        break;
    default:
        break;
    }
    return x * o->lvl;
}

BRK_COLD float brk_key_decay_ms(uint32_t d)
{
    return d ? 25.0f * brk_exp2f_c((float)((d > 15u ? 15u : d) - 1u) * 0.45f) : 0.0f;
}
/* (16 Dec 2026: "28-57 ms de silence 16 ms après le nouveau loop" in about 3 % of the gapless break changes: the
 * generator's FILL, CHAOS, SHRED, BRK SEQ's PICK, SEQ's break lane, a key or a roll calling a slice of the new break's
 * second bar on the loop's first steps, while the app still writes that bar over the old one, a frame's worth at a time
 * after the swap (glide_poll; brk_guard silent meanwhile). It can't be written sooner: the old break's second bar plays
 * there until the swap, and pcm_a has no room for both) a voice about to start where its first samples are not written
 * yet (b->wr) takes the same place a bar earlier, written (the second bar's place times the first bar's length over
 * the second's: the same 16th of the bar), on time, instead of silence; once written, every start is the one asked.
 * Its twin not written either (or a break of other than two bars): as it was. Returns how far the place moved (key_begin
 * moves its window the same), 0: as asked */
BRK_COLD static float rdy_twin(const brk_break_t *b, int32_t *ps, float *pat, int rev)
{
    int32_t s = *ps, j = 0;
    float h, m, q, e, x, d, rdy = (float)((uint32_t)b->wr << BRK_WR_SH);
    if (!b->wr || b->bars != 2u || s < 0 || (uint32_t)s >= b->nslices)
        return 0.0f;
    h = (float)(b->split ? b->slice[b->split] : b->len / 2u);   /* (the first bar: the app's gl.mid) */
    m = (float)b->len - h;
    q = *pat >= 0.0f ? *pat : (float)b->slice[s];
    if (q < h || m < 1.0f || q >= (float)b->len || (float)b->slice[s] < h)
        return 0.0f;                     /* (the first bar: written before the swap; a slice across the bars' seam, its
                                          * slices on the hits: as asked, pcm_twin reads its second bar's part) */
    e = rev ? (*pat >= 0.0f ? *pat : (float)b->slice[s + 1] - 1.0f) : q + (float)(b->slice[s + 1] - b->slice[s]);
    if (e + 2.0f < rdy)
        return 0.0f;                     /* (written: as asked) */
    x = (q - h) * h / m;
    while ((uint32_t)j + 1u < b->nslices && (float)b->slice[j + 1] <= x + 1.0f)
        j++;
    while (j > 0 && (float)b->slice[j] >= h)
        j--;
    if ((float)b->slice[j] >= x - 1.0f)  /* (on a slice's start, the even grid's rounding: that start exactly) */
        x = (float)b->slice[j];
    if (*pat < 0.0f && x == (float)b->slice[j])
        e = rev ? (float)b->slice[j + 1] - 1.0f : x;   /* (its slice from its start, or its end backwards) */
    else {
        if (*pat < 0.0f && rev)          /* (backwards from the slice's end: the twin of that end) */
            x += (float)(b->slice[s + 1] - b->slice[s]) * h / m - 1.0f;
        e = x;
    }
    if (e >= rdy || e < (float)p_glo || x >= h)
        return 0.0f;                     /* (its twin not written either: as it was) */
    d = x - (*pat >= 0.0f ? *pat : rev ? (float)b->slice[s + 1] - 1.0f : q);
    *ps = j;
    if (*pat >= 0.0f || x != (float)b->slice[j])
        *pat = x;
    return d;
}
/* a voice of the pair pv (pc: the one playing) starts slice s; the other fades out. Returns how far rdy_twin moved it */
static volatile uint32_t rg_km[2];       /* (BREAK MIX's ON KICK: the steps whose slices take its gains, a bit a step of
                                          * the pattern's 64; all of them but in ON KICK: brk_role_onkick) */
static volatile uint8_t rg_bb;           /* (6 Dec 2026, FLEXOR: "les active snare soient juste effectifs sur le step 5 et
                                          * 13": ON 5+13, the snares' gain on the slices begun on the break's own steps
                                          * 5 and 13 of a bar alone (BRK SEQ's steps: its 16ths at HALF), the kick's and
                                          * the hat's on every one) */
BRK_COLD static float voice_start_in(voice_t *pv, int *pc, const brk_break_t *b, int32_t s, int rev, float at, float gain)
{
    voice_t *o = &pv[*pc], *n;
    int32_t asked = s;                   /* (the generator's repeats go on from the slice asked, not its twin: the
                                          * pattern after the glide as without it) */
    float tw = b->wr ? rdy_twin(b, &s, &at, rev) : 0.0f;   /* (16 Dec 2026: its second bar still being written: its
                                          * twin, written) */
    if (pv[*pc ^ 1].active && pv[*pc ^ 1].amp > o->amp)
        n = o;                           /* (a start within the last one's fade-in, a roll's repeat a sample before the
                                          * step a tap ends on: the voice just begun gives way, the louder one keeps its
                                          * fade out, never cut to nothing) */
    else {
        if (o->active) {                 /* the old voice fades out */
            o->amp_to = 0.0f;
            o->amp_step = o->amp / FADE_OUT;
        }
        *pc ^= 1;
        n = &pv[*pc];
    }
    n->slice = s;
    n->lo = (float)b->slice[s];
    /* playing, a slice runs on into the next until the next trigger; stopped (free play) it stops at its end */
    n->hi = (float)(p_playing ? b->len : b->slice[s + 1]);
    n->dir = rev ? -1.0f : 1.0f;
    if (rev) {                           /* backwards: from the slice's end to its start */
        n->hi = (float)b->slice[s + 1];
        n->pos = at >= 0.0f ? at : n->hi - 1.0f;
    } else
        n->pos = at >= 0.0f ? at : n->lo;
    n->amp = 0.0f;
    n->amp_to = gain;
    n->amp_step = gain / FADE_IN;
    n->env = n->env_k = 1.0f;
    n->loop = 0;
    n->wrap = (uint8_t)p_playing;        /* (6 Dec 2026, FLEXOR: "des micro coupures ... chaos, break seq, vary": backwards
                                          * too it runs on, back through the slices before, until the next trigger; it
                                          * stopped at its slice's start, quiet until the next hit: a held BRK SEQ step,
                                          * a pitched-up or CHAOS-reversed hit) */
    n->g_pos[0] = n->g_pos[1] = n->pos;  /* the grains start on the hit (the second at full: the attack whole) */
    n->g_age = 0.0f;
    n->gate_left = -1.0f;
    voice_fx(n, b, s);
    {                                    /* (ON KICK: begun on a step with a kick, or not ON KICK) */
        uint32_t ps = (steps_total - pat_org) & 63u;
        n->kk = (uint8_t)(rg_km[ps >> 5] >> (ps & 31u) & 1u);
        if (rg_bb) {                     /* (ON 5+13: the break's 16th in its bar) */
            ps = bpos() & 15u;
            n->kk = (uint8_t)(ps == 4u || ps == 12u);
        }
    }
    n->active = 1;
    if (pv == v) {
        last_slice = asked;
        hs_new = (uint8_t)(0x80u | (s < (int32_t)BRK_MAX_SLICES && (uint32_t)s < b->nslices ? b->roles[s] & 0x7Fu : 0u));
    }
    return tw;
}
/* (16 Dec 2026) the glide's swap with no slice begun on its step (a REST, a key looping, BRK SEQ's step held, a roll
 * caught from what sounds, HALF's voice): the voice carried over runs on in the old break's second bar, which the new
 * one's is being written over (read a bar earlier meanwhile, pcm_twin, then the new bar: a jump); a voice on the new
 * break takes over (as a hit's fade), its settings as they were: a loop (a key's, FREEZE's) its window's twin a bar
 * earlier; a voice running on round the loop, either way (po: where it was in the old loop, 0..1), where a dry run on the new break would be, its twin while not written (one whose place fell past the new break's
 * ends swap_keep has put there already). A twin in the first bar's last slice loops that bar (round to its start where
 * the second bar's end would: never into the second bar's start, not written yet) */
BRK_COLD static void carry_twin(const brk_break_t *b, float po)
{
    voice_t *c = &v[cur], *t = &v[cur ^ 1];
    int32_t s = 0;
    float at, d, len = (float)b->len;
    if (!c->active || c->amp_to <= 0.0f || (c->gate_left >= 0.0f && c->gate_left < 1.0f) || !b->nslices)
        return;
    if (t->active)
        return;                          /* (the other still sounding: read a bar earlier meanwhile, pcm_twin) */
    at = c->pos;                         /* (where it reads is written: on as it is) */
    while ((uint32_t)s + 1u < b->nslices && (float)b->slice[s + 1] <= at)
        s++;
    d = rdy_twin(b, &s, &at, c->dir < 0.0f);
    if (d == 0.0f)
        return;
    *t = *c;
    if (c->loop) {                       /* (a loop, a key's or FREEZE's: its window a bar earlier) */
        t->lo += d;
        t->hi += d;
        if (t->lo < 0.0f)
            t->lo = 0.0f;
    } else {                             /* (as far into the new loop as it was into the old, as a dry run would be;
                                          * there still being written: its twin) */
        at = po * len;
        while (at >= len)
            at -= len;
        if (at < 0.0f)
            at = 0.0f;
        s = 0;
        while ((uint32_t)s + 1u < b->nslices && (float)b->slice[s + 1] <= at)
            s++;
        d = rdy_twin(b, &s, &at, t->dir < 0.0f);
        t->lo = (float)b->slice[s];
        t->hi = t->wrap && t->dir > 0.0f ? len : (float)b->slice[s + 1];
        if (d != 0.0f && t->dir > 0.0f && (uint32_t)s + 1u < b->nslices &&
            (float)b->slice[s + 1] >= (b->split ? (float)b->slice[b->split] : (float)(b->len / 2u))) {
            t->lo = 0.0f;                /* (the first bar's last slice: round that bar, its end the loop's) */
            t->hi = (float)b->slice[s + 1];
            t->loop = 1u;
        }
    }
    t->slice = s;
    t->pos = t->g_pos[0] = t->g_pos[1] = at;
    t->g_age = 0.0f;
    t->active = 1u;
    t->amp = 0.0f;
    t->amp_step = t->amp_to / FADE_IN;
    c->amp_to = 0.0f;
    c->amp_step = c->amp / FADE_OUT;
    cur ^= 1;
    if (roll_slice >= 0) {               /* (a roll caught from it on this step: from there) */
        roll_slice = s;
        roll_pos = at;
    }
}
static void voice_start(const brk_break_t *b, int32_t s, int rev, float at, float gain)
{
    (void)voice_start_in(v, &cur, b, s, rev, at, gain);
}

static uint8_t frz_set;                  /* (0.9.27: FREEZE holds a slice: only then does it own the voice. Pressed with no
                                          * voice sounding (stopped, a gap), latched, it held nothing and kept the break
                                          * quiet for good: now the next slice played is the one frozen) */
static void freeze_voice(const brk_break_t *b, voice_t *c);
BRK_COLD static void trigger(const brk_break_t *b, int32_t s, int rev)
{
    if (!b || s < 0 || (uint32_t)s >= b->nslices)
        return;
    voice_start(b, s, rev, -1.0f, 1.0f);
    if (p_gate < 0.999f)                 /* the gate: this much of the slice, then a short fade */
        v[cur].gate_left = p_gate * (float)(b->slice[s + 1] - b->slice[s]);
    if ((pads_now >> PAD_FREEZE & 1u) && !frz_set)
        freeze_voice(b, &v[cur]);        /* (FREEZE on, nothing held yet: this slice) */
}

static brk_keyset_t keyset_of(int32_t s)
{
    keyword_t u;
    u.w = (s >= 0 && (uint32_t)s < BRK_KEYS) ? p_keys[s] : 0x00000003u;   /* (the defaults: one slice, LOOP) */
    if (u.k.len >= BRK_KEY_LENS)
        u.k.len = 3u;
    if (u.k.mode >= BRK_KEY_MODES)
        u.k.mode = KEY_LOOP;
    return u.k;
}

/* key s's settings as they are now: its length in 16ths */
BRK_COLD static void key_refresh(lane_t *k, const brk_break_t *b, int32_t s)
{
    k->set = keyset_of(s);
    k->steps = BRK_KEY_SLICES[k->set.len] * (float)(b->bars * BRK_STEPS_PER_BAR) / (float)b->nslices;
}

/* a repeat of key s's loop: its window from the start, forwards or backwards (the mode, the REVERSE pad) */
BRK_COLD static void key_begin(lane_t *k, const brk_break_t *b, int32_t s)
{
    float ns = (float)b->len / (float)(b->bars * BRK_STEPS_PER_BAR);         /* a 16th in the break's samples */
    float hi, tw;
    int rev;
    voice_t *n;
    if (s < 0 || (uint32_t)s >= b->nslices)
        return;
    key_refresh(k, b, s);
    k->lo = (float)b->slice[s];         /* (0.9.50: from the slice's start; START gone for DECAY) */
    k->w = k->steps * ns;
    if (k->w < 32.0f)
        k->w = 32.0f;
    rev = k->set.mode == KEY_REVERSE || (k->set.mode == KEY_PINGPONG && (k->n & 1u));
    rev ^= (int)((pads_now >> PAD_REVERSE) & 1u);
    hi = k->lo + k->w > (float)b->len ? (float)b->len : k->lo + k->w;
    tw = voice_start_in(k->pv, k->pc, b, s, rev, rev ? hi - 1.0f : k->lo, 1.0f);
    if (tw != 0.0f) {                    /* (16 Dec 2026: its twin a bar earlier: the window with it) */
        k->lo = k->lo + tw > 0.0f ? k->lo + tw : 0.0f;
        hi += tw;
    }
    n = &k->pv[*k->pc];
    n->lo = k->lo;
    if (k->set.start >> 4)              /* (0.9.50, FLEXOR: DECAY, each repeat from full to -40 dB in its time) */
        n->env_k = brk_exp2f_c(-6.644f / (brk_key_decay_ms(k->set.start >> 4) * 0.001f * (float)BRK_SR));
    if (rev) {                           /* backwards: round the window until the next repeat */
        n->hi = hi;
        n->loop = (uint8_t)(k->set.mode != KEY_ONESHOT);
        n->wrap = 0u;
    } else if (k->set.mode == KEY_ONESHOT) {   /* once through the window, then quiet */
        n->hi = hi;
        n->wrap = 0u;
    } else {                             /* forwards it runs on (round the break's end) until the next repeat */
        n->hi = (float)b->len;
        n->wrap = 1u;
    }
    k->pitch = (float)k->set.pitch;
}

/* the key let go (or tapped): playing, lane 0's sound runs on into the loop; stopped (and the layer always), it ends
 * with its window */
static void key_let_go(lane_t *k, const brk_break_t *b)
{
    voice_t *c = &k->pv[*k->pc];
    int run = p_playing && k == K0;
    k->slice = -1;
    if (!c->active)
        return;
    c->loop = 0u;
    if (c->dir > 0.0f) {
        c->hi = run ? (float)b->len : (k->lo + k->w > (float)b->len ? (float)b->len : k->lo + k->w);
        c->wrap = (uint8_t)run;
    }
}

static int half_of(const brk_break_t *b, int32_t s) { return b->split && (uint32_t)s >= b->split; }

/* the lane a key pressed goes to: the layer when lane 0 has a key of the other half (or the layer one of this
 * half), else lane 0 */
static lane_t *lane_for(const brk_break_t *b, int32_t s)
{
    int32_t a = K0->slice >= 0 ? K0->slice : K0->pending, l = K1->slice >= 0 ? K1->slice : K1->pending;
    if (!b->split)
        return K0;
    if (l >= 0 && half_of(b, l) == half_of(b, s))
        return K1;
    return a >= 0 && half_of(b, a) != half_of(b, s) ? K1 : K0;
}

/* (8 Dec 2026) the split's DISPO: a slice of the half the 16th doesn't want, the other half's at the same place */
static int32_t sp_map(const brk_break_t *b, int32_t s)
{
    uint32_t na = b->split, nb, t;
    if (!p_spon || !na || s < 0 || (uint32_t)s >= b->nslices || na >= b->nslices)
        return s;
    nb = b->nslices - na;
    t = p_spm >> ((uint32_t)step & 31u) & 1u;
    if (t == ((uint32_t)s >= na))
        return s;
    return t ? (int32_t)(na + (uint32_t)s * nb / na) : (int32_t)(((uint32_t)s - na) * na / nb);
}
/* the slice the loop itself plays at step i, or -1 (no slice starts there) */
static int32_t follow_slice(const brk_break_t *b, uint32_t i)
{
    uint32_t steps = b->bars * BRK_STEPS_PER_BAR, p = i % steps;
    int32_t f = (int32_t)(p * b->nslices / steps);
    int32_t prev = p ? (int32_t)((p - 1u) * b->nslices / steps) : -1;
    return f != prev ? f : -1;
}

/* LOAF BREAKER (0.9.75): CHAOS, HOME's fourth part (brk.h brk_chaos) */
static uint32_t p_chaos, p_chaos2;
static uint32_t ch_hash(uint32_t a)       /* (a step's dice: the same seed and step, the same numbers) */
{
    a ^= a >> 16;
    a *= 0x7FEB352Du;
    a ^= a >> 15;
    a *= 0x846CA68Bu;
    a ^= a >> 16;
    return a;
}
static int ch_where(uint32_t st, uint32_t n, uint32_t lp)   /* (0.9.95: CHAOS+'s WHERE: this step of loop lp) */
{
    uint32_t w = p_chaos2 >> 5 & 3u;
    return !w || (w == 1u && st % BRK_STEPS_PER_BAR >= BRK_STEPS_PER_BAR - 4u) || (w == 2u && st >= n / 2u) ||
           (w == 3u && (lp & 1u));
}
static uint32_t ch_mathq(uint32_t st, uint32_t n, uint32_t lp)   /* MATH: the step the loop takes its slice from */
{
    uint32_t m = p_chaos >> 8 & 0xFFu;
    if (m < 2u || m >= BRK_STEPS_PER_BAR || !ch_where(st, n, lp))
        return st;
    return st - st % BRK_STEPS_PER_BAR + (p_chaos2 >> 9 & 1u ? (lp * n + st) % m : st % BRK_STEPS_PER_BAR % m);
}
static uint32_t ch_role(const brk_break_t *b, int32_t s)   /* the slice's one role (kick first), or 4: none */
{
    uint32_t r = s >= 0 && (uint32_t)s < b->nslices && (uint32_t)s < BRK_MAX_SLICES ? b->roles[s] : 0u, k;
    for (k = 0; k < 4u; k++)
        if (r >> k & 1u)
            return k;
    return 4u;
}
static int32_t ch_swap(const brk_break_t *b, int32_t s, uint32_t role, uint32_t h)   /* another slice of the role */
{
    uint32_t i, n = 0u, pick;
    for (i = 0; i < b->nslices && i < BRK_MAX_SLICES; i++)
        if ((int32_t)i != s && b->roles[i] >> role & 1u)
            n++;
    if (!n)
        return s;
    pick = h % n;
    for (i = 0; i < b->nslices && i < BRK_MAX_SLICES; i++)
        if ((int32_t)i != s && b->roles[i] >> role & 1u && !pick--)
            return (int32_t)i;
    return s;
}

/* CHAOS on one hit (on_step's and brk_chaos_peek's): s and rev in and out; ratch the step's ratchet in and out, dp
 * its pitch a repeat, pitch and cut out */
BRK_COLD static void ch_apply(const brk_break_t *b, uint32_t st, uint32_t n, uint32_t lp, int32_t *s, int *rev, uint32_t *ratch,
                     float *dp, float *pitch, int *cut)
{
    static const int8_t CPITCH[4] = {-12, -7, 7, 12};
    uint32_t amt = p_chaos & 0xFFu, rolls = p_chaos >> 16 & 0xFFu, seed = p_chaos >> 24, ev = p_chaos2 & 7u,
             tg = p_chaos2 >> 3 & 3u, col = p_chaos2 >> 7 & 3u, h, h2, r;
    if (!(amt || rolls) || !ch_where(st, n, lp))
        return;
    if (ev)
        seed += lp >> (ev > 4u ? 3u : ev - 1u);   /* (EVOLVE: another seed every 1, 2, 4, 8 loops) */
    h = ch_hash(seed * 0x9E3779B9u + st * 0x85EBCA6Bu + 0x1234567u);
    r = ch_role(b, *s);
    if (tg && !(tg == 1u ? r != BRK_ROLE_KICK : tg == 2u ? r == BRK_ROLE_SNARE || r == BRK_ROLE_PERC : r == BRK_ROLE_HAT))
        return;                          /* (TARGET: not this hit) */
    if (r < 4u && (h & 0xFFFFu) * 125u < amt * 65536u) {   /* (up to 80 % of the hits) */
        *s = ch_swap(b, *s, r, h >> 16);
        r = ch_role(b, *s);
    }
    h = ch_hash(h);                      /* (fresh dice for the rest) */
    if (amt > 50u && (h & 0xFFu) * 100u < (amt - 50u) * 230u)
        *rev ^= 1;                       /* (from 50: up to 45 % of the hits backwards) */
    if (*ratch <= 1u && rolls) {
        uint32_t d = h >> 24, big = rolls > 50u && (h >> 8 & 0xFFu) * 100u < (rolls - 50u) * 300u;
        if ((r == BRK_ROLE_SNARE || r == BRK_ROLE_PERC) && d * 100u < rolls * 115u)
            *ratch = big ? (h >> 16 & 1u ? 6u : 4u) : 3u;   /* (a snare in three: up to 45 %; past 50, in 4 or 6) */
        else if (r == BRK_ROLE_HAT && d * 100u < rolls * 77u)
            *ratch = big ? 4u : 2u;      /* (a hat in two: up to 30 %; past 50, in 4) */
        if (big && *ratch > 3u)
            *dp = h >> 17 & 1u ? 1.0f : -1.0f;   /* (0.9.95: the big rolls climb or fall, a semitone a repeat) */
    }
    h2 = ch_hash(h ^ 0x5BD1E995u);
    if (col && (h2 & 0xFFu) * 100u < amt * 90u) {   /* (COLOR: up to 35 % of the hits) */
        uint32_t c = col == 3u ? 1u + (h2 >> 10 & 1u) : col;
        if (c == 1u)
            *pitch += (float)CPITCH[h2 >> 8 & 3u];
        else
            *cut = 1;
    }
}

/* the generator (PRD A-10): f is the loop's own slice at this step */
static int32_t generate(const brk_break_t *b, int32_t f)
{
    brk_gen_t g = p_gen;
    float cx = g.complexity;
    uint32_t in_bar = (uint32_t)step % BRK_STEPS_PER_BAR;
    if (g.phrase_bars && bar % g.phrase_bars == g.phrase_bars - 1u)
        cx += g.fill * (1.0f - cx);      /* the phrase's last bar breaks the rules */
    if (cx <= 0.0f)
        return f;                        /* straight: the loop as it is */
    if ((in_bar == 0u || in_bar == 8u || in_bar == 4u || in_bar == 12u) && brk_randf(&rng) < g.anchor)
        return f;                        /* kick on 1 and 3, snare on 2 and 4 */
    if (brk_randf(&rng) >= cx)
        return f;
    if (last_slice >= 0 && brk_randf(&rng) < g.roll) {   /* a repeat, or the slice next door */
        float r = brk_randf(&rng);
        int32_t s = r < 0.5f ? last_slice : last_slice + (r < 0.75f ? -1 : 1);
        return s < 0 ? 0 : (uint32_t)s >= b->nslices ? (int32_t)b->nslices - 1 : s;
    }
    return (int32_t)(brk_rand(&rng) % b->nslices);
}

static float pf_arg = 0.0f, pf_val = 1.0f;   /* (brk_render's pitch: its exponent and brk_exp2f of it, 1 at 0) */
static int suppressed(void)              /* pads that own the voice: the sequencer counts on but stays quiet */
{
    uint32_t ts = p_vinyl ? 1u << PAD_TAPESTOP : 0u;   /* (the vinyl on the drums alone: the break plays on) */
    uint32_t fz = frz_set ? 1u << PAD_FREEZE : 0u;
    uint32_t hf = 1u << PAD_HALF;        /* (7 Dec 2026, FLEXOR: "le half speed sur la touche noire ne fonctionne pas
                                          * correctement": the steps went on starting a slice each 16th, each played
                                          * slowed for its 16th alone, the break never slower; held, the break crawls on
                                          * from where it is at half speed, the sequencer quiet, back on its grid let go) */
    if (roll_arm || roll_hold)
        return (pads_now & (fz | ts | hf)) != 0u;
    if (roll_tap && roll_slice >= 0)     /* (a tap's roll: its one step) */
        return 1;
    return (pads_now & (1u << PAD_ROLL8 | 1u << PAD_ROLL16 | 1u << PAD_ROLL32 | fz | ts | hf)) != 0u;
}
static void freeze_voice(const brk_break_t *b, voice_t *c)   /* (part of) the slice c plays, looping */
{
    c->lo = (float)b->slice[c->slice];
    c->hi = c->lo + (float)((b->slice[c->slice + 1] - b->slice[c->slice]) >> (p_ps.frz_len & 3u));
    c->loop = 1;
    c->gate_left = -1.0f;                /* (held: no gate) */
    frz_set = 1u;
}

BRK_COLD static void roll_begin(const brk_break_t *b)   /* the roll repeats the slice sounding, from its start */
{
    const voice_t *c = &v[cur];
    roll_arm = 0u;
    if (!c->active || c->slice < 0)
        return;
    roll_slice = c->slice;
    roll_pos = c->dir > 0.0f ? (float)b->slice[c->slice] : (float)b->slice[c->slice + 1] - 1.0f;
    v[cur].gate_left = -1.0f;            /* (the roll owns its voice: no GATE or CUT on its first hit) */
    bc_tape = 1.0f, bc_tdec = 0.0f;      /* (nor a tape stop: the steps it holds would have ended it) */
    roll_left = roll_len;                /* this hit has just started: the next one a roll's length on */
    roll_n = 0u;
    roll_gain = (float)(p_ps.roll_level ? p_ps.roll_level : 100u) * 0.01f;   /* the repeats begin at the level */
    if (roll_gain > 1.0f)
        roll_gain = 1.0f;
}

/* a key pressed while playing, at its snap point: its loop starts here (released already: one hit) */
BRK_COLD static void key_snapped(lane_t *k, const brk_break_t *b)
{
    int32_t s = k->pending;
    k->pending = BRK_NO_SLICE;
    k->pending_wait = -1.0f;
    k->n = 0u;
    key_begin(k, b, s);
    k->left = k->steps * step_len() * (p_bhalf ? 2.0f : p_bdbl ? 0.5f : 1.0f);
    if ((held_mask >> s) & 1u)
        k->slice = s;
    else
        key_let_go(k, b);                /* a tap: one hit */
}

/* a key pressed while playing: where it begins (brk_snap). Whole steps wait for that step (the swing's); less than a
 * step counts samples, straight. now_len: the step playing's length */
static void key_snap(lane_t *k, const brk_break_t *b, int32_t s)
{
    float sps = (float)(b->bars * BRK_STEPS_PER_BAR) / (float)b->nslices, snap = p_snap * sps * (p_bhalf ? 2.0f : p_bdbl ? 0.5f : 1.0f),
          pos, target, gw;               /* (the break at half the tempo: its grid twice as wide, in 16ths) */
    uint32_t base = 0u, w;
    k->pending = s;
    k->pending_wait = -1.0f;
    if (!steps_total || !step_in_len) {  /* not begun yet: the first step */
        k->pending_at = steps_total;
        return;
    }
    gw = snap * (float)b->nslices;       /* (16 Dec 2026) the grid comes round every gw 16ths (SNAP x the break's 16ths:
                                          * a whole number): counted from the last time it did, not from PLAY. As a
                                          * float the count kept a 32nd of a 16th past 2^18 16ths (4.7 h at 230 BPM):
                                          * a key in a 16th's last 3 % began a 16th late, a half grid's start was off */
    w = (uint32_t)(gw + 0.5f);
    if (w && brk_absf(gw - (float)w) < 0.001f)
        base = (steps_total - 1u) / w * w;
    pos = (float)(p_bdbl ? 2u * step_in_len : step_in_len);   /* (DOUBLE: step_in_len half the 16th) */
    pos = (float)(steps_total - 1u - base) + (pos - to_next) / pos;   /* in 16ths, from base */
    if (snap <= 0.0f) {                  /* OFF: now */
        k->pending_wait = 0.0f;
        return;
    }
    target = snap * (float)((uint32_t)(pos / snap) + 1u);    /* the next grid point after now */
    if (snap >= 0.999f && target - (float)(uint32_t)(target + 0.001f) < 0.002f)
        k->pending_at = base + (uint32_t)(target + 0.5f);   /* a whole step: on_step begins it */
    else
        k->pending_wait = (target - pos) * step_len();
}

/* a key down on lane k: playing, at its snap point; stopped (free play), now, looping while held */
BRK_COLD static void key_press(lane_t *k, const brk_break_t *b, int32_t s, int playing, float sl)
{
    if (playing)
        key_snap(k, b, s);
    else {
        k->n = 0u;
        key_begin(k, b, s);
        k->left = k->steps * sl;
        k->slice = s;
    }
}

/* ---- BRKCORE (29 Nov 2026): the schemes and moves, a byte a 16th: kind bits 0-2 (0 a hold: the hit before rings on,
 * 1 K, 2 S, 3 H, 4 G (the last snare: a ghost), 5 the loop's own 16th, 6 silence, 7 a tape stop to the next hit), code
 * bits 3-6 (1..9 a ROLL BRK_SROLL_*, 10 a 1/32 roll rising, 11 a rush (faster and higher each hit), 12 a 1/32 roll
 * diving, 13 an octave down, 14 up, 15 cut short), bit 7 reversed; a segment its length then its 16ths
 * (BC_SEG, made by the session's gen.py from the BREAKCORE LAB's renders) */
static const uint8_t BC_SEG[595] = {
    0x10, 0x01, 0x00, 0x03, 0x01, 0x02, 0x00, 0x03, 0x04, 0x00, 0x01, 0x03, 0x01, 0x02, 0x00, 0x04,
    0x03, 0x10, 0x01, 0x00, 0x03, 0x01, 0x02, 0x00, 0x04, 0x02, 0x00, 0x01, 0x02, 0x00, 0x02, 0x04,
    0x02, 0x02, 0x10, 0x01, 0x00, 0x03, 0x01, 0x02, 0x00, 0x04, 0x02, 0x00, 0x01, 0x02, 0x00, 0x02,
    0x04, 0x82, 0x42, 0x10, 0x01, 0x00, 0x03, 0x01, 0x02, 0x00, 0x03, 0x04, 0x00, 0x01, 0x03, 0x01,
    0x5A, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00, 0x02, 0x00, 0x01, 0x02, 0x00, 0x42, 0x00, 0x00, 0x01,
    0x00, 0x02, 0x00, 0x42, 0x00, 0x10, 0x01, 0x00, 0x03, 0x01, 0x82, 0x00, 0x03, 0x04, 0x00, 0x01,
    0x03, 0x01, 0x82, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00, 0x03, 0x01, 0x02, 0x00, 0x03, 0x84, 0x00,
    0x01, 0x03, 0x01, 0x02, 0x00, 0x04, 0x03, 0x10, 0x01, 0x00, 0x03, 0x01, 0x02, 0x00, 0x03, 0x04,
    0x00, 0x01, 0x82, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x69, 0x00, 0x00, 0x00, 0x6A, 0x00, 0x00,
    0x00, 0x69, 0x00, 0x69, 0x00, 0x6A, 0x00, 0x00, 0x00, 0x10, 0x41, 0x43, 0x42, 0x43, 0x41, 0x41,
    0x42, 0x43, 0x41, 0x43, 0x42, 0x44, 0x41, 0x42, 0x42, 0x42, 0x10, 0x02, 0x00, 0x00, 0x00, 0x02,
    0x00, 0x02, 0x00, 0x02, 0x02, 0x02, 0x02, 0x42, 0x42, 0x4A, 0x72, 0x10, 0x05, 0x7D, 0x05, 0x7D,
    0x05, 0x7D, 0x85, 0x7D, 0x05, 0x7D, 0x05, 0x7D, 0x05, 0x7D, 0x85, 0x7D, 0x10, 0x05, 0x7D, 0x05,
    0x7D, 0x85, 0x00, 0x05, 0x7D, 0x05, 0x7D, 0x05, 0x7D, 0x02, 0x7A, 0x82, 0x7A, 0x10, 0x05, 0x7D,
    0x05, 0x7D, 0x05, 0x7D, 0x05, 0x7D, 0x42, 0x00, 0x42, 0x00, 0x4A, 0x00, 0x5A, 0x00, 0x10, 0x05,
    0x00, 0x05, 0x05, 0x00, 0x05, 0x05, 0x00, 0x05, 0x00, 0x05, 0x05, 0x00, 0x05, 0x05, 0x00, 0x10,
    0x05, 0x05, 0x00, 0x05, 0x00, 0x00, 0x05, 0x05, 0x00, 0x05, 0x05, 0x00, 0x05, 0x00, 0x05, 0x05,
    0x10, 0x05, 0x00, 0x05, 0x00, 0x05, 0x00, 0x05, 0x05, 0x05, 0x00, 0x05, 0x00, 0x42, 0x00, 0x5D,
    0x00, 0x10, 0x05, 0x05, 0x05, 0x05, 0x85, 0x85, 0x85, 0x85, 0x05, 0x05, 0x05, 0x05, 0x85, 0x85,
    0x85, 0x85, 0x10, 0x05, 0x85, 0x05, 0x85, 0x05, 0x85, 0x05, 0x85, 0x85, 0x85, 0x05, 0x05, 0x85,
    0x85, 0x05, 0x05, 0x10, 0x85, 0x85, 0x85, 0x85, 0x85, 0x85, 0x85, 0x85, 0x05, 0x05, 0x05, 0x05,
    0xC2, 0x00, 0xCA, 0x00, 0x10, 0x7D, 0x7D, 0x00, 0x7D, 0x7D, 0x00, 0x7D, 0x00, 0x7D, 0x7D, 0x00,
    0x7D, 0x7D, 0x00, 0x7D, 0x00, 0x10, 0x7D, 0x00, 0x7D, 0x7D, 0x00, 0x7D, 0x00, 0x7D, 0x7D, 0x00,
    0x7D, 0x00, 0x7D, 0x7D, 0x7D, 0x7D, 0x10, 0x7D, 0x7D, 0x00, 0x7D, 0x7D, 0x00, 0x7D, 0x00, 0x7A,
    0x7A, 0x7A, 0x7A, 0x4A, 0x00, 0x00, 0x00, 0x10, 0x45, 0x05, 0x45, 0x05, 0x45, 0x05, 0x45, 0x05,
    0x45, 0x05, 0x45, 0x05, 0x45, 0x05, 0x45, 0x05, 0x10, 0x05, 0x05, 0x45, 0x05, 0x05, 0x05, 0x45,
    0x05, 0x05, 0x05, 0x45, 0x05, 0x45, 0x45, 0x4D, 0x05, 0x10, 0x45, 0x45, 0x45, 0x45, 0x4D, 0x4D,
    0x4D, 0x4D, 0x45, 0x45, 0x45, 0x45, 0x4A, 0x00, 0x52, 0x00, 0x10, 0x05, 0x75, 0x05, 0x05, 0x6D,
    0x05, 0x75, 0x05, 0x05, 0x75, 0x05, 0x05, 0x6D, 0x6D, 0x75, 0x05, 0x10, 0x75, 0x05, 0x05, 0x75,
    0x05, 0x6D, 0x05, 0x05, 0x75, 0x75, 0x05, 0x6D, 0x05, 0x75, 0x6D, 0x05, 0x10, 0x05, 0x75, 0x75,
    0x05, 0x6D, 0x6D, 0x05, 0x75, 0x05, 0x75, 0x75, 0x75, 0x62, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00,
    0x05, 0x01, 0x05, 0x01, 0x05, 0x00, 0x01, 0x01, 0x05, 0x00, 0x05, 0x01, 0x05, 0x05, 0x10, 0x01,
    0x05, 0x01, 0x00, 0x05, 0x01, 0x05, 0x01, 0x01, 0x00, 0x05, 0x01, 0x05, 0x01, 0x01, 0x05, 0x10,
    0x01, 0x01, 0x05, 0x01, 0x01, 0x05, 0x01, 0x01, 0x41, 0x00, 0x41, 0x00, 0x49, 0x00, 0x5A, 0x00,
    0x10, 0x05, 0x05, 0x02, 0x05, 0x05, 0x02, 0x05, 0x02, 0x05, 0x05, 0x02, 0x05, 0x02, 0x42, 0x02,
    0x4A, 0x10, 0x05, 0x02, 0x05, 0x02, 0x02, 0x05, 0x02, 0x05, 0x05, 0x02, 0x02, 0x05, 0x02, 0x02,
    0x02, 0x02, 0x10, 0x05, 0x02, 0x02, 0x05, 0x02, 0x02, 0x05, 0x02, 0x42, 0x00, 0x42, 0x00, 0x4A,
    0x00, 0x5A, 0x72,
};
static const uint16_t BC_SCH[BRK_BC_SCHEMES][4] = {   /* (each its four bars, by place in BC_SEG) */
    {0, 17, 0, 34},   /* AMEN CUT */
    {0, 17, 0, 51},   /* RUSH */
    {0, 0, 0, 68},   /* ODD 5/8 */
    {85, 102, 85, 119},   /* REVERSE */
    {0, 136, 153, 0},   /* HALF DOUBLE */
    {0, 170, 0, 17},   /* STUTTER */
    {187, 204, 187, 221},   /* HARD CUT */
    {238, 255, 238, 272},   /* SKIPPY */
    {289, 306, 289, 323},   /* FLIP */
    {340, 357, 340, 374},   /* STABS */
    {391, 408, 391, 425},   /* DOUBLE */
    {442, 459, 442, 476},   /* PITCH JUMP */
    {493, 510, 493, 527},   /* KICK PUSH */
    {544, 561, 544, 578},   /* SNARE SPRAY */
};
static const uint8_t BC_MOVE[72] = {
    0x04, 0x5A, 0x00, 0x00, 0x00, 0x08, 0x4B, 0x00, 0x4A, 0x00, 0x4B, 0x00, 0x52, 0x00, 0x04, 0x82,
    0x00, 0x00, 0x00, 0x08, 0x07, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x41, 0x00, 0x00,
    0x00, 0x52, 0x00, 0x00, 0x00, 0x10, 0x01, 0x00, 0x02, 0x00, 0x01, 0x02, 0x00, 0x01, 0x00, 0x02,
    0x00, 0x01, 0x02, 0x00, 0x42, 0x02, 0x08, 0x62, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08,
    0x7D, 0x7D, 0x7D, 0x7D, 0x7D, 0x7D, 0x7D, 0x7D,
};
static const uint8_t BC_MOFF[BRK_BC_MOVES] = {0, 5, 14, 19, 28, 37, 54, 63};

static volatile uint32_t p_bc, p_bc_fire;
static uint32_t bc_seen, bc_from = 0xFFFFFFFFu;   /* (the move playing: its first 16th) */
static uint8_t bc_mv;

static float sr_dp, sr_acc = 1.0f, sr_min;
BRK_COLD void brk_bcore(uint32_t packed) { p_bc = packed; }
BRK_COLD void brk_bcore_fire(void) { p_bc_fire++; }
BRK_COLD uint32_t brk_bcore_moving(void) { return bc_mv; }
BRK_COLD static uint32_t bc_sch(uint32_t sc, uint32_t pos)   /* scheme sc's 16th at pos, round */
{
    const uint16_t *l = BC_SCH[sc % BRK_BC_SCHEMES];
    uint32_t i, tot = 0u;
    for (i = 0; i < 4u; i++)
        tot += BC_SEG[l[i]];
    pos %= tot;
    for (i = 0; pos >= BC_SEG[l[i]]; i++)
        pos -= BC_SEG[l[i]];
    return BC_SEG[l[i] + 1u + pos];
}
BRK_COLD static int bc_at(uint32_t pos, int decide, uint32_t *t)   /* the 16th BRKCORE gives pattern step pos, 0: none */
{
    uint32_t sc = p_bc & 255u, mv = p_bc >> 8 & 255u, ev = p_bc >> 16 & 255u, b16 = pos & 15u, bar = pos >> 4;
    if (mv && mv <= BRK_BC_MOVES) {
        /* (5 Dec 2026, FLEXOR: "ok pour lenght et where") LENGTH (bits 24-25): AUTO its own, 1/4, 1/2, 1 BAR, the move
         * cut to its end or played again ending on its end; WHERE (bits 26-27): BAR END (as ever), BAR START (the next
         * bar's first 16ths), NEXT BEAT (from the next beat on, a bar crossed if it must) */
        const uint8_t *m = &BC_MOVE[BC_MOFF[mv - 1u]];
        uint32_t len = m[0] ? m[0] : 1u, lc = p_bc >> 24 & 3u, wh = p_bc >> 26 & 3u;
        uint32_t L = lc ? 4u << (lc - 1u) : len, at = wh == 0u ? 16u - L : 0u;
        if (decide && pos < bc_from && bc_from != 0xFFFFFFFFu)
            bc_from = 0xFFFFFFFFu;       /* (the pattern again from its start: no move left over) */
        if (decide && (wh == 2u ? !(b16 & 3u) : b16 == at)) {   /* (a place it may start: fired, or EVERY's) */
            int go = p_bc_fire != bc_seen;
            bc_seen = p_bc_fire;
            if (b16 == at) {
                uint32_t eb = wh ? bar : bar + 1u;   /* (BAR END: the bar before EVERY's; the others its first) */
                if (ev >= 1u && ev <= 5u)
                    go |= !(eb % (1u << (ev - 1u)));
                else if (ev == 6u)
                    go |= !(brk_rand(&rng) & 3u);
            }
            if (go)
                bc_from = pos;
        }
        if (pos >= bc_from && pos - bc_from < L) {
            *t = m[1u + (pos - bc_from + (len - L % len) % len) % len];
            return 2;
        }
    }
    if (sc && sc <= BRK_BC_SCHEMES) {
        *t = bc_sch(sc - 1u, pos);
        return 1;
    }
    return 0;
}
BRK_COLD static int32_t bc_role(const brk_break_t *b, uint32_t k)   /* (K S H G: the slice of that role) */
{
    uint32_t i, n = b->nslices < BRK_MAX_SLICES ? b->nslices : BRK_MAX_SLICES, r = k == 1u ? BRK_ROLE_KICK : k == 3u ?
                   BRK_ROLE_HAT : BRK_ROLE_SNARE;
    int32_t f = -1, l = -1;
    for (i = 0; i < n; i++)
        if (b->roles[i] >> r & 1u) {
            if (f < 0)
                f = (int32_t)i;
            l = (int32_t)i;
        }
    if (k == 4u && l == f)               /* (no second snare: a hat for the ghost) */
        return bc_role(b, 3u);
    f = k == 4u ? l : f;
    return f >= 0 ? f : (int32_t)((k == 1u ? 0u : k == 3u ? 3u : 2u) % (n ? n : 1u));
}
/* (2 Dec 2026, FLEXOR) POLY's PICK (brk.h brk_poly_mix): a K S H G hit's slice among all of its role's, not the first;
 * pp the pattern's 16th, st the loop's step (n of them); FIRST: bc_role's */
static int32_t bc_pick(const brk_break_t *b, uint32_t k, uint32_t mode, uint32_t pp, uint32_t st, uint32_t n)
{
    static uint8_t cyc[5];
    static uint32_t cyc_pp;
    uint8_t idx[BRK_MAX_SLICES];
    uint32_t i, c = 0u, ns = b->nslices < BRK_MAX_SLICES ? b->nslices : BRK_MAX_SLICES, r = k == 1u ? BRK_ROLE_KICK :
             k == 3u ? BRK_ROLE_HAT : BRK_ROLE_SNARE, own;
    if (!mode || k < 1u || k > 4u)
        return bc_role(b, k);
    for (i = 0; i < ns; i++)
        if (b->roles[i] >> r & 1u)
            idx[c++] = (uint8_t)i;
    if (c < 2u)                          /* (one or none of that role: as FIRST) */
        return bc_role(b, k);
    if (mode == 1u) {                    /* FOLLOW: the role's last at or before the break's own place */
        own = n ? st % n * ns / n : 0u;
        for (i = c; i-- > 0u;)
            if (idx[i] <= own)
                return idx[i];
        return idx[c - 1u];              /* (before its first: the loop's last, round) */
    }
    if (mode == 2u) {                    /* CYCLE: each hit the next, from the pattern's start */
        if (pp < cyc_pp || pp == 0u)
            for (i = 0; i < 5u; i++)
                cyc[i] = 0u;
        cyc_pp = pp;
        return idx[cyc[k]++ % c];
    }
    return idx[ch_hash(pp % 256u * 7u + k * 131u + 0x5EEDu) % c];   /* RANDOM */
}
BRK_COLD static void bc_step(const brk_break_t *b, uint32_t t, brk_step_t *q)
{
    uint32_t k = t & 7u, c = t >> 3 & 15u;
    q->on = (uint8_t)(k != 0u);
    q->slice = (int8_t)(k >= 1u && k <= 4u ? bc_role(b, k) : BRK_NO_SLICE);
    q->pitch = (int8_t)(c == 13u ? -12 : c == 14u ? 12 : 0);
    q->flags = (uint8_t)((t & 0x80u ? STEP_REVERSE : 0u) | (c == 15u ? STEP_CUT : 0u));
    q->ratchet = 1u;
    q->prob = 100u;
    q->rsv[0] = (uint8_t)(c <= 9u ? c : c == 11u ? BRK_SROLL_16 : c <= 12u ? BRK_SROLL_32 : 0u);
    q->rsv[1] = (uint8_t)c;
}
/* POLY (brk.h): four lanes of steps (KICK SNARE HAT LOOP), the FX row (a step's effect, BRKCORE's codes), their mix */
static volatile uint32_t p_pl[5], p_pb[4][2], p_pfx[16], p_pm;
static uint8_t p_pl_on;
static const uint8_t PL_DIV[BRK_PL_RATES] = {1u, 2u, 4u, 1u, 1u, 1u, 2u, 2u};   /* (1/16 1/8 1/4, 1/16 x2 x3 x4, */
static const uint8_t PL_RAT[BRK_PL_RATES] = {1u, 1u, 1u, 2u, 3u, 4u, 2u, 3u};   /* 1/8 x2 x3) */
BRK_COLD static void pl_on_set(void)
{
    uint32_t l, on = 0u;
    for (l = 0; l < 4u; l++)
        on |= p_pb[l][0] | p_pb[l][1];
    for (l = 0; l < 16u; l++)
        on |= p_pfx[l];
    p_pl_on = (uint8_t)((p_pm & 1u) && on);
}
BRK_COLD void brk_poly(uint32_t lane, uint32_t packed)
{
    if (lane < 5u)
        p_pl[lane] = packed;
}
BRK_COLD void brk_poly_steps(uint32_t lane, uint32_t w, uint32_t bits)
{
    if (lane < 4u)
        p_pb[lane][w & 1u] = bits;
    pl_on_set();
}
BRK_COLD void brk_poly_fx(uint32_t w, uint32_t bytes)
{
    p_pfx[w & 15u] = bytes;
    pl_on_set();
}
BRK_COLD void brk_poly_mix(uint32_t packed)
{
    p_pm = packed;
    pl_on_set();
}
BRK_COLD uint32_t brk_bcore_scheme(uint32_t sc, uint32_t pos) { return bc_sch(sc, pos); }
static uint32_t pl_fx_at(uint32_t pos)   /* (the FX row's byte at pattern step pos) */
{
    uint32_t n = p_pl[4] & 127u, s;
    n = n ? (n > 64u ? 64u : n) : 16u;
    s = pos % n;
    return p_pfx[s >> 2] >> ((s & 3u) * 8u) & 0xFFu;
}
/* POLY's 16th at pattern step pos as a BRKCORE token (kind bits 0-2: 1 K 2 S 3 H 4 G 5 the loop's own 6 silence 7 tape
 * stop, 0 hold; code bits 3-6, reverse bit 7: bc_step's); *rat a lane's RATE's ratchet. 0: nothing here (GAPS BREAK) */
BRK_COLD static int pl_tok(uint32_t pos, uint32_t *t, uint32_t *rat)
{
    static const uint8_t ORD[4] = {1u, 0u, 2u, 3u}, KIND[4] = {1u, 2u, 3u, 5u};   /* (snare, kick, hat, loop) */
    uint32_t i, m = p_pm, vary = m >> 8 & 127u, r, k = 0u, fx = pl_fx_at(pos);
    *rat = 1u;
    for (i = 0; i < 4u && !k; i++) {
        uint32_t l = ORD[i], w = p_pl[l], n = w & 127u, rate = (w >> 8 & 7u) % BRK_PL_RATES, div = PL_DIV[rate], s;
        n = n ? (n > 64u ? 64u : n) : 16u;
        if (pos % div)
            continue;
        s = pos / div % n;
        if (!(p_pb[l][s >> 5] >> (s & 31u) & 1u))
            continue;
        k = KIND[l];
        *rat = PL_RAT[rate];
        if (vary && l == 2u && *rat == 1u && ch_hash(pos * 7u + 3u) % 100u < vary / 3u)
            *rat = 2u;                   /* (VARY: a hat rolled now and then) */
    }
    if (!k && vary) {
        r = ch_hash(pos * 0x9E3779B9u + 11u) % 100u;
        if ((pos & 15u) == 15u && r < vary / 2u)
            k = 1u;                      /* (VARY: a kick before the bar) */
        else if ((pos & 1u) && r < vary * 2u / 5u)
            k = 4u;                      /* (VARY: a snare ghost; 5 Dec 2026, FLEXOR: "des micro-coupures": cut short
                                          * then nothing until the next step, a hole; it rings on to the next one now) */
    }
    if ((fx & 7u) >= 6u)
        k = fx & 7u;                     /* (FX REST, STOP: the step's) */
    else if (!k && (fx & 0xF8u))
        k = 5u;                          /* (an effect on an empty step: on the loop's own slice) */
    if (!k && (m >> 1 & 1u))
        return 0;                        /* (GAPS BREAK: the pattern's own 16th) */
    *t = k | (k ? fx & 0xF8u : 0u);
    return 1;
}
BRK_COLD int brk_bcore_peek(uint32_t pos, brk_step_t *s)
{
    uint32_t sc = p_bc & 255u;
    if (!sc || sc > BRK_BC_SCHEMES || !brk_now)
        return 0;
    bc_step(brk_now, bc_sch(sc - 1u, pos), s);
    return 1;
}

static void on_step_in(const brk_break_t *b);
/* (3 Dec 2026, FLEXOR: "toujours pas fixé": a roll asked waited for the next step that played a hit of its own: a step
 * the break holds (a slice two steps long, the pattern's step off, a REST, BRK SEQ's step empty, a chance missed) left
 * it waiting one more, or more: 1, 2, 3 steps late from one press to the next) the roll begins on the step it was asked
 * for, whatever it plays: what sounds there, from where it is (nothing sounding: the break's own audio there) */
BRK_COLD static void roll_catch(const brk_break_t *b)
{
    const voice_t *c = &v[cur];
    roll_arm = 0u;
    bc_tape = 1.0f, bc_tdec = 0.0f;
    if (c->active && c->slice >= 0 && (uint32_t)c->slice < b->nslices) {
        roll_slice = c->slice;
        roll_pos = c->pos;
        if (c->amp_to <= 0.0f || c->gate_left >= 0.0f)   /* (gated, cut, a REST: on fading out) */
            voice_start(b, roll_slice, c->dir < 0.0f, roll_pos, 1.0f);   /* (the roll's own voice from there) */
    } else {
        uint32_t steps = b->bars * BRK_STEPS_PER_BAR, p = (uint32_t)(step < 0 ? 0 : step) % steps,
                 f = p * b->nslices / steps;
        float fr = (float)(p * b->nslices % steps) / (float)steps;
        if (f >= b->nslices)
            return;
        f = (uint32_t)sp_map(b, (int32_t)f);   /* (9 Dec 2026: the split's DISPO, the half that 16th plays) */
        roll_slice = (int32_t)f;
        roll_pos = (float)b->slice[f] + fr * (float)(b->slice[f + 1] - b->slice[f]);
        voice_start(b, roll_slice, (pads_now >> PAD_REVERSE) & 1u, roll_pos, 1.0f);
    }
    roll_left = roll_len;
    roll_n = 0u;
    roll_gain = (float)(p_ps.roll_level ? p_ps.roll_level : 100u) * 0.01f;
    if (roll_gain > 1.0f)
        roll_gain = 1.0f;
}
BRK_COLD static void on_step(const brk_break_t *b)
{
    if (roll_tap && roll_slice >= 0) {   /* (a tap's step: over, the sequencer back on this one) */
        roll_slice = -1;
        roll_tap = 0u;
    }
    {                                    /* (6 Dec 2026: START NEXT 1/8 / NEXT BEAT: not yet, the step plays as it is) */
        uint32_t rs = roll_arm ? roll_start() : BRK_RS_GRID, nx = ((uint32_t)(step + 1)) % loop_steps(b);
        if (rs == BRK_RS_8TH ? (nx & 1u) != 0u : rs == BRK_RS_BEAT && (nx & 3u) != 0u) {
            roll_arm = 0u;
            roll_hold = 1u;
            on_step_in(b);
            roll_hold = 0u;
            roll_arm = 1u;
            return;
        }
    }
    on_step_in(b);
    if (roll_arm)                        /* (no hit of its own on this step: the roll from what sounds) */
        roll_catch(b);
}
BRK_COLD static void on_step_in(const brk_break_t *b)   /* (8 Dec 2026: a step's work, once a 16th: built for size) */
{
    uint32_t n = loop_steps(b);
    const brk_step_t *p;
    int32_t s = BRK_NO_SLICE;
    int rev = (pads_now >> PAD_REVERSE) & 1u, cut = 0;
    int32_t sr_keep;
    step = (int32_t)(((uint32_t)(step + 1)) % n);
    if (!step)
        bar++;
    step_age = 0.0f;
    rat_count = 0u;
    step_pitch = 0.0f;
    sr_keep = sr_slice;                  /* (a step's ROLL: on through a REST, else this step's own or none) */
    sr_slice = -1;
    if (p_ps.gate_div != 0u || !(step & 1))
        gate_pos = 0.0f;                 /* the gate starts with the step (1/8: every other step) */
    if (K1->pending != BRK_NO_SLICE && K1->pending_wait < 0.0f && steps_total >= K1->pending_at)
        key_snapped(K1, b);              /* the layer's snap point (the pads leave it alone) */
    if (suppressed())
        return;
    p = &pat[step];
    bc_mv = 0u;
    if (p_bc) {                          /* (BRKCORE: its scheme or move in the pattern's place) */
        static brk_step_t bq;
        uint32_t t, w = bc_at(steps_total - pat_org, 1, &t);
        if (w) {
            uint32_t k = t & 7u;
            bc_step(b, t, &bq);
            p = &bq;
            bc_mv = (uint8_t)(w == 2u);
            if (k && k != 7u)
                bc_tape = 1.0f, bc_tdec = 0.0f;
            if (k == 6u) {               /* (silence: the voice out) */
                v[cur].gate_left = 0.0f;
                return;
            }
            if (k == 7u) {               /* (a tape stop down to 0 by the next hit) */
                uint32_t q = 1u, u;
                while (q < 16u && bc_at(steps_total - pat_org + q, 0, &u) && !(u & 7u))
                    q++;
                bc_tdec = 1.0f / ((float)q * step_len());
            }
        } else if (!p_pl_on)
            bc_tape = 1.0f, bc_tdec = 0.0f;   /* (the pattern's own 16th: a tape stop's over, the scheme off or none;
                                          * POLY on: its own say, below) */
    } else if (!p_pl_on)
        bc_tape = 1.0f, bc_tdec = 0.0f;
    if (p_pl_on && !bc_mv) {             /* (30 Nov 2026: POLY's lanes over the pattern; a SHRED move first; 1 Dec 2026, its
                                          * FX row: SHRED's schemes as POLY's presets, tokens as theirs) */
        static brk_step_t pq;
        uint32_t pp = bpos(), m = p_chaos >> 8 & 0xFFu, t, rat;   /* (2 Dec 2026,
                                          * FLEXOR: "quand le break est en half time, le séquenceur de break suive son
                                          * rythme, indépendamment du reste": its place in the break's own 16ths, one
                                          * every two of the tempo's; the drums keep the tempo's) */
        if (m >= 2u && m < BRK_STEPS_PER_BAR && ch_where((uint32_t)step, n, bar))   /* (1 Dec 2026, FLEXOR: "rendre les
                                          * paramètres de chaos + effectifs sur le poly": CHAOS's MATH on the lanes too, each
                                          * bar's first m 16ths round again, SHIFT on across the bars; the rest of CHAOS
                                          * and CHAOS+ works on POLY's hits below, as on the pattern's) */
            pp = pp - pp % BRK_STEPS_PER_BAR + (p_chaos2 >> 9 & 1u ? pp % m : pp % BRK_STEPS_PER_BAR % m);
        if (pl_tok(pp, &t, &rat)) {
            uint32_t k = t & 7u;
            bc_step(b, t, &pq);
            if (k >= 1u && k <= 4u && (p_pm >> 2 & 3u))   /* (2 Dec 2026: PICK, which of the role's slices) */
                pq.slice = (int8_t)bc_pick(b, k, p_pm >> 2 & 3u, pp, (uint32_t)step, n);
            if (rat > pq.ratchet)
                pq.ratchet = (uint8_t)rat;
            p = &pq;
            if (k && k != 7u)
                bc_tape = 1.0f, bc_tdec = 0.0f;
            if (k == 6u) {               /* (REST: the voice out) */
                v[cur].gate_left = 0.0f;
                return;
            }
            if (k == 7u) {               /* (STOP: a tape stop down to 0 by the next hit) */
                uint32_t q = 1u, u, rr;
                while (q < 16u && (!pl_tok(pp + q, &u, &rr) || !(u & 7u)))
                    q++;
                bc_tdec = 1.0f / ((float)q * step_len() * bfac());
            }
        } else
            bc_tape = 1.0f, bc_tdec = 0.0f;
    }
    if (K0->pending != BRK_NO_SLICE && K0->pending_wait < 0.0f && steps_total >= K0->pending_at) {   /* the snap */
        key_snapped(K0, b);
        if (roll_arm)
            roll_begin(b);
        return;
    }
    if (K0->slice >= 0) {                /* a key looping owns the voice: the sequencer counts on, quiet */
        if (roll_arm)
            roll_begin(b);
        return;
    }
    if (((pads_now >> PAD_RANDOM) & 1u) && brk_randf(&rng) < p_ps.rnd_amount) {
        s = (int32_t)(brk_rand(&rng) % b->nslices);   /* a random slice, and a random pitch for it */
        step_pitch = (float)(int32_t)((brk_randf(&rng) * 2.0f - 1.0f) * p_ps.rnd_pitch);
    } else {
        int32_t f;
        if (!p->on) {                    /* (a REST: the slice before, and its ROLL, ring on) */
            sr_slice = sr_keep;
            return;
        }
        if (p->prob < 100u && brk_randf(&rng) * 100.0f >= (float)p->prob)
            return;
        f = follow_slice(b, ch_mathq((uint32_t)step, n, bar));   /* (CHAOS's MATH: the bar's first m 16ths round
                                          * again; 0.9.95 SHIFT: on across the bars) */
        if (p->slice >= 0)
            s = p->slice;
        else if (f >= 0)
            s = generate(b, f);
        else
            return;
        s = sp_map(b, s);
        if (p->flags & STEP_REVERSE)
            rev ^= 1;
        step_pitch = (float)p->pitch;
        {                                /* (0.9.75: CHAOS: the hit swapped for one of its role, reversed, rolled;
                                          * 0.9.95: CHAOS+) */
            uint32_t ratch = p->ratchet;
            float dp = 0.0f;
            cut = (p->flags & STEP_CUT) != 0u;
            ch_apply(b, (uint32_t)step, n, bar, &s, &rev, &ratch, &dp, &step_pitch, &cut);
            if (ratch > 1u) {            /* the step's ratchet: the rest of the hits inside the step */
                rat_count = ratch - 1u;
                rat_len = (float)step_in_len / (float)ratch;
                rat_left = rat_len;
                rat_slice = s;
                rat_rev = rev;
                rat_pitch = step_pitch + dp;
                rat_dp = dp;
            }
        }
    }
    K0->pitch = 0.0f;                    /* the loop's own sound now, not a key's */
    {
        float keep = step_pitch;         /* (trigger leaves it; the random step set its own) */
        trigger(b, s, rev);
        step_pitch = keep;
        if (cut && s >= 0 && (uint32_t)s < b->nslices)   /* (0.9.95: CUT: a quarter of the slice, then its fade) */
            v[cur].gate_left = 0.25f * (float)(b->slice[s + 1] - b->slice[s]);
        if (p->rsv[0] && p->rsv[0] < BRK_SROLL_N && s >= 0 && !(((pads_now >> PAD_RANDOM) & 1u))) {   /* (its ROLL) */
            static const float SR_16[BRK_SROLL_N] = {0.0f, 4.0f, 3.0f, 2.0f, 1.5f, 4.0f / 3.0f, 1.0f, 2.0f / 3.0f,
                                                     0.5f, 0.25f};
            float bl = step_len() * bfac();   /* (2 Dec 2026: a roll in the break's 16ths: twice
                                          * as long at half time, as its steps) */
            sr_len = bl * SR_16[p->rsv[0]];
            sr_min = bl * 0.25f;
            sr_dp = p->rsv[1] == 10u ? 1.0f : p->rsv[1] == 11u ? 0.7f : p->rsv[1] == 12u ? -1.5f : 0.0f;
            sr_acc = p->rsv[1] == 11u ? 0.8f : 1.0f;
            sr_left = sr_len;
            sr_slice = s;
            sr_rev = rev;
            sr_pitch = keep;
        }
    }
    if (roll_arm)
        roll_begin(b);
}

/* pads pressed and let go since the last render */
static void pads_changed(const brk_break_t *b, uint32_t now, float sl)
{
    uint32_t on = now & ~pads_now, off = pads_now & ~now;
    voice_t *c = &v[cur];
    uint32_t rolls = now & (1u << PAD_ROLL8 | 1u << PAD_ROLL16 | 1u << PAD_ROLL32), k;
    pads_now = now;
    for (k = 0; k < 3u; k++)             /* the roll pad pressed last sets the rate */
        if ((on >> k) & 1u)
            roll_pad = (int32_t)k;
    if (roll_pad < 0 || !((rolls >> roll_pad) & 1u))
        for (roll_pad = -1, k = 0; k < 3u; k++)
            if ((rolls >> k) & 1u)
                roll_pad = (int32_t)k;
    if (rolls) {
        roll_len = ROLL_STEPS[p_ps.roll_div[roll_pad] % BRK_ROLL_DIVS] * sl;
        roll_tap = 0u;
        if (roll_slice < 0 && !roll_arm) {
            if (p_playing && roll_start() == BRK_RS_NOW)
                roll_catch(b);           /* (6 Dec 2026: START NOW: at once, from where the break is) */
            else if (p_playing)          /* on the grid: from the next step (the break's), whatever it plays */
                roll_arm = 1u;
            else if (c->active) {        /* free play: from the slice's start, now */
                roll_begin(b);
                roll_left = 0.0f;
            }
        }
    } else if (roll_arm && p_playing) {
        roll_tap = 1u;                   /* (let go before its step came: a tap, the roll for that one step) */
    } else {
        roll_slice = -1;
        roll_arm = 0u;
        roll_tap = 0u;
    }
    if (on & 1u << PAD_HALF && p_playing) {   /* (7 Dec 2026: HALF SPEED: what plays runs on, slowed, no gate cutting
                                          * it; nothing sounding: the break's own audio from its place at this step) */
        if (c->active && c->amp_to > 0.0f && c->slice >= 0) {
            c->gate_left = -1.0f;
            c->loop = 0u;
            if (c->dir > 0.0f) {
                c->hi = (float)b->len;
                c->wrap = 1u;
            }
        } else {
            uint32_t steps = b->bars * BRK_STEPS_PER_BAR, p = (uint32_t)(step < 0 ? 0 : step) % steps,
                     f = p * b->nslices / steps;
            float fr = (float)(p * b->nslices % steps) / (float)steps;
            if (f < b->nslices)
                voice_start(b, (int32_t)f, (pads_now >> PAD_REVERSE) & 1u,
                            (float)b->slice[f] + fr * (float)(b->slice[f + 1] - b->slice[f]), 1.0f);
        }
    }
    if (on & 1u << PAD_REVERSE && c->active) {   /* reverse flips the voice playing now */
        c->dir = -1.0f;
        c->lo = (float)b->slice[c->slice];
    }
    if (off & 1u << PAD_REVERSE && c->active) {
        c->dir = 1.0f;
        c->hi = (float)b->len;
    }
    if (on & 1u << PAD_FREEZE && c->active && c->slice >= 0)   /* freeze: (part of) the slice playing loops until let go
                                          * (LOAF BREAKER, 11 Nov 2026: back, CHOPPAH's, on the black keys' layouts) */
        freeze_voice(b, c);
    if (off & 1u << PAD_FREEZE) {
        v[0].loop = v[1].loop = 0;
        frz_set = 0u;
    }
    if (on & 1u << PAD_TAPESTOP && p_vinyl)
        sr_slice = -1;                   /* (a step's ROLL too) */
    if (on & 1u << PAD_TAPESTOP && p_vinyl) {   /* LOAF BREAKER: the vinyl slows what plays down to nothing: no gate,
                                          * no ratchet, no slice's end (a gated, reversed or one-shot slice ended
                                          * there: the stop cut off) */
        rat_count = 0u;
        if (p_playing && c->slice >= 0)
            c->active = 1u;              /* (gated quiet already, playing: the record goes on, back in) */
        if (c->active) {
            c->gate_left = -1.0f;
            if (c->amp_to <= 0.0f) {     /* (fading or faded: back) */
                c->amp_to = 1.0f;
                c->amp_step = 1.0f / FADE_IN;
            }
            c->hi = (float)b->len;
            if (c->dir > 0.0f)
                c->wrap = 1u;
            else {                       /* backwards: round the whole break */
                c->lo = 0.0f;
                c->loop = 1u;
            }
        }
    }
}

static inline float grain_at(const brk_break_t *b, float p)   /* (round the break: a loop's grains run on) */
{
    float n = (float)b->len;
    if (p >= n)
        p -= n;
    else if (p < 0.0f)
        p += n;
    return hermite(b, p);
}

/* one sample of a voice: inc its speed, pf the pitch to read it at (1: as it runs). KEEP LENGTH with a pitch: two
 * grains half a cycle apart, each a triangle (the two sum to one), each reading pf times as fast from where the voice
 * was when it began; a grain begins again at the foot of its triangle, so nothing clicks */
static float rg_t[3] = {1.0f, 1.0f, 1.0f}, rg_s[3] = {1.0f, 1.0f, 1.0f};   /* (5 Dec 2026: BREAK MIX, its gains
                                          * asked and as they glide) */
static float rg_sl[BRK_MAX_SLICES];      /* (each slice's this block, by its role) */
static float rg_slx[BRK_MAX_SLICES], rg_prx[BRK_MAX_SLICES];   /* (a voice begun off ON KICK's or ON 5+13's steps:
                                          * 1, or ON 5+13 every role's but the snare's) */
static float rg_pr[BRK_MAX_SLICES];      /* (5 Dec 2026, FLEXOR: the DUCK spares a role BREAK MIX raises: each slice's
                                          * share kept out of it, its role's dB / 12, 0 .. 1: +6 dB half, +12 none) */
static float *duck_part;                 /* (the render's: the slices' sum times their share, or 0: none asked) */
static uint32_t ds_mode;                 /* (5 Dec 2026, FLEXOR: "par une sélection plutôt que d'office": 1 SNARE, 2 HAT,
                                          * 3 SN + HAT spared whole, 4 RAISED: a role BREAK MIX raises, by its dB) */
void brk_duck_part(float *p, uint32_t mode)
{
    duck_part = mode && mode <= 4u ? p : 0;
    ds_mode = duck_part ? mode : 0u;
}
void brk_role_onkick(uint32_t on, uint32_t lo, uint32_t hi)
{
    rg_km[0] = on == 1u ? lo : 0xFFFFFFFFu;
    rg_km[1] = on == 1u ? hi : 0xFFFFFFFFu;
    rg_bb = (uint8_t)(on == 2u);
}
void brk_role_gain(float kick, float snare, float hat)
{
    rg_t[0] = kick;
    rg_t[1] = snare;
    rg_t[2] = hat;
}
static void role_gains(const brk_break_t *b)   /* (once a block) */
{
    uint32_t j;
    for (j = 0; j < 3u; j++) {
        float d = rg_t[j] - rg_s[j];
        rg_s[j] = d < 1e-4f && d > -1e-4f ? rg_t[j] : rg_s[j] + d * 0.07f;
    }
    for (j = 0; j < BRK_MAX_SLICES; j++) {
        uint32_t r = j < b->nslices ? b->roles[j] : 0u;
        rg_sl[j] = r >> BRK_ROLE_SNARE & 1u ? rg_s[1] : r >> BRK_ROLE_KICK & 1u ? rg_s[0] :
                   r >> BRK_ROLE_HAT & 1u ? rg_s[2] : 1.0f;
        if (ds_mode == 4u)
            rg_pr[j] = rg_sl[j] > 1.0001f ? brk_clampf(brk_log2f_c(rg_sl[j]) * (6.0206f / 12.0f), 0.0f, 1.0f) : 0.0f;
        else {                           /* (the role as BREAK MIX takes it: a snare's first, then a kick's, a hat's) */
            uint32_t sn = r >> BRK_ROLE_SNARE & 1u, ht = !sn && !(r >> BRK_ROLE_KICK & 1u) && (r >> BRK_ROLE_HAT & 1u);
            rg_pr[j] = ((ds_mode & 1u) && sn) || ((ds_mode & 2u) && ht) ? 1.0f : 0.0f;
        }
        rg_slx[j] = rg_bb && !(r >> BRK_ROLE_SNARE & 1u) ? rg_sl[j] : 1.0f;
        if (b->split && j >= b->split && j < b->nslices) {   /* (8 Dec 2026: the split's B LEVEL) */
            rg_sl[j] *= p_splv;
            rg_slx[j] *= p_splv;
        }
        rg_prx[j] = ds_mode < 4u || (rg_bb && !(r >> BRK_ROLE_SNARE & 1u)) ? rg_pr[j] : 0.0f;
    }
}
static void voice_tick(const brk_break_t *b, voice_t *o, float inc, float pf, float *acc, float *ea, float *va,
                       float *pa)
{
    float x;
    if (!o->active)
        return;
    if (pf > 0.9999f && pf < 1.0001f)
        x = hermite(b, o->pos);
    else {
        float g = p_grain, half = 0.5f * g, ph0 = o->g_age / g, ph1 = ph0 + 0.5f, step = inc * pf * o->dir;
        float w0, w1, age;
        if (ph1 >= 1.0f)
            ph1 -= 1.0f;
        w0 = 1.0f - (ph0 > 0.5f ? 2.0f * ph0 - 1.0f : 1.0f - 2.0f * ph0);
        w1 = 1.0f - (ph1 > 0.5f ? 2.0f * ph1 - 1.0f : 1.0f - 2.0f * ph1);
        x = grain_at(b, o->g_pos[0]) * w0 + grain_at(b, o->g_pos[1]) * w1;
        o->g_pos[0] += step;
        o->g_pos[1] += step;
        age = o->g_age + 1.0f;
        if (o->g_age < half && age >= half)
            o->g_pos[1] = o->pos;        /* grain 1 at its foot: again from the voice */
        if (age >= g) {
            age -= g;
            o->g_pos[0] = o->pos;        /* grain 0 at its foot */
        }
        o->g_age = age;
    }
    if (o->slice >= 0 && o->slice < (int32_t)BRK_MAX_SLICES)
        x *= o->kk ? rg_sl[o->slice] : rg_slx[o->slice];   /* (BREAK MIX: 1 bit for bit; ON KICK: a slice begun on
                                          * a kick's step alone) */
    x = voice_fx_run(o, x) * o->amp * o->env;   /* the slice's own effect and level, then the voice's fade (0.9.50:
                                          * and a key's DECAY) */
    o->env *= o->env_k;
    *acc += x;
    if (ds_mode && o->slice >= 0 && o->slice < (int32_t)BRK_MAX_SLICES)
        *pa += x * (o->kk ? rg_pr[o->slice] : rg_prx[o->slice]);      /* (its share spared by the DUCK) */
    *ea += x * o->echo;
    *va += x * o->verb;
    o->pos += inc * o->dir;
    if (o->gate_left >= 0.0f) {          /* gated: once it has played its share, it fades */
        o->gate_left -= inc;
        if (o->gate_left < 0.0f && o->amp_to > 0.0f) {
            o->amp_to = 0.0f;
            o->amp_step = o->amp / GATE_FADE;
            if (o->amp_step <= 0.0f)
                o->amp_step = 1.0f / GATE_FADE;
        }
    }
    if (o->dir > 0.0f ? o->pos >= o->hi : o->pos < o->lo) {
        if (o->wrap && !o->loop && o->dir > 0.0f && o->hi >= (float)b->len)
            o->pos -= (float)b->len;     /* a loop player: round again */
        else if (o->loop && o->hi > o->lo + 1.0f)
            o->pos += (o->dir > 0.0f ? -1.0f : 1.0f) * (o->hi - o->lo);
        else if (o->wrap && o->dir < 0.0f) {   /* (backwards, playing: on through the slices before, round) */
            o->lo = 0.0f;
            if (o->pos < 0.0f)
                o->pos += (float)b->len;
        }
        else {
            o->pos = o->dir > 0.0f ? o->hi - 1.0f : o->lo;
            if (o->amp_to > 0.0f) {      /* the end: a short fade instead of a click */
                o->amp_to = 0.0f;
                o->amp_step = o->amp / FADE_IN;
            }
        }
    }
    if (o->amp < o->amp_to) {
        o->amp += o->amp_step;
        if (o->amp > o->amp_to)
            o->amp = o->amp_to;
    } else if (o->amp > o->amp_to) {
        o->amp -= o->amp_step;
        if (o->amp <= 0.0f) {
            o->amp = 0.0f;
            o->active = 0;
        }
    }
}

static const brk_break_t *swap_now(void);
void brk_render(float *out, uint32_t n)
{
    const brk_break_t *b = brk_now;
    uint32_t i, pads = p_pads & ~p_pad_off;
    float sl = step_len(), inc, pf, half, hmt, ratio, sw = brk_clampf(p_swing, 0.5f, 0.75f);
    float bsl = p_bhalf ? 2.0f * sl : p_bdbl ? 0.5f * sl : sl;   /* (a 16th of the break: two of the tempo's at half time) */
    float sk_po = -1.0f;                 /* (16 Dec 2026: the glide's swap on this step: the voice playing's place in the old
                                          * loop, 0..1: carry_twin) */
    int playing = p_playing, keep = p_keep;
    n_renders++;
    if (p_swap && (!playing || !b))      /* stopped: a break waiting takes over at once */
        b = swap_now();
    if (p_swap_loop && (!playing || !b)) {   /* (stopped: at once, too) */
        b = swap_keep(&sk_po);
        sk_po = -1.0f;
    }
    if (!b || !b->len || !b->nslices) {
        hs_cnt = 0u;
        for (i = 0; i < n; i++) {
            out[i] = 0.0f;
            if (duck_part)
                duck_part[i] = 0.0f;
            if (send_echo)
                send_echo[i] = 0.0f;
            if (send_verb)
                send_verb[i] = 0.0f;
        }
        return;
    }
    role_gains(b);
    if (p_reset != reset_seen) {
        reset_seen = p_reset;
        step = -1;
        bar = 0u;
        to_next = 0.0f;
        steps_total = pat_org = 0u;
        rewind_seen = p_rewind;
    }
    clk_cnt = 0u;
    ev_cnt = 0u;
    hs_cnt = 0u;
    if (was_playing && !playing) {       /* stopped: the break fades out (2 ms), but a key held loops on */
        uint32_t k, j;
        roll_slice = -1;
        roll_arm = roll_tap = 0u;
        rat_count = 0u;
        sr_slice = -1;
        bc_tape = 1.0f;
        bc_tdec = 0.0f;
        for (j = 0; j < 2u; j++) {
            kl[j].pending = BRK_NO_SLICE;
            if (kl[j].slice < 0)
                for (k = 0; k < 2u; k++) {
                    voice_t *o = &kl[j].pv[k];
                    if (o->active) {
                        o->amp_to = 0.0f;
                        o->amp_step = o->amp / FADE_OUT + 1e-6f;
                        o->loop = o->wrap = 0u;
                    }
                }
        }
    }
    was_playing = playing;
    while (q_r != q_w) {                 /* the keys */
        kev_t e = q[q_r % QLEN];
        q_r++;
        if (e.slice < 0 || (uint32_t)e.slice >= b->nslices || e.slice >= 32)
            continue;
        if (e.down) {                    /* playing: quantised, the next snap point; stopped: now */
            lane_t *k = lane_for(b, e.slice);
            held_mask |= 1u << e.slice;
            key_press(k, b, e.slice, playing, bsl);
        } else {
            uint32_t j;
            held_mask &= ~(1u << e.slice);
            for (j = 0; j < 2u; j++) {   /* the key looping let go: another still held takes over, or none */
                lane_t *k = &kl[j], *o = &kl[j ^ 1u];
                uint32_t m = held_mask;
                if (e.slice != k->slice)
                    continue;
                key_let_go(k, b);
                if (o->slice >= 0)       /* (not the other lane's key) */
                    m &= ~(1u << o->slice);
                if (o->pending >= 0)
                    m &= ~(1u << o->pending);
                if (j) {                 /* the layer: a key of its own half */
                    int32_t t;
                    for (t = 0; t < 32; t++)
                        if (half_of(b, t) != half_of(b, e.slice))
                            m &= ~(1u << t);
                }
                if (m) {
                    int32_t t = 0;
                    while (!((m >> t) & 1u))
                        t++;
                    key_press(k, b, t, playing, bsl);
                }
            }
        }
    }
    if (pads != pads_now)
        pads_changed(b, pads, sl);
    if (roll_pad >= 0 && roll_slice >= 0)    /* the settings, followed while the pads are held */
        roll_len = ROLL_STEPS[p_ps.roll_div[roll_pad] % BRK_ROLL_DIVS] * sl;
    half = (pads >> PAD_HALF) & 1u ? brk_clampf(p_ps.half_speed, 0.25f, 0.75f) : 1.0f;
    hmt = p_half_mt ? 1.0f / half : 1.0f;   /* GLOUPI BREAKS: HALF SPEED's master tempo, the grains read as fast
                                          * as before: the break slower, its pitch kept (off: an octave down) */
    if ((pads >> PAD_REVERSE) & 1u)
        half *= brk_clampf(p_ps.rev_speed, 0.5f, 2.0f);
    ratio = (float)b->rate / (float)BRK_SR * (p_tempo * 100.0f / (float)b->bpm_x100) * (p_bhalf ? 0.5f : p_bdbl ? 2.0f : 1.0f);
    for (i = 0; i < n; i++) {
        float acc = 0.0f, ea = 0.0f, va = 0.0f, pa = 0.0f, g;
        if (playing) {
            to_next -= 1.0f;
            if (to_next <= 0.0f) {
                float len;
                if (p_rewind != rewind_seen) {   /* LOAF BREAKER: a new pattern: this step is its first */
                    rewind_seen = p_rewind;
                    step = -1;
                    pat_org = steps_total;
                }
                /* swing: the even 16th takes sw of the pair, the odd one the rest */
                len = 2.0f * sl * (((steps_total - pat_org) & 1u) ? 1.0f - sw : sw);   /* (the tempo's 16ths, the break's
                                          * at half time too) */
                step_in_len = (uint32_t)(p_bhalf ? 2.0f * sl : p_bdbl ? 0.5f * len : len);
                dbl_p = p_bdbl;
                if (p_swap && (!p_bhalf || !((steps_total - pat_org) & 1u))) {   /* a break waiting: in on this step
                                          * (the main loop asks at a bar's end) */
                    b = swap_now();
                    ratio = (float)b->rate / (float)BRK_SR * (p_tempo * 100.0f / (float)b->bpm_x100) *
                            (p_bhalf ? 0.5f : p_bdbl ? 2.0f : 1.0f);
                }
                if (p_swap_loop && (!p_bhalf || !((steps_total - pat_org) & 1u)) &&
                    ((uint32_t)(step + 1)) % loop_steps(b) == 0u) {   /* (the loop's first step: the next break in,
                                          * the voices carried over) */
                    b = swap_keep(&sk_po);
                    ratio = (float)b->rate / (float)BRK_SR * (p_tempo * 100.0f / (float)b->bpm_x100) *
                            (p_bhalf ? 0.5f : p_bdbl ? 2.0f : 1.0f);
                }
                hs_new = 0u;
                if (!p_bhalf || !((steps_total - pat_org) & 1u))
                    on_step(b);          /* (half time: the break's step every other 16th) */
                if (sk_po >= 0.0f) {     /* (16 Dec 2026: the glide's swap, no slice begun on it: the voice running on) */
                    if (!hs_new)
                        carry_twin(b, sk_po);
                    sk_po = -1.0f;
                }
                if (hs_new && hs_cnt < EV_MAX) {   /* (a slice begun on this step: where, and its roles) */
                    hs_off[hs_cnt] = (uint16_t)i;
                    hs_role[hs_cnt++] = (uint8_t)(hs_new & 0x7Fu);
                }
                if (ev_cnt < EV_MAX) {
                    ev_off[ev_cnt] = (uint16_t)i;
                    ev_idx[ev_cnt++] = (uint8_t)((steps_total - pat_org) & 63u);
                }
                steps_total++;
                to_next += len;
                if (!((steps_total - 1u - pat_org) & 1u)) {   /* MIDI clock: twelve straight ticks over each pair of
                                          * 16ths (the tempo's, the break at half time or not) */
                    clk_left = 0.0f;
                    clk_k = 0u;
                }
            } else if (dbl_p && to_next <= (float)step_in_len) {   /* (DOUBLE: the 16th's second step) */
                dbl_p = 0u;
                steps_total--;           /* (its place: the same 16th's, bpos's second) */
                dbl_h = 1u;
                hs_new = 0u;
                on_step(b);
                dbl_h = 0u;
                steps_total++;
                if (hs_new && hs_cnt < EV_MAX) {
                    hs_off[hs_cnt] = (uint16_t)i;
                    hs_role[hs_cnt++] = (uint8_t)(hs_new & 0x7Fu);
                }
            }
            if (clk_k < 12u) {
                if (clk_left <= 0.0f) {
                    if (clk_cnt < CLK_MAX)
                        clk_off[clk_cnt++] = (uint16_t)i;
                    clk_left += sl / 6.0f;
                    clk_k++;
                }
                clk_left -= 1.0f;
            }
            step_age += 1.0f;
            if (sr_slice >= 0) {         /* (a step's ROLL: its slice again) */
                sr_left -= 1.0f;
                if (sr_left <= 0.0f) {
                    sr_len = sr_len * sr_acc > sr_min ? sr_len * sr_acc : sr_min;   /* (BRKCORE's rush: faster) */
                    sr_left += sr_len;
                    trigger(b, sr_slice, sr_rev);
                    sr_pitch += sr_dp;   /* (its rises and dives) */
                    step_pitch = sr_pitch;
                }
            }
            if (rat_count) {             /* the step's ratchet hits */
                rat_left -= 1.0f;
                if (rat_left <= 0.0f) {
                    rat_left += rat_len;
                    rat_count--;
                    trigger(b, rat_slice, rat_rev);
                    step_pitch = rat_pitch;
                    rat_pitch += rat_dp;
                }
            }
        }
        {
            uint32_t j;
            for (j = 0; j < 2u; j++) {   /* (the pads that own the loop's voice hold lane 0, not the layer) */
                lane_t *k = &kl[j];
                int go = ((k->pending != BRK_NO_SLICE && k->pending_wait >= 0.0f && playing) || k->slice >= 0) &&
                         (j || !suppressed());   /* (16 Dec 2026: asked only when a key waits or loops: nothing
                                          * else reads it, and suppressed() changes nothing) */
                if (k->pending != BRK_NO_SLICE && k->pending_wait >= 0.0f && playing && go) {
                    k->pending_wait -= 1.0f;   /* a snap less than a step (or OFF): its moment */
                    if (k->pending_wait <= 0.0f)
                        key_snapped(k, b);
                }
                if (k->slice >= 0 && go) {   /* the key loop: its window again, every steps 16ths */
                    k->left -= 1.0f;
                    if (k->left <= 0.0f) {   /* (the settings as they are now: a one shot turned back to a loop
                                              * loops again) */
                        key_refresh(k, b, k->slice);
                        if (k->set.mode != KEY_ONESHOT) {
                            k->n++;
                            key_begin(k, b, k->slice);
                        }
                        k->left += k->steps * bsl;
                    }
                }
            }
        }
        if (roll_slice >= 0) {           /* the roll: the captured spot again, every roll_len */
            roll_left -= 1.0f;
            if (roll_left <= 0.0f) {
                roll_left += roll_len;
                float dc = brk_clampf(p_ps.roll_decay, -0.9f, 0.9f);
                roll_n++;                /* each repeat at the level, then quieter (the decay) or louder (a swell) */
                voice_start(b, roll_slice, (pads_now >> PAD_REVERSE) & 1u, roll_pos, roll_gain);
                if (dc >= 0.0f)
                    roll_gain *= 1.0f - dc;
                else
                    roll_gain += (1.0f - roll_gain) * -dc;
                if (roll_gain < 0.02f)
                    roll_gain = 0.02f;
            }
        }
        /* tape stop: stop_beats down to nothing, spin_steps back up */
        if ((pads_now >> PAD_TAPESTOP) & 1u) {
            tape -= 1.0f / (brk_clampf(p_ps.stop_beats, 0.25f, 16.0f) * 4.0f * sl);
            if (tape < 0.0f)
                tape = 0.0f;
        } else if (tape < 1.0f) {
            tape += 1.0f / (brk_clampf(p_ps.spin_steps, 0.25f, 8.0f) * sl);
            if (tape > 1.0f)
                tape = 1.0f;
        }
        {
            float fxp = 0.0f;            /* the pads' own pitch: the roll's ramp, the freeze's offset */
            if (roll_slice >= 0)
                fxp += brk_clampf((float)roll_n * p_ps.roll_pitch, -36.0f, 36.0f);
            if ((pads_now >> PAD_FREEZE) & 1u)
                fxp += p_ps.frz_pitch;
            fxp += K0->pitch;
            {                            /* (16 Dec 2026: worked out again only when it moves: the same function of
                                          * the same value, not 256 a block) */
                float pa = (p_pitch + step_pitch + fxp) * (1.0f / 12.0f);
                if (pa != pf_arg) {
                    pf_arg = pa;
                    pf_val = brk_exp2f(pa);
                }
                pf = pf_val;
            }
            if (bc_tdec > 0.0f && (bc_tape -= bc_tdec) < 0.0f)   /* (BRKCORE's tape stop) */
                bc_tape = 0.0f;
            inc = ratio * half * (p_vinyl ? tape : 1.0f) * bc_tape;
            if (!keep) {                 /* SPEED: the pitch is the speed */
                inc *= pf;
                pf = 1.0f;
            }
            pf *= hmt;
        }
        voice_tick(b, &v[0], inc, pf, &acc, &ea, &va, &pa);
        voice_tick(b, &v[1], inc, pf, &acc, &ea, &va, &pa);
        if (lv[0].active | lv[1].active) {   /* the layer: the tempo, HALF, REVERSE's speed, the tape, its own pitch */
            float lpf = brk_exp2f((p_pitch + K1->pitch) * (1.0f / 12.0f)), linc = ratio * half * tape;
            if (!keep) {
                linc *= lpf;
                lpf = 1.0f;
            }
            voice_tick(b, &lv[0], linc, lpf, &acc, &ea, &va, &pa);
            voice_tick(b, &lv[1], linc, lpf, &acc, &ea, &va, &pa);
        }
        /* the gate pad: open for gate_len of each 1/8, 1/16 or 1/32 */
        g = 1.0f;
        gate_pos += 1.0f;
        if (((pads_now >> PAD_GATE) & 1u) && playing) {
            float per = GATE_STEPS[p_ps.gate_div % BRK_GATE_DIVS] * sl, ph = gate_pos;
            while (ph >= per)
                ph -= per;
            g = ph < brk_clampf(p_ps.gate_len, 0.1f, 0.9f) * per ? 1.0f : 0.0f;
        }
        gate_amp += (g - gate_amp) * 0.02f;
        mute_amp += ((p_mute ? 0.0f : 1.0f) - mute_amp) * 0.02f;   /* (-60 dB in 8 ms) */
        {
            float k = (1.0f / 32768.0f) * gate_amp * mute_amp * (p_vinyl && tape < 0.02f ? tape * 50.0f : 1.0f);
            out[i] = acc * k;
            if (duck_part)
                duck_part[i] = pa * k;
            if (send_echo)               /* the slices' throws, for the effects' delay and reverb */
                send_echo[i] = ea * k;
            if (send_verb)
                send_verb[i] = va * k;
        }
    }
    status.step = step;
    status.slice = v[cur].active ? v[cur].slice : -1;
    status.bar = bar;
    status.pos = v[cur].pos;
    status.pads = pads_now;
    status.playing = (uint8_t)playing;
    status.roll_div = (uint8_t)(roll_pad >= 0 ? p_ps.roll_div[roll_pad] % BRK_ROLL_DIVS : 0u);
    status.roll_n = (uint16_t)roll_n;
    status.roll_slice = roll_slice;
    status.tape = tape;
    status.gate = gate_amp;
    status.phase = step_in_len ? brk_clampf(step_age / (float)step_in_len, 0.0f, 1.0f) : 0.0f;
    if (p_bhalf || p_bdbl) {             /* (16 Dec 2026) the tempo's 16th: to_next is what is left of it, its length
                                          * the loop's (swing); NORMAL's step is the 16th, phase itself (no RAM spare
                                          * for a count of its own) */
        float l16 = 2.0f * sl * (((steps_total - 1u - pat_org) & 1u) ? 1.0f - sw : sw);
        status.phase16 = l16 > 0.0f ? brk_clampf(1.0f - to_next / l16, 0.0f, 1.0f) : 0.0f;
    } else
        status.phase16 = status.phase;
    status.key = K0->slice;
    status.key_lo = K0->lo;
    status.key_w = K0->w;
    status.key_phase = K0->slice >= 0 && K0->steps > 0.0f
                       ? brk_clampf(1.0f - K0->left / (K0->steps * bsl), 0.0f, 1.0f) : 0.0f;
    status.key_n = (uint16_t)K0->n;
    status.layer = K1->slice;
    status.layer_lo = K1->lo;
    status.layer_w = K1->w;
    status.layer_phase = K1->slice >= 0 && K1->steps > 0.0f
                         ? brk_clampf(1.0f - K1->left / (K1->steps * bsl), 0.0f, 1.0f) : 0.0f;
    status.layer_pos = lv[lcur].active ? lv[lcur].pos : -1.0f;
    status.half = -1;
    status.resets = (uint8_t)reset_seen;
    status.key_rev = (uint8_t)(v[cur].dir < 0.0f);
    status.bar16 = steps_total ? (int8_t)((steps_total - pat_org - 1u) & 15u) : (int8_t)-1;
    status.bar64 = steps_total ? (int8_t)((steps_total - pat_org - 1u) & 63u) : (int8_t)-1;
    status.pat_pos = steps_total ? (uint16_t)(steps_total - pat_org - 1u) : 0xFFFFu;
    status.play_pos = steps_total ? (uint16_t)(steps_total - 1u) : 0xFFFFu;
}

/* -------------------------------------------------------------- main loop --- */
BRK_COLD static void pattern_defaults(void)
{
    uint32_t i;
    for (i = 0; i < BRK_MAX_STEPS; i++) {
        pat[i].slice = BRK_NO_SLICE;
        pat[i].on = 1u;
        pat[i].pitch = 0;
        pat[i].flags = 0u;
        pat[i].ratchet = 1u;
        pat[i].prob = 100u;
    }
}

/* boot (and the tests): everything back to the start, the render's state too (call it with no render running) */
BRK_COLD void brk_init(void)
{
    rg_t[0] = rg_t[1] = rg_t[2] = rg_s[0] = rg_s[1] = rg_s[2] = 1.0f;   /* (BREAK MIX: every role as it is) */
    rg_km[0] = rg_km[1] = 0xFFFFFFFFu;
    rg_bb = 0u;
    pattern_defaults();
    v[0].active = v[1].active = lv[0].active = lv[1].active = 0u;
    v[0].loop = v[1].loop = lv[0].loop = lv[1].loop = 0u;
    step = -1;
    last_slice = -1;
    {
        uint32_t j;
        for (j = 0; j < 2u; j++) {
            kl[j].slice = -1;
            kl[j].pending = BRK_NO_SLICE;
            kl[j].pending_wait = -1.0f;
            kl[j].pitch = 0.0f;
            kl[j].n = 0u;
        }
    }
    bar = held_mask = pads_now = p_pads = 0u;
    frz_set = 0u;
    p_playing = 0;
    to_next = 0.0f;
    tape = gate_amp = 1.0f;
    roll_slice = -1;
    roll_arm = roll_tap = 0u;
    roll_pad = -1;
    roll_n = 0u;
    roll_gain = 1.0f;
    gate_pos = 0.0f;
    rat_count = 0u;
    sr_slice = -1;
    bc_tape = 1.0f;
    bc_tdec = 0.0f;
    step_pitch = 0.0f;
    steps_total = pat_org = 0u;
    rewind_seen = p_rewind;
    was_playing = 0;
    clk_cnt = 0u;
    clk_k = 12u;
    ev_cnt = 0u;
    hs_cnt = 0u;
    {
        brk_keyset_t d;
        uint32_t k;
        brk_keyset_defaults(&d);
        brk_slicefx_t f;
        for (k = 0; k < BRK_KEYS; k++)
            brk_keyset(k, &d);
        brk_slicefx_defaults(&f);
        for (k = 0; k < BRK_KEYS; k++)
            brk_slicefx(k, &f);
    }
    q_r = q_w;
    p_gen.complexity = 0.0f;
    p_gen.anchor = 0.7f;
    p_gen.roll = 0.3f;
    p_gen.fill = 0.5f;
    p_gen.phrase_bars = 4u;
    brk_padset_defaults(&p_ps);
}

BRK_COLD void brk_padset_defaults(brk_padset_t *p)
{
    p->roll_div[0] = 1u;                 /* the three roll pads: 1/8, 1/16, 1/32 */
    p->roll_div[1] = 2u;
    p->roll_div[2] = 3u;
    p->frz_len = 0u;
    p->gate_div = 1u;
    p->roll_level = 100u;
    p->rsv[0] = p->rsv[1] = 0u;
    p->roll_decay = 0.0f;
    p->roll_pitch = 0.0f;
    p->rev_speed = 1.0f;
    p->frz_pitch = 0.0f;
    p->half_speed = 0.5f;
    p->stop_beats = 1.0f;
    p->spin_steps = 1.0f;
    p->gate_len = 0.5f;
    p->rnd_amount = 1.0f;
    p->rnd_pitch = 0.0f;
}

BRK_COLD void brk_padset(const brk_padset_t *p) { p_ps = *p; }

BRK_COLD void brk_slicefx_defaults(brk_slicefx_t *f)
{
    f->type = SLX_OFF;
    f->amount = 50u;
    f->tone = 30u;
    f->level = 100u;
}

BRK_COLD void brk_slicefx(uint32_t slice, const brk_slicefx_t *f)
{
    slxword_t u;
    if (slice >= BRK_KEYS)
        return;
    u.f = *f;
    p_slx[slice] = u.w;                  /* one word */
}

void brk_sends(float *echo, float *verb)
{
    send_echo = echo;
    send_verb = verb;
}

BRK_COLD void brk_keyset_defaults(brk_keyset_t *k)
{
    k->len = 3u;                         /* one slice */
    k->pitch = 0;
    k->start = 0u;
    k->mode = KEY_LOOP;
}

BRK_COLD void brk_keyset(uint32_t key, const brk_keyset_t *k)
{
    keyword_t u;
    if (key >= BRK_KEYS)
        return;
    u.k = *k;
    p_keys[key] = u.w;                   /* one word: the render never sees half of it */
}

BRK_COLD void brk_set_break(const brk_break_t *b) { brk_now = b; }
BRK_COLD void brk_mute(int on) { p_mute = on; }
BRK_COLD void brk_guard(int32_t lo, int32_t hi)
{
    p_glo = lo;
    p_ghi = hi;
}
BRK_COLD void brk_swap_break(const brk_break_t *b) { p_swap = b; }
/* the render: the break waiting takes over, its voices start clean and it sounds again */
static const brk_break_t *swap_now(void)
{
    brk_now = p_swap;
    p_swap = 0;
    v[0].active = v[1].active = lv[0].active = lv[1].active = 0u;
    p_mute = 0;
    mute_amp = 1.0f;
    return brk_now;
}
/* (8 Dec 2026, FLEXOR: "que tous les changements de break soient très fluides ... qu'il n'y ait pas cette micro-coupure")
 * the break waiting for the loop's first step, written beside the old one in the same memory (the app's pcm_a): the
 * voices sounding go on, their places moved to the new break's start (the same samples read), none cut, no mute; a
 * voice whose place falls outside the new break stops (it was ending) */
BRK_COLD void brk_swap_at_loop(const brk_break_t *b) { p_swap_loop = b; }
int brk_swap_waiting(void) { return p_swap_loop != 0; }
BRK_COLD static const brk_break_t *swap_keep(float *po)
{
    const brk_break_t *o = brk_now, *b = p_swap_loop;
    float d = o && o->pcm && b->pcm ? (float)(o->pcm - b->pcm) : 0.0f, len = (float)b->len;
    uint32_t k;
    p_swap_loop = 0;
    brk_now = b;
    p_spon = 0u;                         /* (9 Dec 2026: the split's DISPO off until the app has B written and pushes it) */
    for (k = 0; k < 2u; k++) {
        voice_t *x = &v[k];
        float op = x->pos;
        if (!x->active)
            continue;
        if (!o) {
            x->active = 0u;
            continue;
        }
        if (b->wr && p_playing && x == &v[cur]) {   /* (16 Dec 2026: a glide's, its second bar still to write: the
                                          * voice playing, as far into the old loop as it is, for carry_twin) */
            *po = o->len ? x->pos / (float)o->len : 0.0f;
        }
        x->pos += d;
        x->lo += d;
        x->hi += d;
        x->g_pos[0] += d;                /* (16 Dec 2026: KEEP LENGTH's grains the same samples too) */
        x->g_pos[1] += d;
        if (x->pos < 0.0f || x->pos >= len) {
            if (p_playing && x->wrap && !x->loop && x->amp_to > 0.0f && o->len && b->nslices) {
                int32_t s = 0;           /* (16 Dec 2026: running on round the loop, its place past the new break's
                                          * ends (come round ahead of the grid, or in a longer second bar): as far into
                                          * the new loop as it was into the old, on (the step's slice fades it out as
                                          * ever; none: carry_twin), never cut (a click, then the new slice's first
                                          * samples, often silent: 2 ms of nothing; SPLIT at 230 HALF) */
                x->pos = op / (float)o->len * len;
                if (x->pos >= len)
                    x->pos = len - 1.0f;
                if (x->pos < 0.0f)
                    x->pos = 0.0f;
                while ((uint32_t)s + 1u < b->nslices && (float)b->slice[s + 1] <= x->pos)
                    s++;
                x->slice = s;
                x->lo = (float)b->slice[s];
                x->hi = x->dir > 0.0f ? len : (float)b->slice[s + 1];
                x->g_pos[0] = x->g_pos[1] = x->pos;
            } else
                x->active = 0u;
        }
        if (x->lo < 0.0f)                /* (16 Dec 2026: its slice the old break's, begun before the new one's start or
                                          * ending past its end (the old first bar longer): within the new break, round
                                          * it at its ends, never reading before it (silence) or past it */
            x->lo = 0.0f;
        if (x->hi > len)
            x->hi = len;
        if (x->active && x->slice >= (int32_t)b->nslices) {   /* (16 Dec 2026: its slice the old break's, past the new
                                          * one's last (more slices before): the new one's at its place, so a FREEZE,
                                          * REVERSE or roll on it (HALF holding the sequencer) has a slice of this break,
                                          * not one past its end (a loop 2^32 samples long: silence) */
            int32_t s = 0;
            while ((uint32_t)s + 1u < b->nslices && (float)b->slice[s + 1] <= x->pos)
                s++;
            x->slice = s;
        }
    }
    lv[0].active = lv[1].active = 0u;
    if (roll_slice >= 0 && !roll_tap && p_playing) {   /* (a roll held across: its slice and place the old break's,
                                          * whose second bar the new one's overwrites, silent meanwhile (brk_guard):
                                          * caught again on the new break's first step) */
        roll_slice = -1;
        roll_arm = 1u;
    }
    return brk_now;
}
const brk_break_t *brk_get_break(void) { return brk_now; }
BRK_COLD void brk_play(int on)
{
    if (on && !p_playing)
        p_reset++;                       /* play starts at the pattern's first step */
    p_playing = on ? 1 : 0;
}
BRK_COLD void brk_reset(void) { p_reset++; }
BRK_COLD void brk_rewind(void) { p_rewind++; }
BRK_COLD void brk_tempo(float bpm) { p_tempo = brk_clampf(bpm, 40.0f, 300.0f); }
BRK_COLD void brk_half_time(int on) { p_bhalf = (on & 1) != 0; p_bslow = (on & 3) == 1; p_bdbl = (on & 3) == 2; dbl_p = 0u; }
float brk_get_tempo(void) { return p_tempo; }
BRK_COLD void brk_pitch(float st) { p_pitch = brk_clampf(st, -24.0f, 24.0f); }
BRK_COLD void brk_half_master(int on) { p_half_mt = on != 0; }
BRK_COLD void brk_vinyl(int on) { p_vinyl = on != 0; }

BRK_COLD void brk_pitch_mode(int keep_length, float grain_ms)
{
    p_grain = brk_clampf(grain_ms, 10.0f, 80.0f) * ((float)BRK_SR / 1000.0f);
    p_keep = keep_length != 0;
}
BRK_COLD void brk_split_disp(int on, uint32_t mask, float lv) { p_spon = (uint8_t)(on != 0); p_spm = mask; p_splv = lv; }
BRK_COLD void brk_swing(float s) { p_swing = brk_clampf(s, 0.5f, 0.75f); }
BRK_COLD void brk_gate(float g) { p_gate = brk_clampf(g, 0.05f, 1.0f); }
BRK_COLD void brk_snap(float slices) { p_snap = brk_clampf(slices, 0.0f, 16.0f); }
BRK_COLD void brk_gen(const brk_gen_t *g) { p_gen = *g; }
BRK_COLD void brk_chaos(uint32_t packed) { p_chaos = packed; }
BRK_COLD void brk_chaos2(uint32_t packed) { p_chaos2 = packed; }
BRK_COLD void brk_chaos_peek(uint32_t st, brk_step_t *io)
{
    const brk_break_t *b = brk_now;
    uint32_t n, ratch;
    int32_t s;
    int rev, cut;
    float dp = 0.0f, pitch;
    if (!b || !io->on || !b->nslices)
        return;
    n = loop_steps(b);
    s = io->slice >= 0 ? io->slice : follow_slice(b, ch_mathq(st % n, n, bar));
    if (s < 0)
        return;                          /* (no slice starts here: the step stays as it is) */
    rev = (io->flags & STEP_REVERSE) != 0u;
    cut = (io->flags & STEP_CUT) != 0u;
    ratch = io->ratchet ? io->ratchet : 1u;
    pitch = (float)io->pitch;
    ch_apply(b, st % n, n, bar, &s, &rev, &ratch, &dp, &pitch, &cut);
    io->slice = (int8_t)s;
    io->flags = (uint8_t)((rev ? STEP_REVERSE : 0u) | (cut ? STEP_CUT : 0u));
    io->ratchet = (uint8_t)(ratch > 4u ? 4u : ratch);
    io->pitch = (int8_t)(pitch > 24.0f ? 24 : pitch < -24.0f ? -24 : (int32_t)pitch);
}

/* LOAF BREAKER (0.9.75): the break's Slice Map, heard: CHOPPAH's mc_auto_roles (MATHCORE, MM-SM, MPL-2.0, Laurens
 * Profittlich), the same rules. The first 60 ms of each slice through three bands: a low one (under ~120 Hz, a kick's
 * body), a middle one (~250 Hz .. 4 kHz, a snare's body and crack), a high one (over ~7 kHz, hats). Loud low: KICK;
 * loud middle (less low): SNARE; quiet and mostly high: HAT; other hits with something in them: PERC. KICK, SNARE and
 * HAT each get their likeliest slice at the least; the same audio, the same map */
static float ch_onepole(float hz, uint32_t rate) { return 1.0f - brk_exp2f_c(-9.0647f * hz / (float)rate); }
BRK_COLD void brk_auto_roles(brk_break_t *b)
{
    float lo[BRK_MAX_SLICES], mid[BRK_MAX_SLICES], hr[BRK_MAX_SLICES], en[BRK_MAX_SLICES];
    float mxl = 0.0f, mxm = 0.0f, mxh = 0.0f, mxe = 0.0f, a_l, a_m1, a_m2, a_h;
    uint32_t n, s, i, best[3] = {0u, 0u, 0u};
    float bs[3] = {-1.0f, -1.0f, -1.0f};
    uint8_t *roles;
    if (!b)
        return;
    roles = b->roles;
    for (s = 0; s < BRK_MAX_SLICES; s++)
        roles[s] = 0u;
    if (!b->pcm || !b->nslices || !b->rate)
        return;
    n = b->nslices < BRK_MAX_SLICES ? b->nslices : BRK_MAX_SLICES;
    a_l = ch_onepole(120.0f, b->rate);
    a_m1 = ch_onepole(250.0f, b->rate);
    a_m2 = ch_onepole(4000.0f, b->rate);
    a_h = ch_onepole(7000.0f, b->rate);
    for (s = 0; s < n; s++) {
        uint32_t z = b->slice[s + 1], w = b->rate * 3u / 50u;
        float l1 = 0.0f, m1 = 0.0f, m2 = 0.0f, h1 = 0.0f, el = 0.0f, em = 0.0f, eh = 0.0f, et = 0.0f;
        if (z > b->slice[s] + w)
            z = b->slice[s] + w;
        if (z > b->len)
            z = b->len;
        for (i = b->slice[s]; i < z; i++) {
            float x = (float)b->pcm[i] * (1.0f / 32768.0f), m, h;
            l1 += (x - l1) * a_l;
            m1 += (x - m1) * a_m1;
            m2 += (x - m2) * a_m2;
            h1 += (x - h1) * a_h;
            m = m2 - m1;
            h = x - h1;
            el += l1 * l1;
            em += m * m;
            eh += h * h;
            et += x * x;
        }
        lo[s] = el;
        mid[s] = em;
        en[s] = et;
        hr[s] = et > 1e-9f ? eh / et : 0.0f;
        if (et > mxe)
            mxe = et;
    }
    for (s = 0; s < n; s++) {            /* (the band maxima over the slices with a hit in them) */
        if (en[s] < 0.015f * mxe)
            continue;
        if (lo[s] > mxl)
            mxl = lo[s];
        if (mid[s] > mxm)
            mxm = mid[s];
        if (hr[s] > mxh)
            mxh = hr[s];
    }
    if (mxe <= 1e-9f || mxl <= 0.0f || mxm <= 0.0f || mxh <= 0.0f)
        return;                          /* (silence: no roles) */
    for (s = 0; s < n; s++) {
        float nk = lo[s] / mxl, ns = mid[s] / mxm, nh = hr[s] / mxh, sc[3];
        uint32_t r;
        if (en[s] < 0.015f * mxe)
            continue;
        sc[0] = nk - 0.5f * ns;          /* (the likeliness of each, for the best of each) */
        sc[1] = ns - 0.7f * nk;
        sc[2] = nh - 0.6f * (nk > ns ? nk : ns);
        for (r = 0; r < 3u; r++)
            if (sc[r] > bs[r]) {
                bs[r] = sc[r];
                best[r] = s;
            }
        if (nk >= 0.45f && nk >= 0.8f * ns)
            roles[s] |= 1u << BRK_ROLE_KICK;
        if (ns >= 0.5f && ns > nk)
            roles[s] |= 1u << BRK_ROLE_SNARE;
        if (!roles[s] && nh >= 0.6f && nk < 0.3f && ns < 0.5f)
            roles[s] |= 1u << BRK_ROLE_HAT;
        if (!roles[s] && en[s] >= 0.08f * mxe)
            roles[s] |= 1u << BRK_ROLE_PERC;   /* (a ghost note, a tom, a rim: something to play) */
    }
    for (s = 0; s < 3u; s++)             /* (each of the three at least once) */
        if (bs[s] > -1.0f)
            roles[best[s]] |= (uint8_t)(1u << s);
    for (s = 0; s < n; s++)              /* (PERC empty: the snares' quieter hits do) */
        if (roles[s] & 1u << BRK_ROLE_PERC)
            return;
    for (s = 0; s < n; s++)
        if (roles[s] & 1u << BRK_ROLE_SNARE && s != best[1])
            roles[s] |= 1u << BRK_ROLE_PERC;
}
BRK_COLD void brk_seed(uint32_t seed) { rng = seed ? seed : 1u; }
BRK_COLD void brk_step_set(uint32_t i, const brk_step_t *s)
{
    if (i < BRK_MAX_STEPS)
        pat[i] = *s;
}
BRK_COLD void brk_step_get(uint32_t i, brk_step_t *s)
{
    if (i < BRK_MAX_STEPS)
        *s = pat[i];
}

BRK_COLD void brk_key(int slice, int down)
{
    if (q_w - q_r >= QLEN)
        return;                          /* full: the press is dropped rather than a queue overrun */
    q[q_w % QLEN].slice = (int8_t)slice;
    q[q_w % QLEN].down = (uint8_t)(down != 0);
    __asm__ volatile("" ::: "memory");   /* the event before its index */
    q_w++;
}

uint32_t brk_pads_held(void) { return p_pads; }
void brk_pads_off(uint32_t mask) { p_pad_off = mask; }
void brk_half(int h) { (void)h; }        /* RAJZEFIBER: the split's half, gone in LOAF BREAKER 0.9.73: kept for the app */
int brk_get_half(void) { return -1; }
BRK_COLD void brk_pad(int pad, int down)
{
    if (pad < 0 || pad >= BRK_NPADS)
        return;
    if (down)
        p_pads |= 1u << pad;
    else
        p_pads &= ~(1u << pad);
}

BRK_COLD void brk_randomize(void)
{
    const brk_break_t *b = brk_now;
    uint32_t i, n;
    if (!b)
        return;
    n = loop_steps(b);
    for (i = 0; i < n; i++) {
        uint32_t in_bar = i % BRK_STEPS_PER_BAR;
        int32_t f = follow_slice(b, i);
        if (in_bar % 4u == 0u)           /* the beats keep the loop's own slices */
            pat[i].slice = (int8_t)(f >= 0 ? f : BRK_NO_SLICE);
        else
            pat[i].slice = (int8_t)(brk_rand(&rng) % b->nslices);
        pat[i].on = 1u;
    }
}

void brk_status(brk_status_t *st) { *st = status; }
uint32_t brk_play_n(void) { return steps_total ? steps_total - 1u : 0xFFFFFFFFu; }
uint32_t brk_renders(void) { return n_renders; }

uint32_t brk_clock_ticks(uint16_t *off, uint32_t max)
{
    uint32_t i, n = clk_cnt < max ? clk_cnt : max;
    for (i = 0; i < n; i++)
        off[i] = clk_off[i];
    return n;
}

uint32_t brk_step_events(uint16_t *off, uint8_t *idx, uint32_t max)
{
    uint32_t i, n = ev_cnt < max ? ev_cnt : max;
    for (i = 0; i < n; i++) {
        off[i] = ev_off[i];
        idx[i] = ev_idx[i];
    }
    return n;
}

uint16_t brk_step_abs(uint32_t i)       /* (15 Dec 2026: the render's steps are the last ev_cnt begun, one after another) */
{
    return (uint16_t)(steps_total - ev_cnt + i);
}

uint32_t brk_hit_events(uint16_t *off, uint8_t *role, uint32_t max)
{
    uint32_t i, n = hs_cnt < max ? hs_cnt : max;
    for (i = 0; i < n; i++) {
        off[i] = hs_off[i];
        role[i] = hs_role[i];
    }
    return n;
}

static float sync_err;                   /* (brk_sync_err: the last beat's distance) */
float brk_sync_err(void) { return sync_err; }
BRK_COLD void brk_sync(uint32_t n16, float age)
{
    float sl = step_len(), len, pos, err;
    if (!p_playing || !steps_total || !step_in_len)
        return;
    len = (float)(p_bdbl ? 2u * step_in_len : step_in_len);   /* (DOUBLE: step_in_len half the 16th) */
    pos = (len - to_next) / len;         /* where the loop is in its 16th (number steps_total - 1 since its start) */
    err = (float)(int32_t)(steps_total - 1u - n16) + pos - age / sl;   /* > 0: the loop is ahead (the counts taken
                                          * apart as integers first: as floats, past 2^18 16ths, ~4 h at 174 BPM, the
                                          * 16th's fraction lost its bits and the clock's correction shook the steps
                                          * by up to 3 ms after a day) */
    sync_err = err;
    if (err > 1.5f || err < -1.5f) {     /* far off (a start missed, a tempo jump): the next step is the clock's */
        uint32_t n = loop_steps(brk_now);
        uint32_t want = n16 + (uint32_t)(age / sl) + 1u;   /* the 16th that begins next */
        step = (int32_t)((want - pat_org + n - 1u) % n);   /* on_step's +1 makes it want's place in the pattern
                                          * (counted from the pattern's start) */
        steps_total = want;              /* and the ++ after it makes the count want + 1 (number want playing) */
        to_next = 1.0f;
        clk_k = 12u;
        return;
    }
    to_next += err * sl * 0.3f;          /* near: eased, a third of the way each 8th the app hands (3 Dec 2026: each
                                          * beat before) */
    if (to_next < 1.0f)
        to_next = 1.0f;
}
uint32_t brk_step_len_samples(void) { return (uint32_t)step_len(); }
