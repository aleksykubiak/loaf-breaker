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

#define VX_N 24u                         /* the one bank's items (20 Dec; 8 loops before) */
#define VX_ZB 0x93000u                   /* their zone (the player's first break zone before, to 0xCBFFF) */
#define VX_ZS 57u
#define VX_CAP (VX_ZS * 4096u)
#define VX_MAGIC 0x32584F56u             /* "VOX2" (20 Dec: the one bank; "VOX1" its settings before, read anew) */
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
    uint8_t sel;                         /* B's item, 0..VX_N-1; 0xFF none (20 Dec), 0xFE a new FM-1's: its first sample */
    uint8_t on;                          /* the VOX heard (SEQ's K4) */
    int8_t pitch;                        /* PITCH, semitones */
    uint8_t rsv0;
    float vol;                           /* the MIXER's VOX fader */
    uint8_t tgt[VT_N];                   /* VTT_* each */
    uint8_t rsv[3];
    vx_cfg_t c[VX_N];
    uint32_t hide;                       /* (20 Dec) built-in items taken out of the bank: bit k the firmware's break k,
                                          * 16 + k its sample k */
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
    vxs.sel = 0xFEu;                     /* (B: the first sample of its own once the bank is read) */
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
    if (vxs.sel >= VX_N && vxs.sel < 0xFEu)
        vxs.sel = 0xFFu;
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
/* RAJZEFIBER (20 Dec 2026, its owner: "jeden bank", "nie dziel na strefy"): ONE bank, A's breaks and B's samples
 * alike, as one list (rz_items): the firmware's breaks (CH_BANK: AMEN10, UPDOWN on RAJZEFIBER's build; LOAF's eight
 * for the tests), its owner's built-in samples (CH_VOXB, tools/vox_builtin.py, when built with them), then the
 * samples added since (the phone's app, the USB tab), each where it fits in the two regions below; deleted ones gone
 * from the list (a built-in one hidden: vxs.hide). Each region: its first sector a table (rz_ent_t, appended, a state
 * byte that only loses bits: written, valid, deleted), the samples on whole sectors after it. They stay through a
 * restart, RESET ALL and an update (not the store's objects); WIPE MEMORY erases them. A sample without a seek table
 * (the firmware's breaks) gets one in RAM (rz_seekram) so B can play it too. */
static const bank_slot_t *bank_check(const uint8_t *bank, uint32_t size, uint32_t i);
extern uint8_t lb_bu_buf[3840];
#define RZ_NREG 2u
static const uint32_t RZ_RB[RZ_NREG] = {0x93000u, 0xE5000u};   /* (the VOX's zone; XDATA1, the player's breaks' before) */
static const uint32_t RZ_RS[RZ_NREG] = {57u, 23u};
#define RZ_MAGIC 0x31535A52u             /* "RZS1" */
#define RZ_NE 22u                        /* table entries a region (ending before 0xF00: the update loader's record) */
enum { RZE_FREE = 0xFFu, RZE_WRITING = 0xFEu, RZE_OK = 0xFCu, RZE_DEAD = 0x00u };
typedef struct {
    uint8_t state, rsv[3];
    bank_slot_t s;                       /* (its data_off from the region's start) */
} rz_ent_t;
typedef struct {
    const uint8_t *base;                 /* where its data_off counts from */
    const bank_slot_t *s;
    uint8_t src;                         /* 0 the firmware's breaks, 1 its built-in samples, 2 + region */
    uint8_t idx;                         /* its place there */
} rz_item_t;
static rz_item_t rz_items[VX_N];
static uint8_t rz_amap[VX_N];            /* (A's list: the items short enough for its buffer, pcm_a) */
static uint32_t rz_na;
static uint32_t rz_n, rz_ver;            /* items; bumped at each change (the app reads the list again) */
static uint8_t rz_seekram[2048] __attribute__((aligned(4)));
static uint32_t rz_seek_used;

