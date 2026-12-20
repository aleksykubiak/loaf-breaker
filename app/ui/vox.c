/* SPDX-License-Identifier: MPL-2.0 */
/* RAJZEFIBER: the VOX's two pages (its loops and their engine: vloop.c, dsp/vox.c), where BABSZTYL's bass had them.
 *   VOX (PG_BSEQ, SEQ): the loops. ALGORITHM the loop (playing: at the next bar), K1 PITCH, K2 the loop's LEVEL, K3 its
 *     GATE, K4 the VOX fader; REC the VOX on / off, SEL + REC the loop's settings back. White keys 1-4 its slices, held
 *     (each beat that slice), 5-8 the same backwards, 9-16 the loops 1-8; the black keys their functions. SEQ held +
 *     white key 1-8 picks a loop from any page (back there after). SEQ again: VOX FX, the black keys' targets (K1
 *     REVERSE, K2 FREEZE, K3 HALF, K4 GATE, SELECT RANDOM: BREAK, VOX or BOTH), as KILL BREAK's; SEQ again: HOME.
 *   VOX ORDER (PG_BEDIT, EDIT): the loop's four beats, K1-K4 each one of its slices (R: backwards) or a rest;
 *     PRESETS an order; ALGORITHM the loop; the keys as on HOME. */

#define BS_KEYS 0xFFFFu                  /* (the white keys' bits the VOX takes on its SEQ) */
static int32_t tab(int32_t x, const char *s, int on);   /* (main.c) */
static void kfx_open(int on);            /* (main.c) */
static float lvl_step(int32_t d);        /* (main.c) */
#define IS_KFX() (ui.page == PG_FX && ui.fx_focus >= BRK_FX_SLOTS)   /* (main.c's: none reached any more) */

static struct {
    uint8_t stab;                        /* SEQ's tab: 0 the LOOPS, 1 VOX FX, 2 USB (18 Dec: ui/usb.c) */
    uint8_t rec;                         /* (unused: REC is the VOX's on / off) */
    uint8_t key;                         /* the white key held, its index + 1 (0: none) */
    uint8_t seq_down, seq_used, seq_back, seq_from;   /* SEQ held: what it did, where it came from */
    uint32_t beats_seen, frame_t;
} bs = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};

static const char *const VT_NAME[VT_N] = {"REVERSE", "FREEZE", "HALF", "GATE", "RANDOM"};
static const char *const VTT_NAME[VTT_N] = {"BREAK", "VOX", "BOTH"};
#define VX_ORD_PRESETS 8u
static const uint8_t VX_ORD_PRE[VX_ORD_PRESETS][4] = {
    {0u, 0u, 0u, 0u}, {1u, 0u, 0u, 0u}, {1u, 0u, 2u, 0u}, {1u, 2u, 3u, 4u},
    {1u, 1u, 1u, 1u}, {1u, 3u, 2u, 4u}, {4u, 3u, 2u, 1u}, {1u | VO_REV, 0u, 0u, 0u}};
static const char *const VX_ORD_PNAME[VX_ORD_PRESETS] = {"KEYS ONLY", "PART 1 EACH BAR", "1 AND 2", "1 2 3 4",
                                                         "1 EVERY BEAT", "1 3 2 4", "BACKWARDS", "1 REVERSED"};

static uint32_t bs_len(const char *t)
{
    uint32_t n = 0u;
    while (t[n])
        n++;
    return n;
}
static int bs_page_n(uint32_t p) { return p == PG_BSEQ || p == PG_BEDIT; }
static int bs_page(void) { return bs_page_n(ui.page); }
static void bs_dirty(void) { set_dirty = 1u; }
static vx_cfg_t *bs_cfg(void) { return &vxs.c[vxs.sel < VX_N ? vxs.sel : 0u]; }

