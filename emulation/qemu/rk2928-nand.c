/*
 * RK2928 NAND controller (NFC v6) with a Hynix H27UCG8T2ATR-like chip on CS0.
 * Test model for R104, included by rk2928.c. SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Checked against the factory driver rk292xnand_ko.ko, which runs on it under the 3.0 kernel.
 * NOT like the real parts: the ECC bytes are a hash, not BCH, and the scrambler sequence
 * is an own one, made from the start value in RANDMZ. So a wrong ECC mode, page layout,
 * start value or table is seen, but the real sequence and BCH polynomial are not tested.
 *
 * Environment:
 *  R104_NAND=file      contents, sparse, stored inverted (a hole is erased flash)
 *  R104_NAND_LOG=file  every program and erase, refused ones too, and a command count at exit
 *  R104_NAND_FLIPS=n   n wrong bits in every ECC step on every read (seen as corrected)
 *  R104_NAND_FLIPS_FROM=p  only from page p on
 *  R104_NAND_FLOAT=1   the bus has no pull-ups
 *  R104_NAND_RETRY=p:l,...  page p can be read only with read-retry level l (l=9: never)
 *  R104_NAND_ID6=x     sixth ID byte
 *  R104_NAND_REGS=1    also log every register write
 *  R104_NAND_OTP=n     the first n copies of the read-retry table are damaged
 */
#include <sys/mman.h>
#include "qemu/error-report.h"

#define N_PAGE   8192
#define N_RAW    (8192 + 640)
#define N_PPB    256
#define N_BLKS   4096
#define N_PAGES  (N_PPB * N_BLKS)

typedef struct Nfc {
    MemoryRegion mr;
    qemu_irq irq;
    QEMUTimer *xt;
    Bank *cru, *grf;
    uint32_t r[0x200], raw;
    uint8_t sram[0x1000];
    FILE *log;
    uint8_t *img;                       /* inverted */
    unsigned flips, otp_bad;
    bool bch_stuck;     /* as on the tablet: after a failed step the next corrections are wrong, until a step without errors */
    uint8_t id[8];
    GHashTable *lv;
    /* chip */
    uint8_t cmd, prev, out;             /* out: 'I'd 'S'tatus 'D'ata 0 */
    uint8_t adr[8]; int na;
    uint8_t cache[2][N_RAW], hard[2][N_RAW]; /* clean and with wrong bits */
    unsigned nflip[2][8]; int page[2];
    int pl, col, idp;
    uint8_t wl[2][N_RAW]; int wpage[2]; int wpl;
    int eb[4], neb; uint32_t wrand;
    int64_t busy_from, busy_to; QEMUTimer *rb;
    bool fail, wp_low, param, otp; int otpstep;
    uint8_t preg[256], shadow[256], pa;
    unsigned cnt[256], nprog, nerase, nrefused;
    bool warned;
} Nfc;

static const uint8_t nfc_rr_regs[8] = { 0xcc, 0xbf, 0xaa, 0xab, 0xcd, 0xad, 0xae, 0xaf };
static uint8_t nfc_rr(int lv, int reg) { return lv * 0x17 + reg * 0x0d + 0x31; }
static Nfc *the_nfc;

static void G_GNUC_PRINTF(2, 3) nlog(Nfc *s, const char *f, ...)
{
    va_list a;
    fprintf(s->log, "%7d ms ", (int)qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL));
    va_start(a, f); vfprintf(s->log, f, a); va_end(a);
    fputc('\n', s->log); fflush(s->log);
}

static void nfc_exit(void)
{
    Nfc *s = the_nfc;
    fprintf(s->log, "TOTAL program %u, erase %u, refused by WP# %u; commands:", s->nprog, s->nerase, s->nrefused);
    for (int i = 0; i < 256; i++) {
        if (s->cnt[i]) {
            fprintf(s->log, " %02x:%u", i, s->cnt[i]);
        }
    }
    fputc('\n', s->log); fflush(s->log);
}

