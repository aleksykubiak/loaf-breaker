/* SPDX-License-Identifier: MPL-2.0 */
/* RAJZEFIBER's VOX (included by app.c, before the render, where BABSZTYL's bass lines were): up to eight samples
 * (vocals, chants, whole tracks), each cut in four PARTS, played from the flash as samples (dsp/vox.c): a part started
 * (a white key, or the ORDER on a beat) plays to its end at its own pitch (no tempo's repitch), on the bus the kick and
 * then the bass had: KIL, the rolls THRU KICK, the drums' filter (HOME's K3, VOX FLT), KILL VOX (KILL BASS's key), DUCK,
 * the MIXER's second fader, SONG's items. SEQ and EDIT are the VOX's (ui/vox.c).
 *   - the samples: the site's VOX page writes them into their own zone (the player's first break zone before, 228 KB:
 *     about 30 s at 11 kHz; the page picks the best rate that fits them all), a bank as the breaks' (brk_bank.h) with a
 *     seek table after each one's ADPCM (slot.rsv bit 1); the player's breaks in XDATA1 (app.c CU_ZB) now
 *   - each one's ORDER (EDIT): its four beats, each a part to start there (reversed or not) or none (what sounds rings
 *     on); none on all four (the start): the keys alone; its LEVEL and GATE (how much of each part sounds)
 *   - the sample selected is the one playing: picked while playing, it comes in at the next bar; stopped, at once
 *   - PITCH (HOME's K4, SEQ's K1): -12..+12 semitones (the speed is the pitch)
 *   - the black keys REVERSE, FREEZE, HALF, GATE, RANDOM: each on the BREAK, the VOX or BOTH (SEQ › VOX FX), as KILL
 *     BREAK's targets
 * Its settings in one store object (OBJ_VOX, the bass lines' first). */

#define VX_N 8u                          /* loops */
#define VX_ZB 0x93000u                   /* their zone (the player's first break zone before, to 0xCBFFF) */
#define VX_ZS 57u
#define VX_CAP (VX_ZS * 4096u)
#define VX_MAGIC 0x31584F56u             /* "VOX1" */
#define VX_SEEK 2u                       /* (slot.rsv: a seek table follows its ADPCM) */
#define VX_TEMPO 4u                      /* (slot.rsv, 17 Dec: break-like, at the tempo, its bars slot.bars) */
enum { VT_REV, VT_FRZ, VT_HLF, VT_GAT, VT_RND, VT_N };   /* the black keys the VOX can take */
enum { VTT_BREAK, VTT_VOX, VTT_BOTH, VTT_N };
static const uint8_t VT_PAD[VT_N] = {PAD_REVERSE, PAD_FREEZE, PAD_HALF, PAD_GATE, PAD_RANDOM};
/* ORDER: bits 0-2 the slice + 1 (0 a rest), bit 3 reversed */
#define VO_REV 8u
typedef struct {
    uint8_t ord[4];
    uint8_t level;                       /* 0..100 % */
    uint8_t gate;                        /* 5..100 % of each slice */
    uint8_t rsv[2];
} vx_cfg_t;
typedef struct {
    uint32_t magic;
    uint8_t sel;                         /* the loop selected, 0..VX_N-1 */
    uint8_t on;                          /* the VOX heard (SEQ's K4) */
    int8_t pitch;                        /* PITCH, semitones */
    uint8_t rsv0;
    float vol;                           /* the MIXER's VOX fader */
    uint8_t tgt[VT_N];                   /* VTT_* each */
    uint8_t rsv[3];
    vx_cfg_t c[VX_N];
} vx_store_t;
_Static_assert(sizeof(vx_store_t) <= 3840u, "a store object holds 3840 bytes");
static vx_store_t vxs;

static vox_loop_t vx_loops[VX_N];        /* the zone's loops, as the engine reads them */
static char vx_names[VX_N][13];
static uint32_t vx_n;                    /* how many */

/* the render's (written there, read by the UI) */
static volatile uint8_t vx_play;         /* the loop playing */
static volatile uint8_t vx_beat;         /* its beat playing, 0..3 */
static volatile uint32_t vx_beats_n;     /* beats played (the screen follows) */
/* the main loop's, read by the render */
static volatile int8_t vx_live = -1;     /* a white key held: its slice (bit 3 reversed), every beat; -1 none */
static volatile uint8_t vx_live_new;     /* pressed: at once */
static volatile uint8_t vx_mute;         /* KIL (held or latched): quiet */
static volatile uint8_t vx_x2;           /* X2: an octave up */
/* RAJZEFIBER (17 Dec): the black keys the VOX's own (BKF_VP1..VP4 its parts, BKF_VKL..VHL its effects), the main
 * loop's: */