static void bs_line_text(uint32_t n, char *t)   /* 0..7 -> "VOX 3" */
{
    t[0] = 0;
    text_cat(t, "VOX ");
    int_text((int32_t)(n % VX_N) + 1, t + bs_len(t));
}

static void bs_open(uint32_t pg)
{
    ui.page = (uint8_t)pg;
    ui.redraw |= RG_HEAD | RG_WAVE | RG_BLOCKS | RG_FOOT;
    page_say();
}

static void bs_pick(uint32_t n)          /* a loop selected: playing, at the next bar; stopped, at once */
{
    char t[16];
    if (n >= vx_n)                       /* (20 Dec: the one bank's items only) */
        return;
    vxs.sel = (uint8_t)n;
    bs_line_text(n, t);
    if (!playing_now()) {
        vx_play = (uint8_t)n;
        app_say(t, n < vx_n ? vx_name(n) : "EMPTY: SEND ONE (VOX PAGE)");
    } else
        app_say(t, vx_play == n ? "PLAYING" : "AT THE NEXT BAR");
    bs_dirty();
    ui.redraw |= RG_HEAD | RG_BLOCKS | RG_FOOT;
}

static void bs_order_text(uint32_t o, char *t)   /* an ORDER entry: "-", "2", "R3" */
{
    t[0] = 0;
    if (!(o & 7u)) {
        text_cat(t, "-");
        return;
    }
    if (o & VO_REV)
        text_cat(t, "R");
    int_text((int32_t)(o & 7u), t + bs_len(t));
}

/* the keys on the VOX's SEQ: white 1-4 its slices held, 5-8 backwards, 9-16 the loops; SEQ held: 1-8 the loops */
static void bs_live_key(uint32_t k)      /* (k: 0..7, the white key) */
{
    bs.key = (uint8_t)(k + 1u);
    vx_live = (int8_t)((k & 3u) | (k >= 4u ? VO_REV : 0u));
    vx_live_new = 1u;
    tut_lane++;                          /* (the TUTORIAL's THE VOX: slices played) */
    ui.redraw |= RG_FOOT | RG_BLOCKS;
}
static void bs_keys(uint32_t keys, uint32_t kdn, uint32_t kup, uint32_t btn)
{
    uint32_t i;
    if (btn & 1u << B_SEQ) {
        for (i = 0; i < 8u; i++)
            if (kdn >> WK[i] & 1u) {
                bs_pick(i);
                bs.seq_used = 1u;
            }
        return;
    }
    for (i = 0; i < 8u; i++)
        if (kdn >> WK[i] & 1u)
            bs_live_key(i);
    for (i = 8u; i < 16u; i++)
        if (kdn >> WK[i] & 1u)
            bs_pick(i - 8u);
    if (bs.key && kup >> WK[bs.key - 1u] & 1u) {   /* (let go: the part rings on, as a sample) */
        (void)keys;
        bs.key = 0u;
        vx_live = -1;
        ui.redraw |= RG_FOOT | RG_BLOCKS;
    }
}
/* RAJZEFIBER (18 Dec, its owner: the white keys B-SAMPL's, the black ones A-SAMPL's (the break), "the same order"):
 * the white keys from F on every page where they played slices: 1 KILL B, 2-5 B1-B4 (its parts, on each quarter while
 * held), 6 B ROLL 1/16, 7 B REVERSE, 8 B DUB (into the DUB pad's delay), 9 B HALF, 10 RISE, 11 DROP (as the black
 * keys'), then 12 B ROLL 1/8, 13 KILL BOTH,
 * 14 held: B1-B4 backwards, 15 / 16 the sample before / after. wb_fx: its effects held (vx_fx's bits), wb_kill: KILL
 * B (bit 0) and KILL BOTH (bit 1) pressed and held, for main.c's KILL */