static uint32_t mix(uint32_t h, uint32_t v)
{
    h ^= v; h *= 0x9e3779b1; h ^= h >> 15; h *= 0x85ebca77; h ^= h >> 13;
    return h;
}

static bool nchip_ready(Nfc *s)
{
    int64_t n = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    return n < s->busy_from || n >= s->busy_to;
}

/* tWB: the pin still says ready for 100 ns */
static void nchip_busy(Nfc *s, int us)
{
    s->busy_from = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 100;
    s->busy_to = s->busy_from + us * 1000LL;
    timer_mod(s->rb, s->busy_to);
}

static int nchip_level(Nfc *s)
{
    for (int l = 0; l < 8; l++) {
        int i;
        for (i = 0; i < 8 && s->preg[nfc_rr_regs[i]] == nfc_rr(l, i); i++) {
        }
        if (i == 8) {
            return l;
        }
    }
    return -1;
}

static void nchip_defaults(Nfc *s)
{
    for (int i = 0; i < 8; i++) {
        s->preg[nfc_rr_regs[i]] = nfc_rr(0, i);
    }
    memcpy(s->shadow, s->preg, 256);
    s->param = s->otp = false;
    s->otpstep = 0;
}

static void nchip_load(Nfc *s, int page)
{
    int p = page / N_PPB & 1, want;
    uint8_t *i = s->img + (uint64_t)page * N_RAW;

    page %= N_PAGES;
    s->page[p] = page;
    s->pl = p;
    s->col = 0;
    if (s->otp) {
        uint8_t *c = s->hard[p];
        memset(c, 0xff, N_RAW);
        if (page == 0x200) {
            c[0] = c[1] = 8;
            for (int k = 0; k < 8; k++) {
                for (int j = 0; j < 64; j++) {
                    c[2 + k * 128 + j] = nfc_rr(j / 8, j % 8);
                    c[2 + k * 128 + 64 + j] = ~nfc_rr(j / 8, j % 8);
                }
                if (k < s->otp_bad) {
                    c[2 + k * 128 + 13] ^= 4;
                }
            }
        }
        nlog(s, "read OTP page 0x%x", page);
        nchip_busy(s, 60);
        return;
    }
    if (getenv("R104_NAND_RDLOG")) nlog(s, "LOAD %d/%d", page / N_PPB, page % N_PPB);
    for (int j = 0; j < N_RAW; j++) {
        s->cache[p][j] = ~i[j];
    }
    memcpy(s->hard[p], s->cache[p], N_RAW);
    int flips_from = getenv("R104_NAND_FLIPS_FROM") ? atoi(getenv("R104_NAND_FLIPS_FROM")) : 0;
    want = GPOINTER_TO_INT(g_hash_table_lookup(s->lv, GINT_TO_POINTER(page)));
    /* steps do not matter here: spread evenly over 1098 byte pieces */
    for (int st = 0; st < 8; st++) {
        int n = page >= flips_from ? s->flips : 0;
        if (want != nchip_level(s) && !(want == 0 && nchip_level(s) == 0)) {
            n = 90;
        }
        s->nflip[p][st] = n;
        for (int k = 0; k < n; k++) {
            int b = st * 1098 + (k * 1093 / (n + 1)) % 1098;
            s->hard[p][b] ^= 1 << (mix(page + k, st) & 7);
        }
    }
    nchip_busy(s, 60);
}

static int nadr_page(uint8_t *a) { return a[0] | a[1] << 8 | (a[2] & 0xf) << 16; }

/* R104_NAND_CUT=n: power goes away in the middle of the n-th erase or program (both planes) */
static void nchip_cut(Nfc *s, bool erase)
{
    static int n; const char *e = getenv("R104_NAND_CUT");

    if (!e || ++n != atoi(e)) {
        return;
    }
    for (int k = 0; k < (erase ? s->neb : 2); k++) {
        int pg = erase ? s->eb[k] / N_PPB * N_PPB : s->wpage[k];
        for (int j = 0; pg >= 0 && j < (erase ? N_PPB : 1) * N_RAW; j++) {
            uint8_t *i = s->img + (uint64_t)pg * N_RAW + j, m = mix(n, j) >> 8;
            *i = erase ? *i & m : *i | (~s->wl[k][j] & m);
        }
        nlog(s, "POWER CUT during %s of block %d page %d", erase ? "erase" : "program", pg / N_PPB, pg % N_PPB);
    }
    _exit(9);
}