static volatile int8_t vx_key = -1;      /* a part key held: that part on each of the loop's quarters (and at once) */
static volatile uint8_t vx_key_new;
static volatile uint8_t vx_kill;         /* VOX KILL (a press each): quiet */
static volatile uint8_t vx_fx;           /* held: VXF_* */
enum { VXF_REV = 1u, VXF_R8 = 2u, VXF_R16 = 4u, VXF_FRZ = 8u, VXF_GAT = 16u, VXF_HLF = 32u, VXF_FLT = 64u, VXF_DUB = 128u };   /* (FLT, 18 Dec:
                                          * held, a low-pass on the VOX, gliding in and out) */
static uint16_t vx_on[8];                /* the render's: where its slices began in the block, for DUCK */
static uint32_t vx_non;
static int8_t vx_last = -1;              /* the last slice heard (bit 3 reversed): the rolls play it again */

static const uint8_t VX_ORD_DEF[4] = {1u, 2u, 3u, 4u};   /* (17 Dec: its parts in turn, as a break plays; 1 Dec-17 Dec
                                          * none, the keys alone) */

static void vx_cfg_default(vx_cfg_t *c)
{
    memcpy(c->ord, VX_ORD_DEF, 4u);
    c->level = 100u;
    c->gate = 100u;
    c->rsv[0] = c->rsv[1] = 0u;
}
static void vx_defaults(void)
{
    uint32_t i;
    memset(&vxs, 0, sizeof vxs);
    vxs.magic = VX_MAGIC;
    vxs.on = 1u;
    vxs.vol = 1.0f;
    for (i = 0; i < VT_N; i++)
        vxs.tgt[i] = VTT_BREAK;          /* (as the break always had them) */
    for (i = 0; i < VX_N; i++)
        vx_cfg_default(&vxs.c[i]);
}
static uint32_t vx_tgt(uint32_t t) { return vxs.tgt[t % VT_N] < VTT_N ? vxs.tgt[t % VT_N] : VTT_BREAK; }
static void vx_push(void)                /* the pads the break leaves to the VOX alone */
{
    uint32_t t, m = 0u;
    for (t = 0; t < VT_N; t++)
        if (vx_tgt(t) == VTT_VOX)
            m |= 1u << VT_PAD[t];
    brk_pads_off(m);
}
static void vx_load(void)
{
    uint32_t i;
    if (plat_store_load(OBJ_VOX, &vxs, sizeof vxs) != (int)sizeof vxs || vxs.magic != VX_MAGIC)
        vx_defaults();
    vxs.sel %= VX_N;
    if (!(vxs.vol >= 0.0f && vxs.vol <= 1.0f))
        vxs.vol = 1.0f;
    if (vxs.pitch < -12 || vxs.pitch > 12)
        vxs.pitch = 0;
    for (i = 0; i < VX_N; i++) {
        if (vxs.c[i].level > 100u)
            vxs.c[i].level = 100u;
        if (vxs.c[i].gate < 5u || vxs.c[i].gate > 100u)
            vxs.c[i].gate = 100u;
    }
    vx_play = vxs.sel;
    vx_push();
}
static int vx_save(void) { return plat_store_save(OBJ_VOX, &vxs, sizeof vxs) == 0; }

/* the zone's bank, every loop sane, into vx_loops (at boot and after an upload) */
static uint32_t crc32_of(const uint8_t *p, uint32_t n);
static void breaks_count(void);
static void vx_scan_only(void);
static void vx_scan(void)                /* (20 Dec, one bank: the VOX's samples are the A breaks' too: counted again) */
{
    vx_scan_only();
    breaks_count();
}
/* RAJZEFIBER (20 Dec 2026, its owner: "jeden bank"): a firmware built with its owner's samples (tools/vox_builtin.py:
 * app/vox_data.h's CH_VOXB, a VOX bank) copies them into the VOX's zone when it holds none (a new FM-1, an
 * empty zone, RESET ALL): from there they are B's samples and A's breaks alike, and replaced by the USB tab or the
 * VOX page as one bank */
