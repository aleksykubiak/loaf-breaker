/* SPDX-License-Identifier: MPL-2.0 */
/* RAJZEFIBER (18 Dec 2026, its owner: "the FM-1 to take another drive over USB-C ... samples on it"): the VOX's samples
 * from a USB stick. SEQ's third tab, USB (SEQ: LOOPS, VOX FX, USB, then HOME):
 *   - K1 PORT: COMPUTER (every start: the FM-1 a device, as ever) or STICK (the port a host: fm1-base's USB drive,
 *     fm1.toml usb_drive; the stick powered by an OTG Y-cable or a powered hub, the FM-1 gives the port none; no
 *     computer meanwhile). Never saved.
 *   - the stick's files: SELECT or ALGORITHM moves, REC opens a folder or picks a WAV (its number 1-8 on the right,
 *     REC again lets it go), OCT- goes up; K2 the WAV picked's BARS (AUTO, 1, 2, 4: a loop at the tempo; SAMPLE: none)
 *   - SAVE (stopped): the WAVs picked made into the VOX's bank as the site's VOX page makes it (vox.html: mono, the
 *     best rate that fits them all, a level near -14 dB, four parts, IMA ADPCM with its seek table), written into the
 *     VOX's zone (vloop.c VX_ZB) a step each pass of the main loop; the bank's header last, so a stick pulled half way
 *     leaves an empty VOX, never a broken one.
 * The idea of a USB PORT row and a library on the FM-1 is substatica's flutter (GPL-3.0, github.com/substatica/
 * flutter-fm1): its manual read, no code taken. FAT12/16/32 (exFAT: fm1-base's FM1B_SD_EXFAT, off). WAV: PCM 8, 16,
 * 24, 32 bits or float, any rate, mono or more (the first two channels mixed). */
#include "fatfs/ff.h"

#define US_NL 40u                        /* a folder's entries listed (folders first, then WAVs) */
#define US_PATH 104u
enum { UP_COMPUTER, UP_STICK };
enum { UB_AUTO, UB_1, UB_2, UB_4, UB_SAMPLE, UB_N };
static const char *const UB_NAME[UB_N] = {"AUTO", "1 BAR", "2 BARS", "4 BARS", "SAMPLE"};
static const uint8_t UB_BARS[UB_N] = {0u, 1u, 2u, 4u, 0u};
typedef struct {
    char nm[40];                         /* its name in the folder (the short one when the long won't fit) */
    uint8_t dir;
} us_ent_t;
static struct {
    uint8_t port;                        /* UP_* */
    int8_t sd;                           /* 1 mounted; 0 not yet; < 0 the last start's SD_E_* */
    uint8_t n, cur, top, more;
    uint8_t np;                          /* WAVs picked */
    uint32_t try_t;
    char cwd[US_PATH];                   /* "" the top; "/LOOPS/DRUMS" */
    us_ent_t e[US_NL];
    char pk[VX_N][US_PATH];              /* the picked WAVs' paths, in their order */
    uint8_t pb[VX_N];                    /* their BARS, UB_* */
    char said[28];                       /* a word for the list's foot */
} us;

static uint32_t us_strlen(const char *s) { uint32_t n = 0; while (s[n]) n++; return n; }
static int us_strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (uint8_t)*a - (uint8_t)*b; }
static void us_strcpy(char *d, const char *s) { while ((*d++ = *s++) != 0) {} }
static char *us_strrchr(const char *s, int c) { const char *r = 0; for (; *s; s++) if (*s == c) r = s; return (char *)r; }
static int us_job_on(void);
static void us_job_stop(const char *why);

static int us_ci(const char *a, const char *b)   /* compared, case ignored */
{
    for (;; a++, b++) {
        int x = *a >= 'a' && *a <= 'z' ? *a - 32 : *a, y = *b >= 'a' && *b <= 'z' ? *b - 32 : *b;
        if (x != y || !x)
            return x - y;
    }
}
static int us_is_wav(const char *s)
{
    uint32_t n = (uint32_t)us_strlen(s);
    return n > 4u && !us_ci(s + n - 4u, ".WAV");
}
static void us_say(const char *s)
{
    uint32_t i;
    for (i = 0; s[i] && i < sizeof us.said - 1u; i++)
        us.said[i] = s[i];
    us.said[i] = 0;
    ui.redraw |= RG_BLOCKS;
}
static void us_path(char *p, const char *name)   /* cwd + "/" + name */
{
    uint32_t i = 0, j;
    for (j = 0; us.cwd[j] && i < US_PATH - 2u; j++)
        p[i++] = us.cwd[j];
    p[i++] = '/';
    for (j = 0; name[j] && i < US_PATH - 1u; j++)
        p[i++] = name[j];
    p[i] = 0;
}
static int us_pick_of(const char *name)   /* the WAV in this folder picked: its place, or -1 */
{
    char p[US_PATH];
    uint32_t k;
    us_path(p, name);
    for (k = 0; k < us.np; k++)
        if (!us_strcmp(us.pk[k], p))
            return (int)k;
    return -1;
}