static void nchip_program(Nfc *s)
{
    nchip_cut(s, false);

    for (int p = 0; p < 2; p++) {
        uint8_t *i = s->img + (uint64_t)s->wpage[p] * N_RAW;
        bool re = false;
        if (s->wpage[p] < 0) {
            continue;
        }
        if (s->wp_low) {
            s->nrefused++;
            nlog(s, "PROGRAM page 0x%x (block %d) REFUSED BY WP#", s->wpage[p], s->wpage[p] / N_PPB);
        } else {
            for (int j = 0; j < N_RAW; j++) {
                re |= i[j] != 0;
                i[j] |= (uint8_t)~s->wl[p][j];
            }
            s->nprog++;
            nlog(s, "PROGRAM page 0x%x (block %d page %d) RANDMZ %08x BCHCTL %05x%s", s->wpage[p],
                 s->wpage[p] / N_PPB, s->wpage[p] % N_PPB, s->wrand, s->r[3], re ? " NOT ERASED BEFORE" : "");
        }
        s->wpage[p] = -1;
    }
    nchip_busy(s, 1000);
}

static void nchip_erase(Nfc *s)
{
    nchip_cut(s, true);
    for (int k = 0; k < s->neb; k++) {
        int b = s->eb[k] / N_PPB;
        if (s->wp_low) {
            s->nrefused++;
            nlog(s, "ERASE block %d REFUSED BY WP#", b);
            continue;
        }
        memset(s->img + (uint64_t)b * N_PPB * N_RAW, 0, (size_t)N_PPB * N_RAW);
        s->nerase++;
        nlog(s, "ERASE block %d", b);
    }
    s->neb = 0;
    nchip_busy(s, 3000);
}

static void nchip_cmd(Nfc *s, uint8_t c)
{
    s->cnt[c]++;
    if (!nchip_ready(s) && c != 0x70 && c != 0xff && c != 0x78) {
        nlog(s, "ERROR: command %02x while the chip is busy", c);
    }
    s->prev = s->cmd;
    s->cmd = c;
    switch (c) {
    case 0xff:
        nchip_defaults(s);
        s->out = 0; s->neb = 0; s->wpage[0] = s->wpage[1] = -1;
        nchip_busy(s, 20);
        break;
    case 0x90: s->out = 'I'; s->na = 0; s->idp = 0; break;
    case 0x70: s->out = 'S'; break;
    case 0x00: s->out = 'D'; s->na = 0; break;
    case 0x05: s->na = 0; break;
    case 0xe0:
        if (s->na >= 2) {
            s->col = s->adr[0] | s->adr[1] << 8;
        }
        s->out = 'D';
        break;
    case 0x30:
        if (s->neb) {                   /* 60 a 60 a 30: both planes */
            for (int k = 0; k < s->neb; k++) {
                nchip_load(s, s->eb[k]);
            }
            s->neb = 0;
        } else if (s->na >= 5) {
            int col = s->adr[0] | s->adr[1] << 8;
            nchip_load(s, nadr_page(s->adr + 2));
            s->col = col;
        } else {
            nlog(s, "ERROR: 30 after %d address bytes", s->na);
        }
        s->out = 'D';
        break;
    case 0x80: case 0x81: case 0x85: s->na = 0; s->out = 0; break;
    case 0x11: nchip_busy(s, 1); break;
    case 0x10: nchip_program(s); break;
    case 0x60: s->na = 0; break;
    case 0xd0: nchip_erase(s); break;
    case 0x36: s->param = true; s->na = 0; break;
    case 0x16:
        memcpy(s->preg, s->shadow, 256); s->param = false;
        if (s->preg[0xff] == 0x40 && s->preg[0xcc] == 0x4d) {
            s->otpstep = 1;
        } else if (nchip_level(s) < 0) {
            nlog(s, "ERROR: parameter registers hold no known level");
        } else {
            nlog(s, "read-retry level %d", nchip_level(s));
        }
        break;
    case 0x17: s->otpstep = s->otpstep == 1 ? 2 : 0; break;
    case 0x04: s->otpstep = s->otpstep == 2 ? 3 : 0; break;
    case 0x19: s->otp = s->otpstep == 3; if (!s->otp) { nlog(s, "ERROR: bad OTP sequence"); } break;
    case 0x38: nchip_defaults(s); nchip_busy(s, 20); break;
    default: nlog(s, "UNKNOWN command %02x after %02x", c, s->prev);
    }
}