static int vx_builtin(void)
{
#if CH_HAVE_VOXB
    const bank_header_t *h = (const bank_header_t *)CH_VOXB;
    const bank_slot_t *s = (const bank_slot_t *)(CH_VOXB + 16);
    return h->magic == BANK_MAGIC && h->nslots && h->nslots <= VX_N && CH_VOXB_SIZE <= VX_CAP && (s->rsv & VX_SEEK);
#else
    return 0;
#endif
}
static void vx_factory(void)             /* (stopped only: flash writes) */
{
#if CH_HAVE_VOXB
    uint32_t o;
    if (!vx_builtin())
        return;
    for (o = 0; o < CH_VOXB_SIZE; o += 4096u)
        if (plat_data_erase(VX_ZB + o))
            return;
    for (o = 16u; o < CH_VOXB_SIZE; o += 4096u - (o & 0xFFFu))   /* (the header last) */
        if (plat_data_write(VX_ZB + o, CH_VOXB + o, (o | 0xFFFu) + 1u - o < CH_VOXB_SIZE - o ? (o | 0xFFFu) + 1u - o
                                                                                       : CH_VOXB_SIZE - o))
            return;
    (void)plat_data_write(VX_ZB, CH_VOXB, 16u);
#endif
    vx_scan();
}
static void vx_scan_only(void)
{
    const uint8_t *p = plat_data(VX_ZB);
    const bank_header_t *h = (const bank_header_t *)p;
    uint32_t k, j;
    vx_n = 0u;
    if (!p || h->magic != BANK_MAGIC || !h->nslots || h->nslots > VX_N || h->data_size > VX_CAP - 16u ||
        16u + 168u * h->nslots > 16u + h->data_size || crc32_of(p + 16, h->data_size) != h->crc32)
        return;
    for (k = 0; k < h->nslots; k++) {
        const bank_slot_t *s = (const bank_slot_t *)(p + 16u + 168u * k);
        vox_loop_t *l = &vx_loops[vx_n];
        uint32_t so = (s->data_off + s->data_len + 3u) & ~3u, nc = (s->len + VOX_CHUNK - 1u) / VOX_CHUNK;
        int ok = s->rate >= 8000u && s->rate <= 48000u && s->nslices >= 1u && s->nslices <= VOX_MAX_SLICES &&
                 s->len >= 64u && s->data_len == (s->len + 1u) / 2u && s->rsv & VX_SEEK &&
                 s->data_off >= 16u + 168u * h->nslots && so + 4u * nc <= 16u + h->data_size &&
                 s->slice[s->nslices] == s->len && s->bpm_x100 >= 4000u && s->bpm_x100 <= 30000u;
        for (j = 0; ok && j < s->nslices; j++)
            ok = s->slice[j] < s->slice[j + 1u];
        if (!ok)
            continue;
        l->data = p + s->data_off;
        l->seek = p + so;
        l->len = s->len;
        l->rate = s->rate;
        l->bpm_x100 = s->bpm_x100;
        l->nslices = s->nslices;
        l->tempo = s->rsv & VX_TEMPO ? 1u : 0u;
        l->bars = s->bars == 2u || s->bars == 4u ? s->bars : 1u;
        for (j = 0; j <= s->nslices; j++)
            l->slice[j] = s->slice[j];
        for (j = 0; j < 12u; j++)
            vx_names[vx_n][j] = s->name[j];
        vx_names[vx_n][12] = 0;
        vx_n++;
    }
}
static const vox_loop_t *vx_loop(uint32_t n) { return n < vx_n ? &vx_loops[n] : 0; }
static const char *vx_name(uint32_t n) { return n < vx_n ? vx_names[n] : "EMPTY"; }

/* a beat's slice as it plays: the ORDER's, a white key held, the black keys' REVERSE and RANDOM (-1: a rest) */
static int32_t vx_slice_of(uint32_t loop, uint32_t beat, uint32_t pads, uint32_t *rev)
{
    const vox_loop_t *l = vx_loop(loop);
    uint32_t o, ns = l ? l->nslices : 4u;
    int32_t s;
    o = vxs.c[loop % VX_N].ord[beat & 3u];
    if (!(o & 7u))
        return -1;
    s = (int32_t)((o & 7u) - 1u) % (int32_t)ns;
    *rev = o & VO_REV ? 1u : 0u;
    if (pads >> PAD_RANDOM & 1u && vx_tgt(VT_RND) != VTT_BREAK)   /* (RANDOM: another slice, each beat) */
        s = (int32_t)((vx_beats_n * 2654435761u >> 13) % ns);
    if (pads >> PAD_REVERSE & 1u && vx_tgt(VT_REV) != VTT_BREAK)
        *rev ^= 1u;
    return s;
}