static uint8_t wb_fx, wb_kdn, wb_kheld, wb_act;   /* (wb_act: RISE bit 0, DROP bit 1, pressed) */
static void bs_bank_turn(int32_t d);
static void wb_keys(uint32_t keys, uint32_t kdn, uint32_t kup, uint32_t btn)
{
    static const uint8_t FXK[5] = {5u, 6u, 7u, 8u, 11u};   /* (white key index -> its VXF bit below) */
    static const uint8_t FXB[5] = {VXF_R16, VXF_REV, VXF_DUB, VXF_HLF, VXF_R8};   /* (8: B DUB, FREEZE before; 10, 11:
                                          * RISE and DROP, GATE and FILTER before, 18 Dec) */
    uint32_t i, fx = 0u;
    if (btn & 1u << B_SEQ) {             /* (SEQ held: keys 1-8 the samples, as ever) */
        for (i = 0; i < 8u; i++)
            if (kdn >> WK[i] & 1u) {
                bs_pick(i);
                bs.seq_used = 1u;
            }
        return;
    }
    for (i = 0; i < 4u; i++)
        if (kdn >> WK[1u + i] & 1u)
            bs_live_key(i + (keys >> WK[13] & 1u ? 4u : 0u));
    if (kdn >> WK[14] & 1u)
        bs_bank_turn(-1);
    if (kdn >> WK[15] & 1u)
        bs_bank_turn(1);
    wb_act = (uint8_t)((kdn >> WK[9] & 1u) | (kdn >> WK[10] & 1u) << 1);
    for (i = 0; i < 5u; i++)
        if (keys >> WK[FXK[i]] & 1u)
            fx |= FXB[i];
    if (fx != wb_fx)
        ui.redraw |= RG_FOOT | RG_BLOCKS;
    wb_fx = (uint8_t)fx;
    wb_kdn = (uint8_t)((kdn >> WK[0] & 1u) | (kdn >> WK[12] & 1u) << 1);
    wb_kheld = (uint8_t)((keys >> WK[0] & 1u) | (keys >> WK[12] & 1u) << 1);
    if (bs.key) {                        /* (its part key let go: another still held, or none) */
        uint32_t k = (bs.key - 1u) & 3u;
        if (!(keys >> WK[1u + k] & 1u)) {
            bs.key = 0u;
            vx_live = -1;
            for (i = 0; i < 4u; i++)
                if (keys >> WK[1u + i] & 1u) {
                    bs.key = (uint8_t)(i + 1u);
                    vx_live = (int8_t)(i | (keys >> WK[13] & 1u ? VO_REV : 0u));
                }
            ui.redraw |= RG_FOOT | RG_BLOCKS;
        }
    }
    (void)kup;
}
static void bs_keys_any(uint32_t kdn, uint32_t btn)   /* SEQ held + white key 1-8 from another page */
{
    uint32_t i;
    if (!(btn & 1u << B_SEQ) || ui.page == PG_BSEQ)
        return;
    for (i = 0; i < 8u; i++)
        if (kdn >> WK[i] & 1u) {
            bs_pick(i);
            bs.seq_used = 1u;
        }
}