static void nchip_addr(Nfc *s, uint8_t a)
{
    if (s->na < 8) {
        s->adr[s->na++] = a;
    }
    if (s->param) {
        s->pa = a; s->na = 0;
    } else if (s->cmd == 0x60 && s->na == 3) {
        if (s->neb < 4) {
            s->eb[s->neb++] = nadr_page(s->adr);
        }
    } else if ((s->cmd == 0x80 || s->cmd == 0x81) && s->na == 5) {
        int pg = nadr_page(s->adr + 2);
        s->wpl = pg / N_PPB & 1;
        s->wpage[s->wpl] = pg;
        s->col = s->adr[0] | s->adr[1] << 8;
        memset(s->wl[s->wpl], 0xff, N_RAW);
        s->wrand = 0;
    } else if (s->cmd == 0x85 && s->na == 2) {
        s->col = s->adr[0] | s->adr[1] << 8;
    } else if (s->cmd == 0x00 && s->na == 5) {
        int pg = nadr_page(s->adr + 2);     /* plane select after a two plane read */
        if (s->page[pg / N_PPB & 1] == pg) {
            s->pl = pg / N_PPB & 1;
            s->col = s->adr[0] | s->adr[1] << 8;
        }
    }
}

static uint8_t nchip_out(Nfc *s)
{
    if (!nchip_ready(s) && s->out != 'S') {
        nlog(s, "ERROR: data read while the chip is busy");
        return 0xaa;
    }
    switch (s->out) {
    case 'I':
        if (s->na && s->adr[0]) {
            return 0;
        }
        return s->id[s->idp++ & 7];
    case 'S': return (nchip_ready(s) ? 0x60 : 0) | (s->wp_low ? 0 : 0x80) | s->fail;
    case 'D': return s->col < N_RAW ? s->hard[s->pl][s->col++] : 0xff;
    }
    return 0xff;
}

static void nchip_in(Nfc *s, uint8_t v)
{
    if (s->param) {
        s->shadow[s->pa] = v;
    } else if (s->cmd == 0x80 || s->cmd == 0x81 || s->cmd == 0x85) {
        if (s->col < N_RAW) {
            s->wl[s->wpl][s->col++] = v;
        }
    } else {
        nlog(s, "ERROR: data %02x written after command %02x", v, s->cmd);
    }
}

/* ---- controller ---- */
static int nfc_strength(Nfc *s)
{
    return (s->r[3] & 0x40000 ? 40 : 16) + (s->r[3] & 0x10 ? (s->r[3] & 0x40000 ? 20 : 8) : 0);
}

static void nfc_ecc(uint8_t *b, int strength, uint8_t *e, int n)
{
    uint32_t h = strength;
    for (int i = 0; i < 1028; i += 4) {
        h = mix(h, ldl_le_p(b + i));
    }
    for (int i = 0; i < n; i++) {
        h = mix(h, i); e[i] = h;
    }
}