#define RZ_LMAX 1048575u                  /* (B plays from the flash: any length; A only up to CH_PCM_MAX) */
static uint32_t rz_seek_bytes(uint32_t len) { return 4u * ((len + VOX_CHUNK - 1u) / VOX_CHUNK); }
static uint32_t rz_size(const bank_slot_t *s) { return ((s->data_len + 3u) & ~3u) + rz_seek_bytes(s->len); }
static int rz_sane(const bank_slot_t *s, uint32_t room)   /* (a slot as A and B read it) */
{
    return s->rate >= 4000u && s->rate <= 48000u && s->len >= 64u && s->len <= RZ_LMAX &&
           s->data_len == (s->len + 1u) / 2u && s->nslices >= 1u && s->nslices <= BANK_SLICES &&
           s->slice[s->nslices] == s->len && s->bpm_x100 >= 4000u && s->bpm_x100 <= 30000u && s->bars &&
           s->data_off < room && rz_size(s) <= room - s->data_off;
}
static const rz_ent_t *rz_table(uint32_t r)   /* a region's table, 0 when it holds none */
{
    const uint8_t *p = plat_data(RZ_RB[r]);
    return p && ((const bank_header_t *)p)->magic == RZ_MAGIC ? (const rz_ent_t *)(p + 16) : 0;
}
static void rz_add_item(const uint8_t *base, const bank_slot_t *s, uint32_t src, uint32_t idx)
{
    if (rz_n >= VX_N)
        return;
    if (s->len <= CH_PCM_MAX)
        rz_amap[rz_na++] = (uint8_t)rz_n;
    rz_items[rz_n].base = base;
    rz_items[rz_n].s = s;
    rz_items[rz_n].src = (uint8_t)src;
    rz_items[rz_n].idx = (uint8_t)idx;
    rz_n++;
}
static uint32_t rz_seq(uint32_t rk)      /* (an entry's number, region * RZ_NE + entry) */
{
    const rz_ent_t *e = rz_table(rk / RZ_NE);
    return e ? e[rk % RZ_NE].rsv[0] | (uint32_t)e[rk % RZ_NE].rsv[1] << 8 : 0u;
}
static void rz_list(void)                /* the one bank's list, in its order */
{
    uint32_t k, r;
    rz_n = rz_na = 0u;
#if CH_HAVE_BANK
    for (k = 0; k < BANK_NSLOTS; k++) {
        const bank_slot_t *s = bank_check(BANK_PTR, BANK_LEN, k);
        if (!s)
            break;
        if (!(vxs.hide >> k & 1u))
            rz_add_item(BANK_PTR, s, 0u, k);
    }
#endif
#if CH_HAVE_VOXB
    for (k = 0; k < ((const bank_header_t *)CH_VOXB)->nslots && k < 16u; k++) {
        const bank_slot_t *s = (const bank_slot_t *)(CH_VOXB + 16u + 168u * k);
        if (((const bank_header_t *)CH_VOXB)->magic == BANK_MAGIC && rz_sane(s, CH_VOXB_SIZE) &&
            !(vxs.hide >> (16u + k) & 1u))
            rz_add_item(CH_VOXB, s, 1u, k);
    }
#endif
    {                                    /* (the added ones in the order they came: rsv[0..1] its number) */
        uint16_t q[RZ_NREG * RZ_NE], w;
        uint32_t m = 0u, i, j;
        for (r = 0; r < RZ_NREG; r++) {
            const rz_ent_t *e = rz_table(r);
            for (k = 0; e && k < RZ_NE; k++)
                if (e[k].state == RZE_OK && e[k].s.data_off >= 4096u && rz_sane(&e[k].s, RZ_RS[r] * 4096u))
                    q[m++] = (uint16_t)(r * RZ_NE + k);
        }
        for (i = 1; i < m; i++)
            for (j = i; j > 0 && rz_seq(q[j - 1u]) > rz_seq(q[j]); j--) {
                w = q[j];
                q[j] = q[j - 1u];
                q[j - 1u] = w;
            }
        for (i = 0; i < m; i++) {
            r = q[i] / RZ_NE;
            k = q[i] % RZ_NE;
            rz_add_item(plat_data(RZ_RB[r]), &rz_table(r)[k].s, 2u + r, k);
        }
    }
}
static const uint8_t *rz_seek_of(const rz_item_t *it)   /* its seek table: its own, or made in RAM; 0: no room */
{
    const bank_slot_t *s = it->s;
    const uint8_t *d = it->base + s->data_off;
    uint32_t nb = rz_seek_bytes(s->len), i;
    adpcm_state_t st;
    uint8_t *q;
    if (s->rsv & VX_SEEK)
        return d + ((s->data_len + 3u) & ~3u);
    if (BANK_PCM16(s) || rz_seek_used + nb > sizeof rz_seekram)
        return 0;
    q = rz_seekram + rz_seek_used;
    rz_seek_used += nb;
    st.pred = 0;
    st.index = 0u;
    for (i = 0; i < s->len; i++) {
        if (!(i % VOX_CHUNK)) {
            uint8_t *e = q + 4u * (i / VOX_CHUNK);
            e[0] = (uint8_t)st.pred;
            e[1] = (uint8_t)((uint16_t)st.pred >> 8);
            e[2] = (uint8_t)st.index;
            e[3] = 0u;
        }
        (void)adpcm_at(&st, d, i);
    }
    return q;
}
static void vx_scan(void)                /* the list again, and each item as B plays it (at boot and after a change) */
{
    uint32_t k, j;
    rz_list();
    rz_seek_used = 0u;
    vx_n = rz_n;
    for (k = 0; k < rz_n; k++) {
        const bank_slot_t *s = rz_items[k].s;
        vox_loop_t *l = &vx_loops[k];
        l->seek = rz_seek_of(&rz_items[k]);
        l->data = rz_items[k].base + s->data_off;
        l->len = l->seek ? s->len : 0u;  /* (no seek table: silent as B) */
        l->rate = s->rate;
        l->bpm_x100 = s->bpm_x100;
        l->nslices = 4u;                 /* (B: four parts, its quarters) */
        for (j = 0; j <= 4u; j++)
            l->slice[j] = s->nslices == 4u && (s->rsv & VX_SEEK) ? s->slice[j] : s->len * j / 4u;
        l->tempo = (s->rsv & VX_SEEK) ? (s->rsv & VX_TEMPO ? 1u : 0u) : 1u;   /* (a break: at the tempo) */
        l->bars = s->bars == 2u || s->bars == 4u ? s->bars : 1u;
        for (j = 0; j < 12u; j++)
            vx_names[k][j] = s->name[j] >= 32 && s->name[j] < 127 ? s->name[j] : (s->name[j] ? '?' : 0);
        vx_names[k][12] = 0;
    }
    if (vxs.sel == 0xFEu) {              /* (a new FM-1: B the first sample of its own, none if it has none) */
        vxs.sel = 0xFFu;
        for (k = 0; k < rz_n && vxs.sel == 0xFFu; k++)
            if (rz_items[k].src)
                vxs.sel = (uint8_t)k;
    }
    if (vxs.sel != 0xFFu && vxs.sel >= rz_n)
        vxs.sel = rz_n ? (uint8_t)(rz_n - 1u) : 0xFFu;
    vx_play = vxs.sel;
    rz_ver++;
    breaks_count();
}