static void bs_rec_toggle(void)          /* REC on the VOX's SEQ: the VOX on / off */
{
    vxs.on ^= 1u;
    app_say("VOX", vxs.on ? "ON" : "OFF");
    bs_dirty();
    ui.redraw |= RG_HEAD | RG_BLOCKS | RG_FOOT;
}
static void bs_clear(void)               /* SEL + REC: the loop's settings as they came */
{
    char t[16];
    vx_cfg_default(bs_cfg());
    bs_line_text(vxs.sel, t);
    app_say(t, "ORDER, LEVEL, GATE RESET");
    bs_dirty();
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}
static int8_t bs_clip = -1;              /* SEL + SEQ: the loop copied (-1: none) */
static void bs_copy_paste(void)          /* SEL + SEQ: a loop's ORDER, LEVEL and GATE copied; on another, pasted */
{
    char t[24];
    if (bs_clip < 0 || bs_clip == (int8_t)vxs.sel) {
        bs_clip = (int8_t)vxs.sel;
        t[0] = 0;
        text_cat(t, "COPIED ");
        bs_line_text(vxs.sel, t + bs_len(t));
        app_say(t, "PICK ANOTHER, SEL + SEQ");
        return;
    }
    vxs.c[vxs.sel % VX_N] = vxs.c[(uint32_t)bs_clip % VX_N];
    t[0] = 0;
    text_cat(t, "PASTED > ");
    bs_line_text(vxs.sel, t + bs_len(t));
    app_say(t, "SEL + SAVE KEEPS IT");
    bs_clip = -1;
    bs_dirty();
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}
static void bs_bank_turn(int32_t d)
{
    uint32_t n = vx_n;
    if (!n)
        return;
    if (vxs.sel >= n)
        bs_pick(d > 0 ? 0u : n - 1u);
    else
        bs_pick((vxs.sel + n + (uint32_t)(d > 0 ? 1 : -1)) % n);
}
static void bs_bank_preset(int32_t d) { bs_bank_turn(d); }

/* SEL + K1-K4 on any page (BABSZTYL's bass knobs there): PITCH, the loop's GATE and LEVEL, the VOX fader; HOME's K4
 * PITCH too */
static const char *const BS_LIVE_N[4] = {"VOX PITCH", "VOX GATE", "VOX LEVEL", "VOX FADER"};
static const char *bs_live_name(uint32_t i) { return BS_LIVE_N[i & 3u]; }
static void bs_live_value(uint32_t i, char *t)
{
    t[0] = 0;
    if ((i & 3u) == 0u) {
        if (vxs.pitch > 0)
            text_cat(t, "+");
        int_text(vxs.pitch, t + bs_len(t));
        text_cat(t, " ST");
    } else if ((i & 3u) == 1u) {
        int_text(bs_cfg()->gate, t);
        text_cat(t, " %");
    } else if ((i & 3u) == 2u) {
        int_text(bs_cfg()->level, t);
        text_cat(t, " %");
    } else
        pct_text(vxs.vol, t);
}
static void bs_live(uint32_t i, int32_t d)
{
    char t[16];
    vx_cfg_t *c = bs_cfg();
    if ((i & 3u) == 0u) {
        int32_t v = vxs.pitch + (d > 0 ? 1 : -1);
        vxs.pitch = (int8_t)(v < -12 ? -12 : v > 12 ? 12 : v);
    } else if ((i & 3u) == 1u) {
        int32_t v = (int32_t)c->gate + d * 5;
        c->gate = (uint8_t)(v < 5 ? 5 : v > 100 ? 100 : v);
    } else if ((i & 3u) == 2u) {
        int32_t v = (int32_t)c->level + d * 2;
        c->level = (uint8_t)(v < 0 ? 0 : v > 100 ? 100 : v);
    } else
        vxs.vol = knob_f(vxs.vol, d, lvl_step(d), 0.0f, 1.0f);
    bs_dirty();
    bs_live_value(i, t);
    app_say(bs_live_name(i), t);
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}

static void bs_tgt_turn(uint32_t t, int32_t d)   /* VOX FX: a black key's target */
{
    t %= VT_N;
    vxs.tgt[t] = (uint8_t)((vx_tgt(t) + VTT_N + (uint32_t)(d > 0 ? 1 : -1)) % VTT_N);
    vx_push();
    app_say(VT_NAME[t], VTT_NAME[vx_tgt(t)]);
    bs_dirty();
}