static void us_list(void)                /* the folder read: folders first, then WAVs, each by name */
{
    static DIR d;
    static FILINFO fi;
    uint32_t i, j;
    us.n = us.cur = us.top = us.more = 0u;
    if (us.sd != 1)
        return;
    if (f_opendir(&d, us.cwd[0] ? us.cwd : "/") != FR_OK) {
        us_say("FOLDER NOT READ");
        return;
    }
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        const char *nm = fi.fname;
        us_ent_t t;
        if (fi.fattrib & (AM_HID | AM_SYS) || nm[0] == '.')
            continue;
        if (!(fi.fattrib & AM_DIR) && !us_is_wav(nm))
            continue;
        if (us_strlen(nm) >= sizeof t.nm) {
#if FF_USE_LFN
            nm = fi.altname[0] ? fi.altname : nm;
#endif
            if (us_strlen(nm) >= sizeof t.nm)
                continue;
        }
        if (us.n >= US_NL) {
            us.more = 1u;
            continue;
        }
        us_strcpy(t.nm, nm);
        t.dir = (uint8_t)(fi.fattrib & AM_DIR ? 1u : 0u);
        for (i = us.n; i > 0u; i--) {    /* (in order as they come) */
            const us_ent_t *q = &us.e[i - 1u];
            if (q->dir > t.dir || (q->dir == t.dir && us_ci(q->nm, t.nm) <= 0))
                break;
            us.e[i] = *q;
        }
        us.e[i] = t;
        us.n++;
    }
    f_closedir(&d);
    j = 0;
    for (i = 0; i < us.n; i++)
        j += us.e[i].dir ? 0u : 1u;
    us_say(us.n ? (j ? "" : "NO WAV HERE") : "NOTHING HERE");
}

static void us_mount(void)
{
    int r = plat_sd_start();
    us.try_t = plat_ms();
    us.sd = (int8_t)(r == 0 ? 1 : r < 0 ? r : -1);
    if (us.sd == 1) {
        us.cwd[0] = 0;
        us_list();
        app_say("USB STICK", "FOUND");
    } else {
        us.n = 0u;
        us_say(plat_sd_what(r));
    }
}
static void us_port_set(uint32_t p)
{
    if (p == us.port)
        return;
    if (us_job_on())
        us_job_stop("STOPPED");
    us.port = (uint8_t)p;
    us.sd = 0;
    us.n = 0u;
    if (p == UP_STICK) {
        plat_drive_select(PLAT_DRIVE_USB);
        us_say("LOOKING FOR A STICK");
        app_say("USB PORT", "STICK");
    } else {
        plat_sd_stop();
        plat_drive_select(PLAT_DRIVE_MCARD);
        us_say("");
        app_say("USB PORT", "COMPUTER");
    }
    us.try_t = plat_ms();
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}