/* --- writing: a sample added, one at a time (stopped: flash writes) --- */
static struct {
    uint8_t open, reg, ent;
    uint32_t base, size;                 /* its place (absolute) and bytes (ADPCM, then its seek table) */
} rz_w;
static int rz_wr(uint32_t at, uint8_t *p, uint32_t n)   /* flash, never "AT" at an XDATA sector's 0xF06: 0 done */
{
    uint32_t i, k, o;
    for (i = 0; i < n; i += k) {
        o = (at + i) & 0xFFFu;
        k = 4096u - o < n - i ? 4096u - o : n - i;
        if ((at + i < PLAT_DATA_LO || at + i >= PLAT_DATA_HI) && o <= 0xF06u && o + k > 0xF06u &&
            p[i + 0xF06u - o] == 'A')
            p[i + 0xF06u - o] = 0x40u;
        if (plat_data_write(at + i, p + i, k))
            return 1;
    }
    return 0;
}
static uint32_t rz_used(uint32_t r, uint8_t *map)   /* its sectors taken (map[sector] = 1); the table's entries used */
{
    const rz_ent_t *e = rz_table(r);
    uint32_t k, a, b, n = 0u;
    memset(map, 0, 64u);
    map[0] = 1u;
    for (k = 0; e && k < RZ_NE; k++) {
        if (e[k].state == RZE_FREE)
            continue;
        n = k + 1u;
        if (e[k].state != RZE_OK && e[k].state != RZE_WRITING)
            continue;
        a = e[k].s.data_off / 4096u;
        b = (e[k].s.data_off + rz_size(&e[k].s) + 4095u) / 4096u;
        for (; a < b && a < RZ_RS[r]; a++)
            map[a] = 1u;
    }
    return n;
}
static uint32_t rz_gap(uint32_t r, uint32_t need, uint32_t *at)   /* the smallest run of free sectors >= need */
{
    uint8_t map[64];
    uint32_t i, run = 0u, best = 0xFFFFu;
    (void)rz_used(r, map);
    for (i = 1; i <= RZ_RS[r]; i++) {
        if (i < RZ_RS[r] && !map[i]) {
            run++;
            continue;
        }
        if (run >= need && run < best) {
            best = run;
            *at = i - run;
        }
        run = 0u;
    }
    return best == 0xFFFFu ? 0u : best;
}
static uint32_t rz_free_max(void)        /* the largest sample that fits now, bytes */
{
    uint8_t map[64];
    uint32_t r, i, run, best = 0u;
    for (r = 0; r < RZ_NREG; r++) {
        (void)rz_used(r, map);
        for (i = 1, run = 0u; i < RZ_RS[r]; i++) {
            run = map[i] ? 0u : run + 1u;
            best = run > best ? run : best;
        }
    }
    return best * 4096u;
}
static uint32_t rz_free_all(void)        /* every free sector, bytes */
{
    uint8_t map[64];
    uint32_t r, i, n = 0u;
    for (r = 0; r < RZ_NREG; r++) {
        (void)rz_used(r, map);
        for (i = 1; i < RZ_RS[r]; i++)
            n += map[i] ? 0u : 1u;
    }
    return n * 4096u;
}
static int rz_table_ready(uint32_t r)    /* its table there and a free entry in it (packed again if full): 0 none */
{
    uint8_t map[64];
    const rz_ent_t *e = rz_table(r);
    uint32_t used, k, m = 0u;
    uint8_t *buf = (uint8_t *)lb_bu_buf;  /* (3840 B: the backup's, idle while this writes) */
    bank_header_t h;
    if (!e) {                            /* (a region never written, or the old layout's: made empty) */
        if (plat_data_erase(RZ_RB[r]))
            return 0;
        h.magic = RZ_MAGIC;
        h.version = 1u;
        h.nslots = RZ_NE;
        h.data_size = 0u;
        h.crc32 = 0u;
        return !plat_data_write(RZ_RB[r], &h, sizeof h);
    }
    used = rz_used(r, map);
    if (used < RZ_NE)
        return 1;
    memcpy(buf, plat_data(RZ_RB[r]), 16u);
    for (k = 0; k < RZ_NE; k++)          /* (full: the deleted ones' entries freed) */
        if (e[k].state == RZE_OK)
            memcpy(buf + 16u + sizeof(rz_ent_t) * m++, &e[k], sizeof(rz_ent_t));
    if (m >= RZ_NE)
        return 0;
    memset(buf + 16u + sizeof(rz_ent_t) * m, 0xFF, sizeof(rz_ent_t) * (RZ_NE - m));
    if (plat_data_erase(RZ_RB[r]))
        return 0;
    return !plat_data_write(RZ_RB[r], buf, 16u + sizeof(rz_ent_t) * RZ_NE);
}
/* a sample begun: its place found (the region with the closest fit) and erased, its entry written WRITING.
 * 0 done; 2 no room; 3 the flash */