static void nfc_scramble(Nfc *s, uint8_t *b, int len, int step)
{
    uint32_t v = s->r[0x150 / 4], h = mix(v & 0xffff, step);
    if (v >> 30 != 3) {
        return;
    }
    for (int i = 0; i < len; i++) {
        h = mix(h, i); b[i] ^= h;
    }
}

static void nfc_irq(Nfc *s)
{
    qemu_set_irq(s->irq, (s->raw & s->r[0x16c / 4]) != 0);
}

/* R/B# went high: the factory driver sleeps on this interrupt after an erase or a program */
static void nfc_rb(void *o)
{
    Nfc *s = o;

    s->raw |= 2;
    nfc_irq(s);
}

static void nfc_xfer(void *o)
{
    Nfc *s = o;
    uint32_t fl = s->r[2], dma = s->r[4];
    bool wr = fl & 2, use_dma = dma & 4;
    int n = use_dma ? fl >> 22 & 0x1f : MAX(fl >> 5 & 3, 1);
    int str = nfc_strength(s), eb = str * 14 / 8, len = 1028 + eb, ostep = str <= 24 ? 64 : 128, base = s->col / len;

    if (!nchip_ready(s)) {
        nlog(s, "ERROR: transfer while the chip is busy");
    }
    if (use_dma && wr == !!(dma & 2)) {
        nlog(s, "ERROR: DMA direction");
    }
    for (int i = 0; i < n; i++) {
        uint8_t b[1300], c[1300], e[128], sys[4];
        int k = (fl >> 4 & 1) + i;
        if (wr) {
            if (use_dma) {
                cpu_physical_memory_read(s->r[5] + i * 1024, b, 1024);
                cpu_physical_memory_read(s->r[6] + i * ostep, b + 1024, 4);
            } else {
                memcpy(b, s->sram + k * 1024, 1024);
                stl_le_p(b + 1024, s->r[(0x200 + k * 0x30) / 4]);
            }
            s->wrand = s->r[0x150 / 4];
            nfc_ecc(b, str, b + 1028, eb);
            /* R104_NAND_PLAIN: odd pages are stored as a driver without the scrambler stores them */
            if (!getenv("R104_NAND_PLAIN") || !(s->wpage[s->wpl] & 1)) {
                nfc_scramble(s, b, len, base + i);
            }
            for (int j = 0; j < len; j++) {
                nchip_in(s, b[j]);
            }
            continue;
        }
        int col = s->col, st = base + i, cntr = 0;
        bool bad = col + len > N_RAW || s->out != 'D';
        if (!(s->r[0] & 0xff)) {
            /* no chip selected: pull-ups, or R104_NAND_FLOAT=1 for a bus without them */
            memset(b, getenv("R104_NAND_FLOAT") ? 0x5a : 0xff, sizeof(b));
            bad = str != 40 || b[0] != 0xff;
            memcpy(c, b, sizeof(c));
        } else if (!bad) {
            for (int j = 0; j < len; j++) {
                c[j] = s->cache[s->pl][col + j];
                b[j] = nchip_out(s);
                cntr += ctpop8(b[j] ^ c[j]);
            }
            nfc_scramble(s, b, len, st);
            nfc_scramble(s, c, len, st);
            nfc_ecc(c, str, e, eb);
            /* 0xff is a code word of the 40 bit mode */
            bad = memcmp(e, c + 1028, eb) || cntr > str;
            if (bad && str == 40 && cntr <= str) {
                bad = false;
                for (int j = 0; j < len; j++) { bad |= c[j] != 0xff; }
            }
        } else {
            memset(b, 0xaa, sizeof(b));
        }
        memcpy(sys, bad ? b + 1024 : c + 1024, 4);
        if (use_dma) {
            cpu_physical_memory_write(s->r[5] + i * 1024, bad || (s->bch_stuck && cntr) ? b : c, 1024);
            cpu_physical_memory_write(s->r[6] + i * ostep, sys, 4);
        } else {
            memcpy(s->sram + k * 1024, bad || (s->bch_stuck && cntr) ? b : c, 1024);
            s->r[(0x200 + k * 0x30) / 4] = ldl_le_p(sys);
        }
        if (s->bch_stuck && !bad && cntr) {
            nlog(s, "ERROR: BCH engine not reset after a failed step, wrong data reported as corrected");
        }
        s->bch_stuck = bad || (s->bch_stuck && cntr);
        uint32_t *t = &s->r[8 + i / 2], v = bad ? 7 : 1 | (cntr & 31) << 3;
        if (i & 1) {
            *t = (*t & ~(0x1fffu << 13 | 1u << 29)) | v << 13 | (bad ? 0 : (uint32_t)(cntr >> 5 & 1) << 29);
        } else {
            *t = (*t & ~(0x1fffu | 1u << 27)) | v | (bad ? 0 : (uint32_t)(cntr >> 5 & 1) << 27);
        }
    }
    s->r[2] = (fl & ~4u) | 1 << 20;
    if (use_dma) {
        s->r[7] = (s->r[7] & ~0x1f0000u) | n << 16;
        s->raw |= 1;
        nfc_irq(s);
    }
}