/* a knob on the two pages (input): 1 taken (SEL held: SEL's own, everywhere) */
static int bs_enc(int k, int32_t d, uint32_t btn)
{
    vx_cfg_t *c = bs_cfg();
    if (btn & 1u << B_SEL || !bs_page())
        return 0;
    if (ui.page == PG_BSEQ && bs.stab == 2u)   /* (USB: its own knobs) */
        return us_enc(k, d);
    if (k == EN_ALGO) {                  /* the loop, on both */
        bs_bank_turn(d);
        return 1;
    }
    if (ui.page == PG_BSEQ) {
        if (bs.stab) {                   /* VOX FX: K1-K4 REVERSE, FREEZE, HALF, GATE; SELECT RANDOM */
            if (k >= EN_K1 && k <= EN_K4)
                bs_tgt_turn((uint32_t)(k - EN_K1), d);
            else if (k == EN_SELECT)
                bs_tgt_turn(VT_RND, d);
            else
                return 0;
        } else if (k == EN_K1)
            bs_live(0u, d);
        else if (k == EN_K2)
            bs_live(2u, d);
        else if (k == EN_K3)
            bs_live(1u, d);
        else if (k == EN_K4)
            bs_live(3u, d);
        else
            return 0;                    /* (PRESETS: the pattern, as everywhere) */
        ui.redraw |= RG_BLOCKS | RG_FOOT;
        return 1;
    }
    if (k >= EN_K1 && k <= EN_K4) {      /* ORDER: the beat's slice: -, 1..n, R1..Rn */
        uint32_t b = (uint32_t)(k - EN_K1), ns = vx_loop(vxs.sel) ? vx_loop(vxs.sel)->nslices : 4u, o = c->ord[b], idx;
        char t[8], h[8] = "BEAT ";
        ns = ns > 4u ? 4u : ns;
        idx = !(o & 7u) ? 0u : (o & VO_REV ? ns : 0u) + (o & 7u);   /* (0 -, 1..ns, ns+1..2ns reversed) */
        idx = (idx + 2u * ns + 1u + (uint32_t)(d > 0 ? 1 : -1)) % (2u * ns + 1u);
        c->ord[b] = (uint8_t)(!idx ? 0u : idx <= ns ? idx : (idx - ns) | VO_REV);
        bs_order_text(c->ord[b], t);
        int_text((int32_t)b + 1, h + 5);
        app_say(h, t);
    } else if (k == EN_PRESET) {         /* an ORDER */
        uint32_t i, cur = 0u;
        for (i = 0; i < VX_ORD_PRESETS; i++)
            if (!memcmp(c->ord, VX_ORD_PRE[i], 4u))
                cur = i;
        cur = (cur + VX_ORD_PRESETS + (uint32_t)(d > 0 ? 1 : -1)) % VX_ORD_PRESETS;
        memcpy(c->ord, VX_ORD_PRE[cur], 4u);
        app_say("ORDER", VX_ORD_PNAME[cur]);
    } else
        return 0;
    bs_dirty();
    ui.redraw |= RG_HEAD | RG_BLOCKS | RG_FOOT;
    return 1;
}

static void bs_poll(uint32_t now)        /* each frame: the screen follows the beats */
{
    if (vx_beats_n != bs.beats_seen) {
        bs.beats_seen = vx_beats_n;
        if (bs_page())
            ui.redraw |= RG_BLOCKS;
    }
    if (bs_page() && now - bs.frame_t >= 60u && playing_now()) {
        bs.frame_t = now;
        ui.redraw |= RG_BLOCKS;
    }
}