/* render: the block's steps (brk_step_events') into the VOX's slices on the beats, the rolls' and the build's hits
 * rh[0..nr-1] (rising) its last slice again, then the VOX into out (overwritten) */
static void vx_render(float *out, uint32_t m, const uint16_t *off, const uint8_t *idx, uint32_t ne, int playing,
                      const uint16_t *rh, uint32_t nr)
{
    static uint8_t was_playing;
    vox_ev_t ev[16];
    vox_par_t p;
    uint32_t k, nn = 0u, r = 0u, pads = brk_pads_held();
    const vox_loop_t *l;
    const vx_cfg_t *c;
    vx_non = 0u;
    static uint8_t kill_was;
    if (vx_kill && !kill_was && nn < 16u) {   /* (17 Dec: VOX KILL, out at once) */
        ev[nn].at = 0u;
        ev[nn].slice = -1;
        ev[nn++].rev = 0u;
    }
    kill_was = vx_kill;
    if (!playing && was_playing && nn < 16u) {   /* stopped: out */
        ev[nn].at = 0u;
        ev[nn].slice = -1;
        ev[nn++].rev = 0u;
    }
    if (vx_key_new && vx_key >= 0 && !vx_kill) {   /* (17 Dec) a black part key down: at once */
        vx_key_new = 0u;
        ev[nn].at = 0u;
        ev[nn].slice = (int8_t)(vx_key & 7);
        ev[nn].rev = (uint8_t)((vx_key & VO_REV ? 1u : 0u) ^ (vx_fx & VXF_REV ? 1u : 0u));
        vx_last = (int8_t)(ev[nn].slice | (ev[nn].rev ? VO_REV : 0u));
        if (vx_non < 8u)
            vx_on[vx_non++] = 0u;
        nn++;
    } else if (vx_key_new)
        vx_key_new = 0u;
    if (vx_live_new && vx_live >= 0) {   /* a key down: at once */
        vx_live_new = 0u;
        ev[nn].at = 0u;
        ev[nn].slice = (int8_t)(vx_live & 7);
        ev[nn].rev = (uint8_t)(vx_live & VO_REV ? 1u : 0u);
        if (pads >> PAD_REVERSE & 1u && vx_tgt(VT_REV) != VTT_BREAK)
            ev[nn].rev ^= 1u;
        vx_last = (int8_t)(ev[nn].slice | (ev[nn].rev ? VO_REV : 0u));
        nn++;
    } else if (vx_live_new)              /* (let go: the part rings on, as a sample) */
        vx_live_new = 0u;
    for (k = 0; k < ne && playing; k++) {
        uint32_t rev = 0u;
        int32_t s;
        if ((idx[k] & 15u) == 0u && vxs.sel != vx_play)   /* a bar's first step: the loop picked comes in */
            vx_play = vxs.sel % VX_N;
        while (r < nr && rh[r] < off[k] && nn < 15u && !vx_mute) {   /* (the rolls' hits before it: the last part again) */
            if (vx_non < 8u)
                vx_on[vx_non++] = rh[r];
            if (vx_last < 0) {
                r++;
                continue;
            }
            ev[nn].at = rh[r++];
            ev[nn].slice = (int8_t)(vx_last & 7);
            ev[nn++].rev = (uint8_t)(vx_last & VO_REV ? 1u : 0u);
        }
        {                                /* (17 Dec) the loop's quarters: a beat each (a sample, a bar's loop), half a
                                          * bar (two bars), a bar (four); the VOX's rolls (its R8, R16: its part
                                          * again each 8th, 16th) */
            const vox_loop_t *lp = vx_loop(vx_play);
            uint32_t L = lp && lp->tempo ? 16u * lp->bars : 16u, q = L / 4u, pos = idx[k] % L;
            if (vx_fx & (VXF_R8 | VXF_R16) && vx_last >= 0 && nn < 15u && !vx_mute && !vx_kill &&
                (vx_fx & VXF_R16 || !(pos & 1u)) && pos % q) {
                ev[nn].at = off[k];
                ev[nn].slice = (int8_t)(vx_last & 7);
                ev[nn++].rev = (uint8_t)(vx_last & VO_REV ? 1u : 0u);
            }
            if (pos % q)
                continue;
            vx_beat = (uint8_t)(pos / q & 3u);
        }
        vx_beats_n = vx_beats_n + 1u;
        if (nn >= 15u)
            continue;
        s = vx_mute || vx_kill ? -1 : vx_slice_of(vx_play, vx_beat, pads, &rev);
        if (vx_key >= 0 && !vx_mute && !vx_kill) {   /* (a part key held: its part here) */
            s = vx_key & 7;
            rev = vx_key & VO_REV ? 1u : 0u;
        } else if (vx_live >= 0 && !vx_mute && !vx_kill) {   /* (18 Dec: a white key held, B-SAMPL's
                                          * part here) */
            s = vx_live & 7;
            rev = vx_live & VO_REV ? 1u : 0u;
        }
        if (s >= 0 && vx_fx & VXF_REV)
            rev ^= 1u;
        if (s < 0 && !vx_mute)           /* (none on this beat: what sounds rings on) */
            continue;
        ev[nn].at = off[k];
        ev[nn].slice = (int8_t)s;
        ev[nn].rev = (uint8_t)rev;
        nn++;
        if (s >= 0) {
            vx_last = (int8_t)((uint32_t)s | (rev ? VO_REV : 0u));
            if (vx_non < 8u)
                vx_on[vx_non++] = off[k];
        }
    }
    while (r < nr && nn < 16u && playing && !vx_mute) {   /* (the rolls' hits after the steps) */
        if (vx_non < 8u)
            vx_on[vx_non++] = rh[r];
        if (vx_last < 0) {
            r++;
            continue;
        }
        ev[nn].at = rh[r++];
        ev[nn].slice = (int8_t)(vx_last & 7);
        ev[nn++].rev = (uint8_t)(vx_last & VO_REV ? 1u : 0u);
    }
    was_playing = (uint8_t)(playing != 0);
    for (k = 1u; k < nn; k++) {          /* (rising) */
        uint32_t j;
        for (j = k; j > 0u && ev[j - 1u].at > ev[j].at; j--) {
            vox_ev_t t = ev[j];
            ev[j] = ev[j - 1u];
            ev[j - 1u] = t;
        }
    }
    l = vx_loop(vx_play);
    c = &vxs.c[vx_play % VX_N];
    p.loop = vxs.on ? l : 0;
    p.ratio = l ? (float)l->rate / (float)BRK_SR *   /* (as a sample: its own speed, PITCH and X2 on it; 17 Dec,
                                          * break-like: at the tempo, as the break) */
                  (l->tempo ? brk_get_tempo() * 100.0f / (float)l->bpm_x100 : 1.0f) *
                  brk_exp2f((float)(vxs.pitch + (vx_x2 ? 12 : 0)) * (1.0f / 12.0f)) : 1.0f;
    p.gain = vxs.vol * (float)c->level * 0.01f;
    p.gate = (float)c->gate * 0.01f;
    if ((pads >> PAD_GATE & 1u && vx_tgt(VT_GAT) != VTT_BREAK) || vx_fx & VXF_GAT)   /* (GATE: each slice cut short) */
        p.gate *= 0.35f;
    p.freeze = (uint8_t)((pads >> PAD_FREEZE & 1u && vx_tgt(VT_FRZ) != VTT_BREAK) || vx_fx & VXF_FRZ);
    p.half = (uint8_t)((pads >> PAD_HALF & 1u && vx_tgt(VT_HLF) != VTT_BREAK) || vx_fx & VXF_HLF);
    p.rsv[0] = p.rsv[1] = 0u;
    vox_render(out, m, ev, nn, &p);
    {                                    /* (B FILTER held: a one-pole low-pass, its corner gliding 18 kHz <-> 500 Hz) */
        static float lp, k = 1.0f;
        float want = vx_fx & VXF_FLT ? 0.07f : 1.0f, kk = k;
        uint32_t i;
        if (kk < 0.999f || want < 0.999f) {
            for (i = 0; i < m; i++) {
                kk += (want - kk) * 0.0005f;
                lp += kk * (out[i] - lp);
                out[i] = lp;
            }
            k = kk;
        } else if (m)
            lp = out[m - 1u];
    }
}