static bool nfc_pins(Nfc *s)
{
    const char *w = NULL;

    if (s->cru->r[0xe4 / 4] & (1 << 9)) {
        w = "clock gate CLKGATE_CON5 bit 9 is closed";
    } else if ((s->grf->r[0xc4 / 4] & 0xffff) != 0x5555 || (s->grf->r[0xc8 / 4] & 0x3fff) != 0x1555) {
        w = "pins are not routed to the NAND controller";
    }
    if (w && !s->warned) {
        nlog(s, "ERROR: %s", w);
        s->warned = true;
    }
    return !w;
}

static uint64_t nfc_read(void *o, hwaddr a, unsigned sz)
{
    Nfc *s = o;

    if (!nfc_pins(s)) {
        return 0;
    }
    if (a >= 0x1000 && a < 0x2000) {
        return ldn_le_p(s->sram + (a & 0xfff), sz);
    }
    if (a >= 0x800 && a < 0x1000) {
        uint32_t v = 0;
        if ((a >> 8 & 7) || (a & 0xff) >= 4 || !(s->r[0] & 1)) {
            return 0xffffffff;
        }
        v = nchip_out(s);               /* one cycle per access, only the low byte counts */
        return v;
    }
    if (a >= 0x800) {
        return 0;
    }
    switch (a & ~3) {
    case 0x000: return (s->r[0] & ~0x200u) | (nchip_ready(s) ? 0x200 : 0);
    case 0x160: return 6 << 16;
    case 0x170: return 0;
    case 0x174: return s->raw | (nchip_ready(s) ? 2 : 0);
    }
    return s->r[a / 4];
}

static void nfc_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    Nfc *s = o;

    if (!nfc_pins(s)) {
        return;
    }
    if (a >= 0x1000 && a < 0x2000) {
        stn_le_p(s->sram + (a & 0xfff), sz, v);
        return;
    }
    if (a >= 0x800) {
        if ((a >> 8 & 7) || a >= 0x1000 || !(s->r[0] & 1)) {
            return;
        }
        switch (a & 0xfc) {
        case 0: nchip_in(s, v); break;
        case 4: nchip_addr(s, v); break;
        case 8: nchip_cmd(s, v); break;
        }
        return;
    }
    if (getenv("R104_NAND_REGS")) {
        nlog(s, "REG %03x = %08x", (int)a, (uint32_t)v);
    }
    switch (a) {
    case 0x000:
        if (s->wp_low != !(v & 0x100)) {
            s->wp_low = !(v & 0x100);
            nlog(s, "WP# is now %s", s->wp_low ? "LOW, the chip refuses to write" : "HIGH, the chip can write");
        }
        break;
    case 0x008:
        if (v & 1) {
            timer_del(s->xt);
        }
        v &= ~((1u << 20) | 1);
        if (v & 4) {
            int n = s->r[4] & 4 ? v >> 22 & 0x1f : 1;
            timer_mod(s->xt, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + n * 20000);
        } else {
            v |= 1u << 20;                      /* idle: the loader waits for this before it programs */
        }
        break;
    case 0x00c:
        break;
    case 0x170: s->raw &= ~v; nfc_irq(s); return;
    case 0x01c: v = 0; break;
    }
    s->r[a / 4] = v;
    if (a == 0x16c) {
        nfc_irq(s);
    }
}