/* the foot's names and values */
static const char *bs_kname(int i)
{
    static const char *const SEQ_N[4] = {"PITCH", "LEVEL", "GATE", "FADER"};
    static const char *const ORD_N[4] = {"BEAT 1", "BEAT 2", "BEAT 3", "BEAT 4"};
    if (ui.page == PG_BSEQ)
        return bs.stab == 2u ? us_kname(i) : bs.stab ? VT_NAME[i & 3] : SEQ_N[i & 3];
    return ORD_N[i & 3];
}
static void bs_value(int i, char *t)
{
    static const uint8_t SEQ_LIVE[4] = {0u, 2u, 1u, 3u};
    t[0] = 0;
    if (ui.page == PG_BSEQ && bs.stab == 2u)
        us_value(i, t);
    else if (ui.page == PG_BSEQ && bs.stab)
        text_cat(t, VTT_NAME[vx_tgt((uint32_t)i & 3u)]);
    else if (ui.page == PG_BSEQ)
        bs_live_value(SEQ_LIVE[i & 3], t);
    else
        bs_order_text(bs_cfg()->ord[i & 3], t);
}
static float bs_norm(int i)
{
    if (ui.page != PG_BSEQ || bs.stab)
        return -1.0f;
    return i == 0 ? (float)(vxs.pitch + 12) / 24.0f : i == 1 ? (float)bs_cfg()->level * 0.01f
         : i == 2 ? (float)bs_cfg()->gate * 0.01f : vxs.vol;
}
static void bs_say(char *t)              /* the header's part */
{
    bs_line_text(vxs.sel, t + bs_len(t));
    text_cat(t, ui.page == PG_BEDIT ? " ORDER" : bs.stab == 2u ? " USB" : bs.stab ? " FX" : "");
}
static void bs_tabs(int32_t x)
{
    if (ui.page == PG_BEDIT) {
        x = tab(x, "ORDER", 1);
        return;
    }
    x = tab(x, "LOOPS", !bs.stab);
    x = tab(x, "VOX FX", bs.stab == 1u);
    x = tab(x, "USB", bs.stab == 2u);
    x = tab(x, vxs.on ? "ON" : "OFF", vxs.on);
}
static void bs_black_names(void) {}

/* the loop's waveform in four slices (rows y0..y0+h), the beat playing lit, the slice sounding's place */
static void bs_wave(const vox_loop_t *l, int32_t y0, int32_t h, int32_t top)
{
    uint32_t x, ns = l ? l->nslices : 4u, px0 = 0u, pxw = 1u;
    float where;
    int sl = vox_playing(&where), live = playing_now();
    if (!l) {
        cv_text(60, y0 - top + h / 2 - 6, &FONT_T, "NO SAMPLE HERE YET", C_DIM);
        return;
    }
    if (sl >= 0 && (uint32_t)sl < ns) {
        px0 = l->slice[sl] * 232u / l->len;
        pxw = (l->slice[sl + 1] - l->slice[sl]) * 232u / l->len;
    }
    for (x = 0; x < 232u; x++) {
        uint32_t s = x * l->len / 232u, e = (x + 1u) * l->len / 232u, j, pk = 0u, slice = 0u;
        uint16_t col;
        int32_t a;
        while (slice + 1u < ns && s >= l->slice[slice + 1u])
            slice++;
        for (j = s; j < e; j += (e - s) / 6u + 1u) {   /* (a few samples a column: the screen's cache) */
            int32_t v = vox_sample_at(l, j);
            uint32_t m = (uint32_t)(v < 0 ? -v : v);
            pk = m > pk ? m : pk;
        }
        a = (int32_t)(pk * (uint32_t)(h / 2 - 1) / 32768u);
        col = slice & 1u ? RGB(120, 120, 140) : RGB(170, 150, 110);
        if (live && (int)slice == sl)
            col = (float)(x - px0) < where * (float)pxw ? C_WHITE : C_HI;
        cv_rect(4 + (int32_t)x, y0 - top + h / 2 - a, 1, 2 * a + 1, col);
    }
    for (x = 1u; x < ns; x++)            /* (the slices' edges) */
        cv_rect(4 + (int32_t)(l->slice[x] * 232u / l->len), y0 - top, 1, h, RGB(60, 60, 70));
}