/* ---------------------------------------------------------------------------------------------------------------- */
/* the WAVs made into the VOX's bank (the site's vox.html, done on the FM-1) */
static const uint32_t UJ_RATES[6] = {22050u, 16000u, 14000u, 12000u, 11025u, 8000u};
static const int16_t UJ_STEP[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767};
static const int8_t UJ_ADJ[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
enum { UJ_OFF, UJ_HEAD, UJ_ERASE, UJ_TABLE, UJ_MEASURE, UJ_ENCODE, UJ_COMMIT };
typedef struct {
    uint32_t rate, frames, at;           /* its rate, frames, where its PCM begins in the file */
    uint16_t fb;                         /* bytes a frame */
    uint8_t ch, bits, flt;
} us_wav_t;
static struct {
    uint8_t st, k, nk;
    uint32_t rate, total, sect, nsect;
    us_wav_t w[VX_N];
    uint32_t n[VX_N], doff[VX_N], soff[VX_N];
    float gain[VX_N];
    FIL f;
    uint32_t left, bp, bl;               /* frames still to read; the read buffer's place and bytes */
    uint32_t j, acc, step;               /* outputs made; the resampler's fraction and step (12 bits) */
    float a, b, last, peak, e2;
    uint32_t cnt;
    int32_t pred;
    uint32_t idx;
    uint8_t byte, nib;
    uint32_t wo, so, wl, sl;             /* where the ADPCM and the seek table go; bytes waiting in wb / sb */
    uint8_t wb[256], sb[256];
} uj;
#define UJ_RB lb_bu_buf                  /* (the read buffer: backup.c's, never used while the port is a host) */
#define UJ_RBN 3840u

static int us_job_on(void) { return uj.st != UJ_OFF; }
static void us_job_stop(const char *why)
{
    if (uj.st >= UJ_MEASURE && uj.st <= UJ_ENCODE)
        f_close(&uj.f);
    if (uj.st != UJ_OFF) {
        uj.st = UJ_OFF;
        vx_scan();
        app_say("VOX NOT LOADED", why);
        us_say(why);
    }
}

static uint32_t uj_le(const uint8_t *p, uint32_t n)
{
    uint32_t v = 0, i;
    for (i = n; i-- > 0u;)
        v = v << 8 | p[i];
    return v;
}
static const char *uj_wav(FIL *f, us_wav_t *w)   /* its header: 0, or what is wrong */
{
    uint8_t h[40];
    UINT got;
    uint32_t at = 12u, sz, fmt = 0u;
    w->rate = 0u;
    if (f_read(f, h, 12u, &got) != FR_OK || got != 12u || memcmp(h, "RIFF", 4u) || memcmp(h + 8, "WAVE", 4u))
        return "NOT A WAV";
    for (;;) {
        if (f_lseek(f, at) != FR_OK || f_read(f, h, 8u, &got) != FR_OK || got != 8u)
            return w->rate ? "NO SOUND IN IT" : "NOT A WAV";
        sz = uj_le(h + 4, 4u);
        if (!memcmp(h, "fmt ", 4u)) {
            if (f_read(f, h, sz < 40u ? sz : 40u, &got) != FR_OK || got < 16u)
                return "NOT A WAV";
            fmt = uj_le(h, 2u);
            if (fmt == 0xFFFEu && got >= 26u)
                fmt = uj_le(h + 24, 2u);
            w->ch = (uint8_t)uj_le(h + 2, 2u);
            w->rate = uj_le(h + 4, 4u);
            w->bits = (uint8_t)uj_le(h + 14, 2u);
            w->flt = (uint8_t)(fmt == 3u);
            if (fmt != 1u && fmt != 3u)
                return fmt == 0x55u ? "MP3: MAKE IT A WAV" : "COMPRESSED: USE PCM";
            if (!w->ch || w->rate < 4000u || w->rate > 192000u ||
                (w->flt ? w->bits != 32u : w->bits != 8u && w->bits != 16u && w->bits != 24u && w->bits != 32u))
                return "THIS WAV WON'T PLAY";
            w->fb = (uint16_t)(w->ch * (w->bits / 8u));
        } else if (!memcmp(h, "data", 4u)) {
            if (!w->rate)
                return "NOT A WAV";
            w->at = at + 8u;
            w->frames = sz / w->fb;
            return w->frames < 64u ? "TOO SHORT" : 0;
        }
        at += 8u + sz + (sz & 1u);
    }
}
static float uj_one(const uint8_t *p, const us_wav_t *w)   /* a channel's sample, -1..1 */
{
    if (w->flt) {
        float v;
        uint32_t u = uj_le(p, 4u);
        memcpy(&v, &u, 4u);
        return v != v ? 0.0f : v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
    }
    if (w->bits == 8u)
        return (float)((int32_t)p[0] - 128) * (1.0f / 128.0f);
    if (w->bits == 16u)
        return (float)(int16_t)uj_le(p, 2u) * (1.0f / 32768.0f);
    if (w->bits == 24u)
        return (float)((int32_t)(uj_le(p, 3u) << 8) >> 8) * (1.0f / 8388608.0f);
    return (float)(int32_t)uj_le(p, 4u) * (1.0f / 2147483648.0f);
}
static int uj_next(float *x)             /* the next frame, mono: 1; 0 at its end (or a read failed: uj.st off) */
{
    const us_wav_t *w = &uj.w[uj.k];
    if (!uj.left)
        return 0;
    if (uj.bp + w->fb > uj.bl) {
        UINT got;
        uint32_t want = UJ_RBN / w->fb * w->fb;
        if (want > uj.left * w->fb)
            want = uj.left * w->fb;
        if (f_read(&uj.f, UJ_RB, want, &got) != FR_OK || got < w->fb) {
            uj.left = 0u;
            return 0;
        }
        uj.bp = 0u;
        uj.bl = got;
    }
    {
        const uint8_t *p = UJ_RB + uj.bp;
        float v = uj_one(p, w);
        if (w->ch > 1u)
            v = 0.5f * (v + uj_one(p + w->bits / 8u, w));
        *x = v;
    }
    uj.bp += w->fb;
    uj.left--;
    return 1;
}
static int uj_wr(uint32_t off, uint8_t *p, uint32_t n)   /* into the zone: 0 done */
{
    uint32_t i, k, at, o;
    for (i = 0; i < n; i += k) {
        at = VX_ZB + off + i;
        o = at & 0xFFFu;
        k = 4096u - o < n - i ? 4096u - o : n - i;
        if ((at < PLAT_DATA_LO || at >= PLAT_DATA_HI) && o <= 0xF06u && o + k > 0xF06u && p[i + 0xF06u - o] == 'A')
            p[i + 0xF06u - o] = 0x40u;   /* (no "AT" at an XDATA sector's 0xF06: the update loader's mark) */
        if (plat_data_write(at, p + i, k))
            return 1;
    }
    return 0;
}
static uint32_t uj_n_at(uint32_t k, uint32_t r)   /* WAV k's samples at rate r */
{
    return (uint32_t)((float)uj.w[k].frames * (float)r / (float)uj.w[k].rate);
}
static uint32_t uj_layout(uint32_t r, int keep)   /* the bank's bytes at rate r (keep: its places noted) */
{
    uint32_t k, off = 16u + 168u * uj.nk, n;
    for (k = 0; k < uj.nk; k++) {
        n = uj_n_at(k, r);
        off = (off + 3u) & ~3u;
        if (keep) {
            uj.n[k] = n;
            uj.doff[k] = off;
        }
        off += (n + 1u) / 2u;
        off = (off + 3u) & ~3u;
        if (keep)
            uj.soff[k] = off;
        off += 4u * ((n + 511u) / 512u);
    }
    return off;
}
static void uj_name(uint32_t k, char *nm)   /* the file's name, without its folder or .WAV, 12 letters upper case */
{
    const char *p = us.pk[k], *s = us_strrchr(p, '/');
    uint32_t i = 0;
    s = s ? s + 1 : p;
    memset(nm, 0, 12u);
    for (; *s && s[0] != '.' && i < 12u; s++) {
        char c = *s >= 'a' && *s <= 'z' ? (char)(*s - 32) : *s;
        nm[i++] = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ? c : ' ';
    }
    if (!i)
        memcpy(nm, "VOX", 3u);
}
static void uj_slot(uint32_t k)          /* its row of the bank's table */
{
    bank_slot_t s;
    uint32_t n = uj.n[k], bars = UB_BARS[us.pb[k]], i;
    memset(&s, 0, sizeof s);
    uj_name(k, s.name);
    if (us.pb[k] == UB_AUTO) {           /* (the bars that make it nearest 160 BPM, as the page's AUTO) */
        float d = (float)n / (float)uj.rate, best = 1.0f, b;
        for (b = 2.0f; b <= 4.0f; b *= 2.0f) {
            float e1 = 240.0f * b / d - 160.0f, e0 = 240.0f * best / d - 160.0f;
            if ((e1 < 0.0f ? -e1 : e1) < (e0 < 0.0f ? -e0 : e0))
                best = b;
        }
        bars = (uint32_t)best;
    }
    s.bpm_x100 = 12000u;
    if (bars) {
        uint32_t v = (uint32_t)(24000.0f * (float)bars * (float)uj.rate / (float)n + 0.5f);
        s.bpm_x100 = v < 4000u ? 4000u : v > 30000u ? 30000u : v;
    }
    s.rate = uj.rate;
    s.len = n;
    s.data_off = uj.doff[k];
    s.data_len = (n + 1u) / 2u;
    s.bars = (uint8_t)(bars ? bars : 1u);
    s.nslices = 4u;
    s.rsv = (uint16_t)(VX_SEEK | (bars ? VX_TEMPO : 0u));
    for (i = 0; i <= BANK_SLICES; i++)
        s.slice[i] = i < 4u ? n * i / 4u : n;
    (void)uj_wr(16u + 168u * k, (uint8_t *)&s, sizeof s);
}
static int uj_open(uint32_t k)
{
    if (f_open(&uj.f, us.pk[k], FA_READ) != FR_OK || f_lseek(&uj.f, uj.w[k].at) != FR_OK)
        return 0;
    uj.left = uj.w[k].frames;
    uj.bp = uj.bl = 0u;
    return 1;
}
static void uj_flush(void)
{
    if (uj.wl && !uj_wr(uj.wo, uj.wb, uj.wl))
        uj.wo += uj.wl;
    if (uj.sl && !uj_wr(uj.so, uj.sb, uj.sl))
        uj.so += uj.sl;
    uj.wl = uj.sl = 0u;
}
static void uj_put(float y)              /* one sample encoded (and the seek table's point before it) */
{
    int32_t s = (int32_t)(y * 32767.0f + (y < 0.0f ? -0.5f : 0.5f)), d, step, diff;
    uint32_t code = 0u;
    s = s > 32767 ? 32767 : s < -32768 ? -32768 : s;
    if (!(uj.j & 511u)) {
        uj.sb[uj.sl++] = (uint8_t)uj.pred;
        uj.sb[uj.sl++] = (uint8_t)((uint32_t)uj.pred >> 8);
        uj.sb[uj.sl++] = (uint8_t)uj.idx;
        uj.sb[uj.sl++] = 0u;
    }
    step = UJ_STEP[uj.idx];
    d = s - uj.pred;
    diff = step >> 3;
    if (d < 0) {
        code = 8u;
        d = -d;
    }
    if (d >= step) { code |= 4u; d -= step; diff += step; }
    if (d >= step >> 1) { code |= 2u; d -= step >> 1; diff += step >> 1; }
    if (d >= step >> 2) { code |= 1u; diff += step >> 2; }
    uj.pred = code & 8u ? uj.pred - diff : uj.pred + diff;
    uj.pred = uj.pred > 32767 ? 32767 : uj.pred < -32768 ? -32768 : uj.pred;
    {
        int32_t ni = (int32_t)uj.idx + UJ_ADJ[code & 7u];
        uj.idx = (uint32_t)(ni < 0 ? 0 : ni > 88 ? 88 : ni);
    }
    if (!uj.nib) {
        uj.byte = (uint8_t)code;
        uj.nib = 1u;
    } else {
        uj.wb[uj.wl++] = (uint8_t)(uj.byte | code << 4);
        uj.nib = 0u;
    }
    uj.j++;
    if (uj.wl >= sizeof uj.wb || uj.sl >= sizeof uj.sb)
        uj_flush();
}

static void us_job_start(void)
{
    static FIL f;
    uint32_t k, r;
    const char *bad = 0;
    if (playing_now()) {
        app_say("STOP FIRST", "TO LOAD THE VOX");
        return;
    }
    if (us.sd != 1 || !us.np) {
        app_say("USB", us.sd == 1 ? "PICK WAVS: REC" : "NO STICK");
        return;
    }
    memset(&uj, 0, sizeof uj);
    uj.nk = us.np;
    for (k = 0; k < uj.nk && !bad; k++) {
        if (f_open(&f, us.pk[k], FA_READ) != FR_OK)
            bad = "NOT FOUND";
        else {
            bad = uj_wav(&f, &uj.w[k]);
            f_close(&f);
        }
    }
    if (bad) {
        const char *nm = us_strrchr(us.pk[k - 1u], '/');
        app_say(bad, nm ? nm + 1 : us.pk[k - 1u]);
        us_say(bad);
        return;
    }
    for (r = 0; r < 6u && uj_layout(UJ_RATES[r], 0) > VX_CAP; r++)
        ;
    if (r == 6u) {
        app_say("TOO LONG", "EVEN AT 8 KHZ");
        us_say("TOO LONG: PICK FEWER");
        return;
    }
    uj.rate = UJ_RATES[r];
    uj.total = uj_layout(uj.rate, 1);
    uj.nsect = (uj.total + 4095u) / 4096u;
    uj.st = UJ_HEAD;
    us_say("ERASING");
}
static uint32_t us_job_pct(void)         /* how far, 0..100 */
{
    uint32_t done = 0, all = 0, k;
    if (uj.st == UJ_OFF)
        return 0u;
    if (uj.st <= UJ_TABLE)
        return uj.sect * 10u / (uj.nsect ? uj.nsect : 1u);
    for (k = 0; k < uj.nk; k++) {
        all += 2u * uj.n[k];
        done += k < uj.k ? 2u * uj.n[k] : 0u;
    }
    if (uj.k < uj.nk)
        done += uj.st == UJ_MEASURE ? (uint32_t)((float)(uj.w[uj.k].frames - uj.left) * (float)uj.n[uj.k] /
                                                 (float)uj.w[uj.k].frames) : uj.n[uj.k] + uj.j;
    return 10u + (uint32_t)(90.0f * (float)done / (float)(all ? all : 1u));
}
static void us_job_step(void)            /* a pass's work: ~15 ms */
{
    uint32_t t0 = plat_ms(), k;
    if (playing_now()) {
        us_job_stop("PLAY: STOP FIRST");
        return;
    }
    if (us.sd != 1 && uj.st != UJ_COMMIT) {
        us_job_stop("STICK LOST");
        return;
    }
    ui.redraw |= RG_BLOCKS;
    if (uj.st == UJ_HEAD) {              /* (the bank's header first: the old VOX gone at once) */
        if (plat_data_erase(VX_ZB)) {
            us_job_stop("FLASH FAILED");
            return;
        }
        vx_scan();
        uj.sect = 1u;
        uj.st = UJ_ERASE;
        return;
    }
    if (uj.st == UJ_ERASE) {
        while (uj.sect < uj.nsect && plat_ms() - t0 < 15u)
            if (plat_data_erase(VX_ZB + 4096u * uj.sect++)) {
                us_job_stop("FLASH FAILED");
                return;
            }
        if (uj.sect >= uj.nsect)
            uj.st = UJ_TABLE;
        return;
    }
    if (uj.st == UJ_TABLE) {
        for (k = 0; k < uj.nk; k++)
            uj_slot(k);
        uj.k = 0u;
        if (!uj_open(0u)) {
            us_job_stop("NOT READ");
            return;
        }
        uj.st = UJ_MEASURE;
        us_say("READING");
        return;
    }
    if (uj.st == UJ_MEASURE) {           /* its level: the peak and the RMS */
        float x;
        while (plat_ms() - t0 < 15u) {
            uint32_t m;
            for (m = 0; m < 256u && uj_next(&x); m++) {
                float a = x < 0.0f ? -x : x;
                uj.peak = a > uj.peak ? a : uj.peak;
                uj.e2 += x * x;
                uj.cnt++;
            }
            if (m < 256u)
                break;
        }
        if (uj.left)
            return;
        {
            float rms = uj.cnt ? uj.e2 / (float)uj.cnt : 0.0f, g = 1.0f;
            rms = rms > 1e-12f ? brk_exp2f_c(0.5f * brk_log2f_c(rms)) : 0.0f;
            if (rms > 1e-5f)
                g = 0.2f / rms;          /* (-14 dB RMS, about the page's -14 LUFS) */
            if (uj.peak > 1e-5f && g > 0.98f / uj.peak)
                g = 0.98f / uj.peak;
            uj.gain[uj.k] = g > 16.0f ? 16.0f : g;
        }
        f_close(&uj.f);
        if (!uj_open(uj.k)) {
            us_job_stop("NOT READ");
            return;
        }
        uj.j = uj.acc = 0u;
        uj.step = (uint32_t)((float)uj.w[uj.k].rate * 4096.0f / (float)uj.rate + 0.5f);
        uj.pred = 0;
        uj.idx = 0u;
        uj.nib = 0u;
        uj.wl = uj.sl = 0u;
        uj.wo = uj.doff[uj.k];
        uj.so = uj.soff[uj.k];
        uj.a = uj.b = uj.last = 0.0f;
        if (uj.step < 4096u) {           /* (up: between two samples) */
            (void)uj_next(&uj.a);
            uj.b = uj.a;
            (void)uj_next(&uj.b);
        }
        uj.st = UJ_ENCODE;
        us_say("WRITING");
        return;
    }
    if (uj.st == UJ_ENCODE) {
        uint32_t n = uj.n[uj.k], fade = n / 8u < 64u ? n / 8u : 64u;
        float g = uj.gain[uj.k];
        while (uj.j < n && plat_ms() - t0 < 15u) {
            uint32_t m;
            for (m = 0; m < 128u && uj.j < n; m++) {
                float y, x;
                if (uj.step >= 4096u) {  /* (down: the source's samples in its span averaged) */
                    uint32_t adv, i;
                    float s = 0.0f;
                    uj.acc += uj.step;
                    adv = uj.acc >> 12;
                    uj.acc &= 4095u;
                    for (i = 0; i < adv; i++) {
                        if (uj_next(&x))
                            uj.last = x;
                        s += uj.last;
                    }
                    y = adv ? s / (float)adv : uj.last;
                } else {
                    y = uj.a + (uj.b - uj.a) * (float)uj.acc * (1.0f / 4096.0f);
                    uj.acc += uj.step;
                    while (uj.acc >= 4096u) {
                        uj.acc -= 4096u;
                        uj.a = uj.b;
                        if (!uj_next(&uj.b))
                            uj.b = uj.a;
                    }
                }
                y *= g;
                if (uj.j < fade)
                    y *= (float)uj.j / (float)fade;
                else if (n - 1u - uj.j < fade)
                    y *= (float)(n - 1u - uj.j) / (float)fade;
                uj_put(y > 1.0f ? 1.0f : y < -1.0f ? -1.0f : y);
            }
        }
        if (uj.j < n)
            return;
        if (uj.nib)
            uj.wb[uj.wl++] = uj.byte;
        uj_flush();
        f_close(&uj.f);
        if (++uj.k < uj.nk) {
            if (!uj_open(uj.k)) {
                us_job_stop("NOT READ");
                return;
            }
            uj.peak = uj.e2 = 0.0f;
            uj.cnt = 0u;
            uj.st = UJ_MEASURE;
            us_say("READING");
            return;
        }
        uj.st = UJ_COMMIT;
        return;
    }
    if (uj.st == UJ_COMMIT) {            /* the header last, its CRC from what the flash holds */
        bank_header_t h;
        const uint8_t *p = plat_data(VX_ZB + 16u);
        h.magic = BANK_MAGIC;
        h.version = (uint16_t)BANK_VERSION;
        h.nslots = (uint16_t)uj.nk;
        h.data_size = uj.total - 16u;
        h.crc32 = p ? crc32_of(p, h.data_size) : 0u;
        uj.st = UJ_OFF;
        if (plat_data_write(VX_ZB, &h, sizeof h)) {
            vx_scan();
            us_job_stop("FLASH FAILED");
            return;
        }
        vx_scan();
        if (!vx_n) {
            app_say("VOX NOT LOADED", "CHECK FAILED");
            us_say("CHECK FAILED");
            return;
        }
        for (k = 0; k < VX_N; k++)
            vx_cfg_default(&vxs.c[k]);
        vxs.sel = 0u;
        set_dirty = 1u;
        {
            char t[20];
            t[0] = 0;
            int_text((int32_t)vx_n, t);
            text_cat(t, vx_n > 1u ? " SAMPLES" : " SAMPLE");
            app_say("VOX LOADED", t);
            us_say("LOADED: SEQ, THE LOOPS");
        }
    }
}

/* ---------------------------------------------------------------------------------------------------------------- */
static void usb_loop(void)               /* every pass of the main loop (app_loop) */
{
    int m = plat_usb_host_msg();
    if (us.port == UP_STICK) {
        if (m == USBH_MSG_DRIVE)
            us_mount();
        else if (m == USBH_MSG_LOST) {
            us.sd = 0;
            us.n = 0u;
            us_say("STICK OUT");
            app_say("USB STICK", "OUT");
        } else if (us.sd != 1 && plat_drive_usb() && plat_ms() - us.try_t > 1500u)
            us_mount();
    }
    if (uj.st != UJ_OFF)
        us_job_step();
}

static void us_move(int32_t d)
{
    int32_t c = (int32_t)us.cur + (d > 0 ? 1 : -1);
    if (!us.n)
        return;
    us.cur = (uint8_t)(c < 0 ? 0 : c >= (int32_t)us.n ? us.n - 1u : (uint32_t)c);
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}
static void us_rec(void)                 /* REC: a folder opened, a WAV picked or let go */
{
    const us_ent_t *e;
    uint32_t i;
    int k;
    if (us_job_on() || us.sd != 1 || !us.n)
        return;
    e = &us.e[us.cur];
    if (e->dir) {
        char p[US_PATH];
        us_path(p, e->nm);
        us_strcpy(us.cwd, p);
        us_list();
        ui.redraw |= RG_BLOCKS | RG_FOOT;
        return;
    }
    k = us_pick_of(e->nm);
    if (k >= 0) {                        /* (let go: the ones after it move up) */
        for (i = (uint32_t)k; i + 1u < us.np; i++) {
            us_strcpy(us.pk[i], us.pk[i + 1u]);
            us.pb[i] = us.pb[i + 1u];
        }
        us.np--;
    } else if (us.np >= VX_N)
        app_say("8 PICKED", "REC: LET ONE GO");
    else {
        us_path(us.pk[us.np], e->nm);
        us.pb[us.np++] = UB_AUTO;
    }
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}
static void us_up(void)                  /* OCT-: the folder above */
{
    char *s;
    if (us_job_on() || us.sd != 1 || !us.cwd[0])
        return;
    s = us_strrchr(us.cwd, '/');
    if (s)
        *s = 0;
    us_list();
    ui.redraw |= RG_BLOCKS | RG_FOOT;
}
static int us_cur_pick(void)
{
    return us.sd == 1 && us.n && !us.e[us.cur].dir ? us_pick_of(us.e[us.cur].nm) : -1;
}
static int us_enc(int k, int32_t d)      /* the USB tab's knobs */
{
    if (k == EN_SELECT || k == EN_ALGO)
        us_move(d);
    else if (k == EN_K1)
        us_port_set(d > 0 ? UP_STICK : UP_COMPUTER);
    else if (k == EN_K2) {
        int p = us_cur_pick();
        if (p >= 0 && !us_job_on()) {
            int32_t b = (int32_t)us.pb[p] + (d > 0 ? 1 : -1);
            us.pb[p] = (uint8_t)(b < 0 ? 0 : b >= UB_N ? UB_N - 1 : b);
            ui.redraw |= RG_BLOCKS | RG_FOOT;
        }
    }
    return 1;
}
static const char *us_kname(int i)
{
    return i == 0 ? "PORT" : i == 1 ? "BARS" : "";
}
static void us_value(int i, char *t)
{
    int p = us_cur_pick();
    t[0] = 0;
    if (i == 0)
        text_cat(t, us.port == UP_STICK ? "STICK" : "COMPUTER");
    else if (i == 1)
        text_cat(t, p >= 0 ? UB_NAME[us.pb[p]] : "-");
}

static void us_band(int32_t top)         /* the USB tab's rows (44..192) */
{
    uint32_t i, rows = 8u;
    char t[48];
    t[0] = 0;
    if (us.port != UP_STICK)
        text_cat(t, "USB PORT: COMPUTER");
    else if (us.sd == 1) {
        text_cat(t, "STICK  /");
        text_cat(t, us.cwd[0] ? us.cwd + 1 : "");
    } else
        text_cat(t, "STICK: LOOKING");
    cv_text(4, 46 - top, &FONT_T, t, us.sd == 1 ? C_WHITE : C_GRAY);
    if (us.np) {
        t[0] = 0;
        int_text((int32_t)us.np, t);
        text_cat(t, " PICKED");
        cv_text(236 - text_w(&FONT_T, t), 46 - top, &FONT_T, t, C_HI);
    }
    if (uj.st != UJ_OFF) {               /* loading: how far */
        uint32_t pc = us_job_pct();
        cv_rect(4, 90 - top, 232, 14, C_BLOCK);
        cv_rect(4, 90 - top, (int32_t)(232u * pc / 100u), 14, C_HI);
        t[0] = 0;
        text_cat(t, us.said);
        text_cat(t, "  ");
        int_text((int32_t)(uj.k < uj.nk ? uj.k + 1u : uj.nk), t + us_strlen(t));
        text_cat(t, "/");
        int_text((int32_t)uj.nk, t + us_strlen(t));
        cv_text(4, 70 - top, &FONT_T, t, C_WHITE);
        cv_text(4, 116 - top, &FONT_XS, "DO NOT PULL THE STICK OUT", C_AMB);
        return;
    }
    if (us.port != UP_STICK) {
        cv_text(4, 66 - top, &FONT_XS, "K1: STICK (A USB STICK, FAT32, ON A POWERED", C_DIM);
        cv_text(4, 78 - top, &FONT_XS, "OTG Y-CABLE OR HUB: THE FM-1 GIVES IT NO POWER)", C_DIM);
        cv_text(4, 90 - top, &FONT_XS, "NO COMPUTER WHILE IT IS ON STICK", C_DIM);
    } else if (us.sd == 1 && us.n) {
        if (us.cur < us.top)
            us.top = us.cur;
        if (us.cur >= us.top + rows)
            us.top = (uint8_t)(us.cur - rows + 1u);
        for (i = 0; i < rows && us.top + i < us.n; i++) {
            const us_ent_t *e = &us.e[us.top + i];
            int32_t y = 60 - top + (int32_t)i * 13;
            int sel = us.top + i == us.cur, k = e->dir ? -1 : us_pick_of(e->nm);
            if (sel)
                cv_rect(2, y - 1, 236, 13, C_BLOCK);
            t[0] = 0;
            text_cat(t, e->dir ? "> " : "");
            text_cat(t, e->nm);
            cv_text(6, y, &FONT_T, t, e->dir ? C_AMB : k >= 0 ? C_HI : sel ? C_WHITE : C_GRAY);
            if (k >= 0) {
                t[0] = 0;
                int_text(k + 1, t);
                text_cat(t, " ");
                text_cat(t, UB_NAME[us.pb[k]]);
                cv_text(234 - text_w(&FONT_XS, t), y + 2, &FONT_XS, t, C_HI);
            }
        }
        if (us.more)
            cv_text(200, 164 - top, &FONT_XS, "+MORE", C_DIM);
    }
    if (us.said[0])
        cv_text(4, 166 - top, &FONT_XS, us.said, C_AMB);
    cv_text(4, 178 - top, &FONT_XS, us.sd == 1 ? "REC: OPEN / PICK  OCT-: UP  SAVE: LOAD INTO VOX"
                                               : "SEQ: HOME", C_DIM);
}

#ifdef PLAT_HOST
static int us_expect(const char *what, int *got)
{
    if (!us_strcmp(what, "usport"))
        *got = us.port;
    else if (!us_strcmp(what, "usmount"))
        *got = us.sd;
    else if (!us_strcmp(what, "usn"))
        *got = us.n;
    else if (!us_strcmp(what, "uscur"))
        *got = us.cur;
    else if (!us_strcmp(what, "uspick"))
        *got = us.np;
    else if (!us_strcmp(what, "usjob"))
        *got = uj.st;
    else if (!us_strcmp(what, "usrate"))
        *got = (int)uj.rate;
    else if (!us_strcmp(what, "clkerr"))   /* (LOAF BREAKER's clock fixes: the last 8th's distance, thousandths of a 16th) */
        *got = (int)(brk_sync_err() * 1000.0f);
    else if (!us_strcmp(what, "extrun"))
        *got = (int)ext.run;
    else if (!us_strcmp(what, "clkin"))
        *got = set.clk_in;
    else if (!us_strcmp(what, "pposn")) {   /* (the steps since PLAY) */
        brk_status_t bs;
        brk_status(&bs);
        *got = bs.play_pos;
    }
    else
        return 0;
    return 1;
}
#endif