static const MemoryRegionOps nfc_ops = {
    .read = nfc_read, .write = nfc_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1, .valid.max_access_size = 4,
};

/* A new image gets the ID block of the tablet (sector 512 + 16 spare bytes) in blocks 0 to 4. */
static void nfc_idb(Nfc *s, const char *f)
{
    g_autofree char *d = NULL;
    gsize n;

    if (!g_file_get_contents(f, &d, &n, NULL) || s->img[0]) {
        return;
    }
    int from = atoi(getenv("R104_NAND_IDB_FROM") ?: "0");   /* the module of the tablet finds it in block 1, block 0 is damaged */

    for (int b = from; b < from + 5; b++) {
        for (int k = 0; k + 1 < n / 528; k += 2) {
            uint8_t st[1028 + 42];
            uint8_t *q = s->img + ((uint64_t)b * N_PPB + k / 4) * N_RAW + (k / 2 & 1) * sizeof(st);
            memcpy(st, d + k * 528, 512); memcpy(st + 512, d + (k + 1) * 528, 512);
            memcpy(st + 1024, d + k * 528 + 512, 2); memcpy(st + 1026, d + (k + 1) * 528 + 512, 2);
            nfc_ecc(st, 24, st + 1028, 42);
            for (int j = 0; j < sizeof(st); j++) {
                q[j] = ~st[j];
            }
        }
    }
}

static void nfc_create(Bank *cru, Bank *grf, qemu_irq irq)
{
    Nfc *s = the_nfc = g_new0(Nfc, 1);
    const char *e = getenv("R104_NAND_LOG");
    static const uint8_t id[8] = { 0xad, 0xde, 0x94, 0xda, 0x74, 0xc4 };
    int fd = open(getenv("R104_NAND"), O_RDWR | O_CREAT, 0644);
    size_t sz = (size_t)N_PAGES * N_RAW;

    s->cru = cru; s->grf = grf; s->irq = irq;
    s->log = e ? fopen(e, "w") : stderr;
    if (fd < 0 || ftruncate(fd, sz)) {
        error_report("R104_NAND"); exit(1);
    }
    s->img = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    memcpy(s->id, id, 8);
    if ((e = getenv("R104_NAND_ID6"))) { s->id[5] = strtol(e, NULL, 0); }
    if ((e = getenv("R104_NAND_FLIPS"))) { s->flips = atoi(e); }
    if ((e = getenv("R104_NAND_OTP"))) { s->otp_bad = atoi(e); }
    s->lv = g_hash_table_new(NULL, NULL);
    for (e = getenv("R104_NAND_RETRY"); e && *e; e = strchr(e, ',') ? strchr(e, ',') + 1 : NULL) {
        char *q;
        int p = strtol(e, &q, 0);
        g_hash_table_insert(s->lv, GINT_TO_POINTER(p), GINT_TO_POINTER(atoi(q + 1)));
    }
    if ((e = getenv("R104_NAND_IDB"))) { nfc_idb(s, e); }
    s->rb = timer_new_ns(QEMU_CLOCK_VIRTUAL, nfc_rb, s);
    s->wpage[0] = s->wpage[1] = s->page[0] = s->page[1] = -1;
    s->wp_low = false;
    s->r[0] = 0x100;
    nchip_defaults(s);
    s->xt = timer_new_ns(QEMU_CLOCK_VIRTUAL, nfc_xfer, s);
    memory_region_init_io(&s->mr, NULL, &nfc_ops, s, "nandc", 0x4000);
    memory_region_add_subregion(get_system_memory(), 0x10500000, &s->mr);
    atexit(nfc_exit);
}