static void bs_seq_band(int32_t top)
{
    const vox_loop_t *l = vx_loop(vxs.sel);
    brk_status_t st;
    uint32_t i;
    char t[40];
    if (bs.stab == 2u) {
        us_band(top);
        return;
    }
    brk_status(&st);
    for (i = 0; i < 8u; i++) {           /* eight of the bank's items, the one picked among them (20 Dec) */
        uint32_t w0 = vxs.sel < vx_n && vxs.sel >= 8u ? vxs.sel - 7u : 0u, it = w0 + i;
        int32_t x = 2 + (int32_t)i * 30, y = 46 - top;
        int sel = it == vxs.sel, play = st.playing && it == vx_play, empty = it >= vx_n;
        cv_rect(x, y, 28, 16, sel ? C_HI : C_BLOCK);
        t[0] = 0;
        int_text((int32_t)it + 1, t);
        cv_text(x + (28 - text_w(&FONT_T, t)) / 2, y + 2, &FONT_T, t, sel ? C_BLACK : empty ? C_DIM : C_WHITE);
        if (play)
            cv_rect(x, y + 16, 28, 2, C_AMB);
    }
    cv_text(4, 68 - top, &FONT_T, vx_name(vxs.sel), l ? C_WHITE : C_DIM);
    if (l) {                             /* (its length, in tenths of a second) */
        uint32_t ds = l->len * 10u / l->rate;
        t[0] = 0;
        int_text((int32_t)(ds / 10u), t);
        text_cat(t, ".");
        int_text((int32_t)(ds % 10u), t + bs_len(t));
        text_cat(t, " S");
        cv_text(236 - text_w(&FONT_T, t), 68 - top, &FONT_T, t, C_GRAY);
    }
    bs_wave(l, 86, 56, top);
    if (bs.stab == 1u) {                 /* VOX FX: the five targets */
        for (i = 0; i < VT_N; i++) {
            int32_t x = 2 + (int32_t)i * 47, y = 146 - top;
            cv_rect(x, y, 45, 26, C_BLOCK);
            cv_text(x + 3, y + 2, &FONT_XS, VT_NAME[i], C_GRAY);
            cv_text(x + 3, y + 13, &FONT_XS, VTT_NAME[vx_tgt(i)], vx_tgt(i) == VTT_BREAK ? C_DIM : C_HI);
        }
        cv_text(4, 176 - top, &FONT_XS, "K1-K4: REV FRZ HALF GATE  SELECT: RANDOM", C_DIM);
        return;
    }
    for (i = 0; i < 4u; i++) {           /* the ORDER, the beat playing lit */
        int32_t x = 4 + (int32_t)i * 58, y = 146 - top;
        int on = st.playing && vx_play == vxs.sel && vx_beat == i;
        bs_order_text(bs_cfg()->ord[i], t);
        cv_rect(x, y, 54, 18, on ? C_AMB : C_BLOCK);
        cv_text(x + (54 - text_w(&FONT_T, t)) / 2, y + 2, &FONT_T, t, on ? C_BLACK : C_WHITE);
    }
    if (st.playing && vxs.sel != vx_play) {
        bs_line_text(vxs.sel, t);
        text_cat(t, " AT THE NEXT BAR");
        cv_text(4, 170 - top, &FONT_XS, t, C_AMB);
    } else
        cv_text(4, 170 - top, &FONT_XS, "KEYS 1-4 PARTS  5-8 BACKWARDS  9-16 SAMPLES", C_DIM);
    cv_text(4, 180 - top, &FONT_XS, vxs.on ? "REC: VOX OFF   SEQ: VOX FX, USB" : "VOX OFF   REC: ON", C_DIM);
}