static uint32_t rz_begin(const bank_slot_t *meta)
{
    uint32_t r, best = 0xFFFFu, br = 0u, bat = 0u, need = (rz_size(meta) + 4095u) / 4096u, at = 0u, g, k;
    uint8_t map[64];
    rz_ent_t e;
    const rz_ent_t *t;
    rz_w.open = 0u;
    if (!need || meta->len > RZ_LMAX || meta->data_len != (meta->len + 1u) / 2u)
        return 2u;
    for (r = 0; r < RZ_NREG; r++)
        if ((g = rz_gap(r, need, &at)) && g < best) {
            best = g;
            br = r;
            bat = at;
        }
    if (best == 0xFFFFu)
        return 2u;
    if (!rz_table_ready(br))
        return 3u;
    t = rz_table(br);
    k = rz_used(br, map);
    if (!t || k >= RZ_NE)
        return 3u;
    for (g = 0; g < need; g++)
        if (plat_data_erase(RZ_RB[br] + 4096u * (bat + g)))
            return 3u;
    {
        uint32_t mx = 0u, rr, kk;
        for (rr = 0; rr < RZ_NREG; rr++) {
            const rz_ent_t *x = rz_table(rr);
            for (kk = 0; x && kk < RZ_NE; kk++)
                if (x[kk].state == RZE_OK && rz_seq(rr * RZ_NE + kk) > mx)
                    mx = rz_seq(rr * RZ_NE + kk);
        }
        memset(&e, 0, sizeof e);
        e.rsv[0] = (uint8_t)(mx + 1u);
        e.rsv[1] = (uint8_t)((mx + 1u) >> 8);
    }
    e.state = RZE_WRITING;
    e.s = *meta;
    e.s.data_off = 4096u * bat;
    e.s.rsv |= VX_SEEK;
    if (rz_wr(RZ_RB[br] + 16u + sizeof(rz_ent_t) * k, (uint8_t *)&e, sizeof e))
        return 3u;
    rz_w.open = 1u;
    rz_w.reg = (uint8_t)br;
    rz_w.ent = (uint8_t)k;
    rz_w.base = RZ_RB[br] + 4096u * bat;
    rz_w.size = rz_size(meta);
    return 0u;
}
static uint32_t rz_data(uint32_t off, uint8_t *p, uint32_t n)   /* its bytes (ADPCM from 0, its seek table after) */
{
    if (!rz_w.open || off > rz_w.size || n > rz_w.size - off)
        return 2u;
    return rz_wr(rz_w.base + off, p, n) ? 3u : 0u;
}
static int32_t rz_commit(void)           /* it is in: its place in the list, -1 failed */
{
    uint8_t st = RZE_OK;
    uint32_t k;
    if (!rz_w.open)
        return -1;
    rz_w.open = 0u;
    if (plat_data_write(RZ_RB[rz_w.reg] + 16u + sizeof(rz_ent_t) * rz_w.ent, &st, 1u))
        return -1;
    vx_scan();
    for (k = 0; k < rz_n; k++)
        if (rz_items[k].src == 2u + rz_w.reg && rz_items[k].idx == rz_w.ent)
            return (int32_t)k;
    return -1;
}
static void rz_abort(void)               /* (one begun and never finished: deleted) */
{
    uint8_t st = RZE_DEAD;
    if (rz_w.open)
        (void)plat_data_write(RZ_RB[rz_w.reg] + 16u + sizeof(rz_ent_t) * rz_w.ent, &st, 1u);
    rz_w.open = 0u;
}
static int rz_delete(uint32_t i)         /* item i out of the bank: 1 done */
{
    const rz_item_t *it = i < rz_n ? &rz_items[i] : 0;
    uint8_t st = RZE_DEAD;
    if (!it)
        return 0;
    if (it->src >= 2u) {
        if (plat_data_write(RZ_RB[it->src - 2u] + 16u + sizeof(rz_ent_t) * it->idx, &st, 1u))
            return 0;
    } else
        vxs.hide |= 1u << (it->src ? 16u + it->idx : it->idx);
    if (vxs.sel != 0xFFu && vxs.sel > i)
        vxs.sel--;
    else if (vxs.sel == i)
        vxs.sel = 0xFFu;
    vx_scan();
    return 1;
}
static void rz_boot(void)                /* (at a start, stopped: a sample half written, its power cut: deleted) */
{
    uint32_t r, k;
    uint8_t st = RZE_DEAD;
    for (r = 0; r < RZ_NREG; r++) {
        const rz_ent_t *e = rz_table(r);
        for (k = 0; e && k < RZ_NE; k++)
            if (e[k].state == RZE_WRITING)
                (void)plat_data_write(RZ_RB[r] + 16u + sizeof(rz_ent_t) * k, &st, 1u);
    }
}
static const vox_loop_t *vx_loop(uint32_t n) { return n < vx_n && vx_loops[n].len ? &vx_loops[n] : 0; }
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
            vx_play = vxs.sel;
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