static void bs_edit_band(int32_t top)
{
    const vox_loop_t *l = vx_loop(vxs.sel);
    brk_status_t st;
    uint32_t i;
    char t[24];
    brk_status(&st);
    bs_line_text(vxs.sel, t);
    cv_text(4, 46 - top, &FONT_T, t, C_WHITE);
    cv_text(236 - text_w(&FONT_T, vx_name(vxs.sel)), 46 - top, &FONT_T, vx_name(vxs.sel), l ? C_GRAY : C_DIM);
    bs_wave(l, 64, 50, top);
    for (i = 0; i < 4u; i++) {           /* the four beats, as cards */
        int32_t x = 2 + (int32_t)i * 60, y = 120 - top;
        int on = st.playing && vx_play == vxs.sel && vx_beat == i;
        cv_rect(x, y, 56, 40, on ? RGB(90, 60, 40) : C_BLOCK);
        cv_text(x + 4, y + 3, &FONT_XS, bs_kname((int)i), C_GRAY);
        bs_order_text(bs_cfg()->ord[i], t);
        cv_text(x + 4, y + 18, &FONT_T, t, C_HI);
    }
    cv_text(4, 166 - top, &FONT_XS, "K1-K4: A PART ON EACH 1/4 (R: BACKWARDS)", C_DIM);
    cv_text(4, 178 - top, &FONT_XS, "-: NONE, IT RINGS ON   PRESETS   ALGO: SAMPLE", C_DIM);
}

static void draw_bass(void)
{
    int32_t top;
    for (top = 44; top < 192; top += 60) {   /* (the canvas holds 60 rows) */
        int32_t h = 192 - top < 60 ? 192 - top : 60;
        cv_begin(240, (uint32_t)h, C_BLACK);
        if (ui.page == PG_BSEQ)
            bs_seq_band(top);
        else
            bs_edit_band(top);
        cv_blit(0, (uint32_t)top);
    }
}

#ifdef PLAT_HOST
static int bs_expect(const char *what, int *got)
{
    if (!strcmp(what, "vstab"))
        *got = bs.stab;
    else if (!strcmp(what, "vsel"))
        *got = vxs.sel;
    else if (!strcmp(what, "vplay"))
        *got = vx_play;
    else if (!strcmp(what, "vn"))        /* loops in the zone */
        *got = (int)vx_n;
    else if (!strcmp(what, "von"))
        *got = vxs.on;
    else if (!strcmp(what, "vpitch"))
        *got = vxs.pitch;
    else if (!strcmp(what, "vlevel"))
        *got = bs_cfg()->level;
    else if (!strcmp(what, "vgate"))
        *got = bs_cfg()->gate;
    else if (!strcmp(what, "vord"))      /* the ORDER, packed: beat 1 the lowest byte */
        *got = (int)((uint32_t)bs_cfg()->ord[0] | (uint32_t)bs_cfg()->ord[1] << 8 |
                     (uint32_t)bs_cfg()->ord[2] << 16 | (uint32_t)bs_cfg()->ord[3] << 24);
    else if (!strcmp(what, "vtgt"))      /* the targets, packed: two bits each, REVERSE the lowest */
        *got = (int)((uint32_t)vx_tgt(0) | vx_tgt(1) << 2 | vx_tgt(2) << 4 | vx_tgt(3) << 6 | vx_tgt(4) << 8);
    else if (!strcmp(what, "vfx"))       /* (17 Dec: the VOX's effects held, VXF_* bits; vkill its KILL) */
        *got = vx_fx;
    else if (!strcmp(what, "vtempo"))    /* (the VOX playing: 1 a break-like loop at the tempo) */
        *got = vx_loop(vx_play) ? (int)vx_loop(vx_play)->tempo : -1;
    else if (!strcmp(what, "vbeat"))     /* (the part its last quarter played) */
        *got = vx_last;
    else if (!strcmp(what, "vlive"))
        *got = vx_live;
    else if (!strcmp(what, "kbas"))      /* KILL VOX on */
        *got = kbas_hold;
    else if (!strcmp(what, "vmeter"))    /* the VOX's level, dBFS (whole) */
        *got = meter_vox > 1e-6f ? (int)(20.0f * brk_log2f_c(meter_vox) * 0.30103f - 0.5f) : -120;
    else
        return 0;
    return 1;
}
#endif
