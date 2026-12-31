/*
 * Test model of Rockchip RK2928 for the R104 stage 0 kernel (QEMU 8.2.2).
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Real parts: Cortex-A9 r3p0, A9 private block at 0x1013c000 (SCU, GIC),
 * 1 GiB RAM at 0x60000000, UART2 (16550), timer0 and timer1 (DW APB, 24 MHz).
 * Everything else in 0x10000000-0x20ffffff is "unimplemented": it reads as
 * zero and is logged with -d unimp. Clocks, pads and power are not modelled.
 *
 * RK2928_FULL=1 in the environment adds what the factory 3.0 kernel needs:
 * SDMMC0 with a card (-drive if=sd), secure state and banked GIC registers, L2 controller, internal SRAM and
 * plain register storage for CRU (PLLs always locked), GRF and DDR blocks.
 */
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/timer.h"
#include "qemu/units.h"
#include "hw/arm/boot.h"
#include "hw/loader.h"
#include "hw/boards.h"
#include "hw/char/serial.h"
#include "hw/cpu/a9mpcore.h"
#include "hw/irq.h"
#include "hw/misc/unimp.h"
#include "hw/qdev-properties.h"
#include "hw/sysbus.h"
#include "hw/usb/hcd-dwc2.h"
#include "hw/sd/sd.h"
#include "sysemu/blockdev.h"
#include "sysemu/block-backend.h"
#include "exec/address-spaces.h"
#include "sysemu/sysemu.h"
#include "target/arm/cpu.h"

/*
 * CRU_CLKSEL2 (0x4c) bit 4 (timer0) / bit 5 (timer1): 0 = 24 MHz crystal,
 * 1 = peri_pclk. The 3.0 kernel selects peri_pclk, 148 MHz in its boot log.
 */
static uint32_t clksel2;
#define TICK_HZ (clksel2 & (1u << s->sel) ? 148500000 : 24000000)

typedef struct DWTimer {
    MemoryRegion mr;
    QEMUTimer *t;
    qemu_irq irq;
    int64_t start;          /* time when the counter held "from" */
    uint32_t load, ctrl, from, stopped;
    bool raw;
    int sel;
} DWTimer;

static void dwt_irq(DWTimer *s)
{
    qemu_set_irq(s->irq, s->raw && !(s->ctrl & 4) && (s->ctrl & 1));
}

static void dwt_run(DWTimer *s, uint32_t from, int64_t now)
{
    s->from = from;
    s->start = now;
    timer_mod(s->t, now + muldiv64((uint64_t)from + 1,
                                   NANOSECONDS_PER_SECOND, TICK_HZ));
}

static void dwt_expire(void *o)
{
    DWTimer *s = o;

    s->raw = true;
    dwt_run(s, s->ctrl & 2 ? s->load : 0xffffffff,
            qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
    dwt_irq(s);
}

static uint32_t dwt_cur(DWTimer *s)
{
    if (!(s->ctrl & 1)) {
        return s->stopped;
    }
    return s->from - (uint32_t)muldiv64(
        qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) - s->start, TICK_HZ,
        NANOSECONDS_PER_SECOND);
}

static uint64_t dwt_read(void *o, hwaddr a, unsigned sz)
{
    DWTimer *s = o;

    switch (a) {
    case 0x00: return s->load;
    case 0x04: return dwt_cur(s);
    case 0x08: return s->ctrl;
    case 0x0c: s->raw = false; dwt_irq(s); return 0;
    case 0x10: return s->raw && !(s->ctrl & 4);
    }
    return 0;
}

static void dwt_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    DWTimer *s = o;
    uint32_t old = s->ctrl;

    if (a == 0x00) {
        s->load = v;                    /* used at the next enable or wrap */
    } else if (a == 0x08) {
        if ((old & 1) && !(v & 1)) {
            s->stopped = dwt_cur(s);
            timer_del(s->t);
            s->raw = false;
        }
        s->ctrl = v & 7;
        if (!(old & 1) && (v & 1)) {
            dwt_run(s, s->load, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
        dwt_irq(s);
    }
}

static const MemoryRegionOps dwt_ops = {
    .read = dwt_read, .write = dwt_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static void dwt_create(const char *name, hwaddr base, int sel, qemu_irq irq)
{
    DWTimer *s = g_new0(DWTimer, 1);

    s->irq = irq;
    s->sel = sel;
    s->t = timer_new_ns(QEMU_CLOCK_VIRTUAL, dwt_expire, s);
    memory_region_init_io(&s->mr, NULL, &dwt_ops, s, name, 0x1000);
    memory_region_add_subregion(get_system_memory(), base, &s->mr);
}

/* Register storage. "masked": bits 31:16 of a write enable bits 15:0. */
typedef struct Bank {
    MemoryRegion mr;
    const char *name;
    bool masked, cru, pctl, log;
    uint32_t r[0x400];
} Bank;

static uint64_t bank_read(void *o, hwaddr a, unsigned sz)
{
    Bank *b = o;
    uint32_t v = b->r[a >> 2];

    if (b->cru && a < 0x40 && (a & 0xf) == 4) {
        v |= 1 << 10;                   /* PLL lock */
    }
    return v;
}

static void bank_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    Bank *b = o;
    uint32_t *r = &b->r[a >> 2], m = v >> 16;

    if (b->cru && a >= 0x110 && a < 0x134) {
        qemu_log_mask(LOG_UNIMP, "%s: soft reset +0x%03x = 0x%08x\n",
                      b->name, (unsigned)a, (unsigned)v);
    }
    if (b->log) {
        qemu_log_mask(LOG_UNIMP, "%s: +0x%03x = 0x%08x\n", b->name, (unsigned)a,
                      (unsigned)v);
    }
    *r = b->masked ? (*r & ~m) | (v & m) : v;
    if (b->cru && a == 0x4c) {
        clksel2 = *r;
    }
    if (b->pctl && a == 0x44) {         /* power-up sequence: done at once */
        b->r[0x48 / 4] |= 1;
    }
    if (b->pctl && a == 0x04) {         /* SCTL request -> STAT, at once */
        static const uint8_t stat[8] = { 0, 1, 3, 5, 3 };
        b->r[2] = stat[v & 7];
    } else if (b->pctl && a == 0x40) {
        *r &= ~(1u << 31);              /* MCMD: command done */
    }
}

static const MemoryRegionOps bank_ops = {
    .read = bank_read, .write = bank_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static Bank *bank_create(const char *name, hwaddr base, bool masked, bool cru)
{
    Bank *b = g_new0(Bank, 1);

    b->name = name;
    b->masked = masked;
    b->cru = cru;
    memory_region_init_io(&b->mr, NULL, &bank_ops, b, name, 0x1000);
    memory_region_add_subregion(get_system_memory(), base, &b->mr);
    return b;
}

/*
 * LCDC, window 0 in 32 bpp only. The registers take effect at REG_CFG_DONE.
 * The picture is shown only when everything the panel needs is on: clock
 * gates, LVDS transmitter, panel enable (GPIO3_D2 low), backlight enable
 * (GPIO3_C5 high) and PWM0 with a level that gives light. The reason for a dark screen
 * is logged with -d unimp. The frame period follows from the CRU registers.
 */
typedef struct Lcdc {
    MemoryRegion mr;
    QEMUTimer *t;
    uint32_t r[0x40], act[0x40];
    Bank *cru, *grf, *gpio3, *pwm0;
    const char *why;
} Lcdc;

static uint32_t lcdc_dclk(Lcdc *s)
{
    uint32_t sel = s->cru->r[(0x44 + 27 * 4) / 4];
    uint32_t *p = &s->cru->r[sel & 1 ? 12 : 8];
    uint64_t vco = 24000000ull * (p[0] & 0xfff);

    vco /= MAX(p[1] & 0x3f, 1) * MAX(p[0] >> 12 & 7, 1) * MAX(p[1] >> 6 & 7, 1);
    return vco / ((sel >> 8 & 0xff) + 1);
}

static const char *lcdc_dark(Lcdc *s)
{
    uint32_t *g = &s->cru->r[0xd0 / 4], *io = s->gpio3->r, *p = s->pwm0->r;
    uint32_t lvds = s->grf->r[0x150 / 4];

    if ((s->act[0] & (1 << 22)) || !(s->act[0] & 1)) {
        return "standby or window off";
    }
    if ((g[3] & 3) || (g[6] & 0x3003) || (g[0] & (1 << 11))) {
        return "clock gate closed";
    }
    if ((lvds & 0x3c1) != 0xc0) {
        return "LVDS off";
    }
    if (!(io[1] & (1 << 26)) || (io[0] & (1 << 26))) {
        return "panel enable GPIO3_D2 is not low";
    }
    if (!(io[1] & (1 << 21)) || !(io[0] & (1 << 21))) {
        return "backlight enable GPIO3_C5 is not high";
    }
    if ((s->grf->r[0xb4 / 4] >> 4 & 3) != 1) {
        return "GPIO0_D2 is not PWM0";
    }
    if ((p[3] & 9) != 9 || p[1] >= p[2]) {
        return "PWM0 off or dark";
    }
    return NULL;
}

/* What the panel shows, once per second of guest time: <RK2928_LCDC>-<sec>.ppm */
static void lcdc_shot(void *o)
{
    Lcdc *s = o;
    int64_t now = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    uint32_t ha = s->act[0x64 / 4], va = s->act[0x6c / 4];
    int w = (ha & 0xfff) - (ha >> 16 & 0xfff), h = (va & 0xfff) - (va >> 16 & 0xfff);
    const char *why = lcdc_dark(s);

    if (why != s->why) {
        qemu_log_mask(LOG_UNIMP, "lcdc: at %d ms: %s\n", (int)(now / SCALE_MS),
                      why ? why : "picture on");
        s->why = why;
    }
    timer_mod(s->t, now + NANOSECONDS_PER_SECOND);
    if (!why && w > 0 && h > 0) {
        g_autofree char *n = g_strdup_printf("%s-%d.ppm", getenv("RK2928_LCDC"),
                                             (int)(now / NANOSECONDS_PER_SECOND));
        g_autofree uint32_t *l = g_new(uint32_t, w);
        FILE *f = fopen(n, "wb");

        if (!f) {
            return;
        }
        fprintf(f, "P6 %d %d 255\n", w, h);
        for (int y = 0; y < h; y++) {
            cpu_physical_memory_read(s->act[0x1c / 4] +
                                     y * (s->act[0x24 / 4] & 0xffff) * 4, l, w * 4);
            for (int x = 0; x < w; x++) {
                uint32_t p = le32_to_cpu(l[x]);
                fputc(p >> 16 & 0xff, f);
                fputc(p >> 8 & 0xff, f);
                fputc(p & 0xff, f);
            }
        }
        fclose(f);
    }
}

static int64_t lcdc_frame(Lcdc *s, int64_t t)
{
    uint64_t dots = (uint64_t)(s->act[0x60 / 4] >> 16) * (s->act[0x68 / 4] >> 16);

    if (!dots || (s->act[0] & (1 << 22)) || (s->cru->r[0xdc / 4] & 2)) {
        return 0;
    }
    return t / (int64_t)MAX(dots * 1000000000ull / lcdc_dclk(s), 1);
}

static int64_t lcdc_seen;

static uint64_t lcdc_read(void *o, hwaddr a, unsigned sz)
{
    Lcdc *s = o;

    if (a == 0x10) {
        return (s->r[4] & ~0xfu) |
            (lcdc_frame(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL)) != lcdc_seen ? 2 : 0);
    }
    return a < 0x100 ? s->r[a >> 2] : 0;
}

static void lcdc_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    Lcdc *s = o;

    if (a >= 0x100) {
        return;
    }
    s->r[a >> 2] = v;
    qemu_log_mask(LOG_UNIMP, "lcdc: +0x%02x = 0x%08x\n", (unsigned)a, (unsigned)v);
    if (a == 0x10) {
        s->r[4] &= 0xfffff0f0;
        if (v & (1 << 9)) {
            lcdc_seen = lcdc_frame(s, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL));
        }
    } else if (a == 0xa0) {
        memcpy(s->act, s->r, sizeof(s->act));
    }
}

static const MemoryRegionOps lcdc_ops = {
    .read = lcdc_read, .write = lcdc_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static Bank *gpio3_regs;

static void lcdc_create(Bank *cru, Bank *grf)
{
    Lcdc *s = g_new0(Lcdc, 1);

    s->cru = cru;
    s->grf = grf;
    s->gpio3 = gpio3_regs = g_new0(Bank, 1);
    s->pwm0 = bank_create("pwm", 0x20050000, false, false);
    s->cru->log = s->grf->log = s->pwm0->log = true;
    s->why = "";
    memory_region_init_io(&s->mr, NULL, &lcdc_ops, s, "lcdc", 0x1000);
    memory_region_add_subregion(get_system_memory(), 0x1010e000, &s->mr);
    s->t = timer_new_ns(QEMU_CLOCK_VIRTUAL, lcdc_shot, s);
    timer_mod(s->t, NANOSECONDS_PER_SECOND / 4);
}

/* USR at +0x7c: transmit FIFO empty and not full, never busy */
static uint64_t uext_read(void *o, hwaddr a, unsigned sz)
{
    return a == 0x7c - 0x20 ? 6 : 0;
}

static void uext_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
}

static const MemoryRegionOps uext_ops = {
    .read = uext_read, .write = uext_write, .endianness = DEVICE_LITTLE_ENDIAN,
};

/*
 * DesignWare SD host, only the CPU-driven (PIO) subset. FIFO 256 words at
 * +0x200. Reads finish at once; every command index is logged with -d unimp.
 */
typedef struct DWMmc {
    MemoryRegion mr;
    SDBus bus;
    qemu_irq irq;
    uint32_t r[0x40];
    uint32_t left;                      /* bytes still to come from the card */
    uint32_t fifo[256], head, cnt;
    bool wr, autostop;
} DWMmc;

#define MMC_R(a) s->r[(a) >> 2]

static void dwmmc_irq(DWMmc *s)
{
    qemu_set_irq(s->irq, (MMC_R(0) & 0x10) && (MMC_R(0x44) & MMC_R(0x24)));
}

static int dwmmc_card(DWMmc *s, int cmd, uint32_t arg, uint8_t *rsp)
{
    SDRequest rq = { .cmd = cmd, .arg = arg };

    qemu_log_mask(LOG_UNIMP, "dwmmc: CMD%d arg 0x%08x\n", cmd, arg);
    return sdbus_do_command(&s->bus, &rq, rsp);
}

static void dwmmc_data_end(DWMmc *s)
{
    uint8_t rsp[16];

    MMC_R(0x44) |= 1 << 3;
    if (s->autostop) {
        dwmmc_card(s, 12, 0, rsp);
        MMC_R(0x44) |= 1 << 14;
    }
}

static void dwmmc_fill(DWMmc *s)
{
    uint32_t mark = ((MMC_R(0x4c) >> 16) & 0xfff) + 1;

    while (!s->wr && s->left && s->cnt < 256) {
        uint8_t b[4];
        sdbus_read_data(&s->bus, b, 4);
        s->fifo[(s->head + s->cnt++) % 256] = ldl_le_p(b);
        s->left -= 4;
        if (!s->left) {
            dwmmc_data_end(s);
        }
    }
    if (!s->wr && s->cnt >= mark) {
        MMC_R(0x44) |= 1 << 5;
    }
}

static void dwmmc_command(DWMmc *s, uint32_t v)
{
    uint8_t rsp[16] = { 0 };
    int n;

    if (v & (1 << 21)) {                /* clock update only */
        return;
    }
    n = dwmmc_card(s, v & 0x3f, MMC_R(0x28), rsp);
    MMC_R(0x44) |= 1 << 2;
    if ((v & (1 << 6)) && n <= 0) {
        MMC_R(0x44) |= 1 << 8;          /* response timeout */
        return;
    }
    if (n == 16) {
        for (int i = 0; i < 4; i++) {
            MMC_R(0x30 + 4 * i) = ldl_be_p(rsp + 12 - 4 * i);
        }
    } else if (n == 4) {
        MMC_R(0x30) = ldl_be_p(rsp);
    }
    if (v & (1 << 9)) {
        s->wr = v & (1 << 10);
        s->autostop = v & (1 << 12);
        s->left = MMC_R(0x20);
        s->head = s->cnt = 0;
        if (s->wr) {
            MMC_R(0x44) |= 1 << 4;
        }
        dwmmc_fill(s);
    }
}

static uint64_t dwmmc_read(void *o, hwaddr a, unsigned sz)
{
    DWMmc *s = o;
    uint32_t v = 0;

    if (a >= 0x200) {
        if (a < 0x300 && s->cnt) {
            v = s->fifo[s->head];
            s->head = (s->head + 1) % 256;
            s->cnt--;
            dwmmc_fill(s);
            dwmmc_irq(s);
        }
        return v;
    }
    switch (a) {
    case 0x40: return MMC_R(0x44) & MMC_R(0x24);
    case 0x48: return s->cnt << 17 | (s->cnt ? 0 : 4);
    case 0x50: return sdbus_get_inserted(&s->bus) ? 0 : 1;
    case 0x54: return 0;                /* the pin says "writable" */
    case 0x6c: return 0x5342240a;       /* assumed, the chip was never read */
    case 0x70: return 0x00c43cc1 | 2 << 16; /* external DMA interface */
    }
    return MMC_R(a);
}

static void dwmmc_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    DWMmc *s = o;

    if (a >= 0x200) {
        if (a < 0x300 && s->wr && s->left) {
            uint8_t b[4];
            stl_le_p(b, v);
            sdbus_write_data(&s->bus, b, 4);
            s->left -= 4;
            if (!s->left) {
                dwmmc_data_end(s);
            } else {
                MMC_R(0x44) |= 1 << 4;
            }
        }
    } else if (a == 0x44) {
        MMC_R(0x44) &= ~v;
        dwmmc_fill(s);
        if (s->wr && s->left) {
            MMC_R(0x44) |= 1 << 4;
        }
    } else if (a == 0x00) {
        if (v & 3) {
            s->left = s->cnt = 0;
        }
        MMC_R(0) = v & ~7;              /* resets finish at once */
    } else if (a == 0x2c) {
        if (v & (1u << 31)) {
            dwmmc_command(s, v);
        }
        MMC_R(0x2c) = v & ~(1u << 31);
    } else {
        MMC_R(a) = v;
    }
    dwmmc_irq(s);
}

static const MemoryRegionOps dwmmc_ops = {
    .read = dwmmc_read, .write = dwmmc_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1, .valid.max_access_size = 4,
    .impl.min_access_size = 4, .impl.max_access_size = 4,
};

static void dwmmc_create(DeviceState *parent, hwaddr base, qemu_irq irq)
{
    DWMmc *s = g_new0(DWMmc, 1);
    DriveInfo *di = drive_get(IF_SD, 0, 0);
    DeviceState *card;

    s->irq = irq;
    qbus_init(&s->bus, sizeof(s->bus), TYPE_SD_BUS, parent, "sd-bus");
    memory_region_init_io(&s->mr, NULL, &dwmmc_ops, s, "sdmmc0", 0x4000);
    memory_region_add_subregion(get_system_memory(), base, &s->mr);
    if (di) {
        card = qdev_new(TYPE_SD_CARD);
        qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(di),
                                &error_fatal);
        qdev_realize_and_unref(card, BUS(&s->bus), &error_fatal);
    }
}

/*
 * Touch part (R104 linux61/touch). GPIO bank 3, the "rk30" I2C controllers and
 * a FocalTech FT5406 at 0x38 on I2C2: reset GPIO3_C3 (active low), interrupt
 * GPIO3_C7 (falling edge). Values come from the factory 3.0 kernel, which is
 * also run on this model. RK2928_TOUCH=n: taps start n s after the chip ID
 * was read. RK2928_NOTP=1: the chip does not answer. The controller needs GRF 0x144 bit 11 + n and the I2C pads.
 */
#define TP_RST 19
#define TP_INT 23

static Bank *grf_bank;

typedef struct Gpio {
    MemoryRegion mr;
    qemu_irq irq;
    uint32_t dr, ddr, inten, mask, level, pol, raw, in;
    int64_t rst_up;                     /* 0: chip is in reset */
} Gpio;
static Gpio gpio3 = { .in = 0xffffffff };

static uint32_t gpio_pins(Gpio *s)
{
    return (s->dr & s->ddr) | (s->in & ~s->ddr);
}

static uint32_t gpio_stat(Gpio *s)
{
    uint32_t p = gpio_pins(s), lv = ~(p ^ s->pol);

    return ((s->raw & s->level) | (lv & ~s->level)) & s->inten;
}

static void gpio_update(Gpio *s)
{
    qemu_set_irq(s->irq, (gpio_stat(s) & ~s->mask) != 0);
}

static void gpio_change(Gpio *s, uint32_t old)
{
    uint32_t p = gpio_pins(s), ch = old ^ p;

    s->raw |= ch & ~(p ^ s->pol) & s->level;
    if (!(p & (1u << TP_RST))) {
        s->rst_up = 0;
    } else if (!s->rst_up) {
        s->rst_up = qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL);
    }
    gpio_update(s);
}

static uint64_t gpio_read(void *o, hwaddr a, unsigned sz)
{
    Gpio *s = o;

    switch (a) {
    case 0x00: return s->dr;
    case 0x04: return s->ddr;
    case 0x30: return s->inten;
    case 0x34: return s->mask;
    case 0x38: return s->level;
    case 0x3c: return s->pol;
    case 0x40: return gpio_stat(s) & ~s->mask;
    case 0x44: return gpio_stat(s);
    case 0x50: return gpio_pins(s);
    }
    return 0;
}

static void gpio_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    Gpio *s = o;
    uint32_t old = gpio_pins(s);

    switch (a) {
    case 0x00: s->dr = v; break;
    case 0x04: s->ddr = v; break;
    case 0x30: s->inten = v; break;
    case 0x34: s->mask = v; break;
    case 0x38: s->level = v; break;
    case 0x3c: s->pol = v; break;
    case 0x4c: s->raw &= ~v; break;
    }
    if (gpio3_regs) {
        gpio3_regs->r[0] = s->dr;
        gpio3_regs->r[1] = s->ddr;
    }
    if (a <= 4 && old != gpio_pins(s)) {
        qemu_log_mask(LOG_UNIMP, "gpio3: pins 0x%08x -> 0x%08x at %" PRId64
                      " ms\n", old, gpio_pins(s),
                      qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL));
    }
    gpio_change(s, old);
}

static const MemoryRegionOps gpio_ops = {
    .read = gpio_read, .write = gpio_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static struct {
    uint8_t r[256], ptr;
    QEMUTimer *t;
    int step;
} ft;

/* the panel gives the short axis first */
static void ft_point(int n, int ev, int id, int x, int y)
{
    uint8_t *p = &ft.r[3 + 6 * n];

    p[0] = ev << 6 | y >> 8;
    p[1] = y;
    p[2] = id << 4 | x >> 8;
    p[3] = x;
}

static void ft_tick(void *o)
{
    static const int pos[5][2] = {
        { 10, 10 }, { 1013, 12 }, { 1010, 590 }, { 12, 588 }, { 512, 300 }
    };
    int n = ft.step / 8 % 6, k = ft.step % 8;   /* 5 frames down, 1 up, 2 idle */
    uint32_t old = gpio_pins(&gpio3);

    ft.step++;
    memset(&ft.r[3], 0xff, 30);
    ft.r[2] = 0;
    if (k < 6) {
        int ev = k == 0 ? 0 : k < 5 ? 2 : 1;
        if (n < 5) {
            ft_point(0, ev, 0, pos[n][0], pos[n][1]);
        } else {
            ft_point(0, ev, 0, 300, 200 + 5 * k);
            ft_point(1, ev, 1, 700, 400 - 5 * k);
        }
        ft.r[2] = k < 5 ? (n < 5 ? 1 : 2) : 0;
        if (gpio3.rst_up) {             /* one pulse per frame */
            gpio3.in &= ~(1u << TP_INT);
            gpio_change(&gpio3, old);
            old = gpio_pins(&gpio3);
            gpio3.in |= 1u << TP_INT;
            gpio_change(&gpio3, old);
        }
    }
    timer_mod(ft.t, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 60);
}

/* ready 200 ms after reset */
static bool ft_ack(void)
{
    return !getenv("RK2928_NOTP") && gpio3.rst_up && qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) -
           gpio3.rst_up > 200 * SCALE_MS;
}

/*
 * Camera part (R104 linux61/camera): GalaxyCore GC0308 at I2C1 0x21, power
 * down GPIO3_D7 (active high), and the CIF block at 0x1010a000, SPI 8.
 * A frame comes every 66 ms while: MCLK is 24 MHz (CLKSEL29 bit 7), the pin is
 * low, the sensor registers were written after its soft reset, the CIF gates
 * are open and the sync polarity is that of the sensor. Otherwise the reason
 * is logged. Colours are wrong if the byte order is not that of the sensor.
 * RK2928_NOCAM=1: the sensor does not answer. RK2928_CAMSTOP=n: no more frames
 * after n. All CIF register writes are logged as "cif:".
 */
#define CAM_PWDN 31

static struct {
    uint8_t r[2][256], ptr;
    int page, writes;
} gc = { .r = { { [0] = 0x9b } } };
static Bank *cam_cru;

static bool cam_awake(void)
{
    return !getenv("RK2928_NOCAM") && cam_cru &&
           (cam_cru->r[(0x44 + 29 * 4) / 4] & 0x80) &&
           !(gpio_pins(&gpio3) & (1u << CAM_PWDN));
}

static uint8_t gc_get(void)
{
    uint8_t v = gc.ptr == 0xfe ? gc.page : gc.r[gc.page][gc.ptr];

    gc.ptr++;
    return v;
}

static void gc_put(uint8_t v)
{
    qemu_log_mask(LOG_UNIMP, "gc0308: %02x=%02x\n", gc.ptr, v);
    if (gc.ptr == 0xfe) {
        gc.page = v & 1;
        if (v & 0x80) {
            memset(gc.r, 0, sizeof(gc.r));
            gc.r[0][0] = 0x9b;
            gc.writes = 0;
        }
    } else {
        if (gc.ptr) {
            gc.r[gc.page][gc.ptr] = v;
        }
        gc.writes++;
    }
    gc.ptr++;
}

typedef struct Cif {
    MemoryRegion mr;
    qemu_irq irq;
    QEMUTimer *t, *dma;
    uint32_t r[0x40];
    int n;
    const char *why;
} Cif;

static void cif_irq(Cif *s)
{
    qemu_set_irq(s->irq, (s->r[1] & s->r[2]) != 0);
}

static const char *cif_blind(Cif *s)
{
    uint32_t *g = &cam_cru->r[0xd0 / 4];

    if (!(s->r[0] & 1)) return "capture is off";
    if (!cam_awake()) return "sensor has no clock or is powered down";
    if (gc.writes < 250) return "sensor is not set up";
    if ((g[6] & 0x30) || (g[3] & 8) || (g[6] & 0x3000) || (g[3] & 1)) return "a CIF clock gate is closed";
    if (cam_cru->r[(0x44 + 30 * 4) / 4] & 0x100) return "pixel clock is inverted";
    if ((s->r[3] & 3) != 0) return "wrong sync polarity";
    if (s->r[3] & 0x9c) return "not a YUV 4:2:2 input";
    if (s->r[0x28 / 4] != (480 << 16 | 640) || s->r[0x44 / 4]) return "size is not 640x480";
    if (s->r[0x60 / 4] & 1) return "the last frame was not taken";
    return NULL;
}

/* bars: white, yellow, cyan, green, magenta, red, blue, black; full range */
static const uint8_t bar[8][3] = {
    { 255, 128, 128 }, { 226, 1, 149 }, { 179, 171, 1 }, { 150, 44, 21 },
    { 105, 212, 235 }, { 76, 85, 255 }, { 29, 255, 107 }, { 0, 128, 128 }
};

static void cif_px(int x, int y, int n, uint8_t *o)
{
    int bx = 20 + n * 16 % 560;

    if (gc.r[0][0x14] & 1) x = 639 - x;
    if (gc.r[0][0x14] & 2) y = 479 - y;
    memcpy(o, bar[x / 80], 3);
    if (y >= 420 && y < 460 && x >= bx && x < bx + 40) {
        o[0] = 200; o[1] = o[2] = 128;
    }
}

static void cif_dma(void *o)
{
    Cif *s = o;
    int vw = s->r[0x24 / 4], order = s->r[3] >> 5 & 3;
    bool c420 = s->r[3] >> 16 & 1, vu = s->r[3] >> 19 & 1;
    g_autofree uint8_t *l = g_malloc(640), *c = g_malloc(640);

    for (int y = 0; y < 480; y++) {
        for (int x = 0; x < 640; x += 2) {
            uint8_t a[3], b[3], in[4], cb, cr;
            cif_px(x, y, s->n, a);
            cif_px(x + 1, y, s->n, b);
            in[0] = a[0]; in[1] = a[1]; in[2] = b[0]; in[3] = a[2]; /* YUYV */
            int yo = order & 2 && order & 1 ? 0 : order == 1 ? 0 : 1;
            if (order == 3 || order == 1) {     /* luma first */
                l[x] = in[0]; l[x + 1] = in[2];
                cb = order == 3 ? in[1] : in[3]; cr = order == 3 ? in[3] : in[1];
            } else {
                l[x] = in[yo]; l[x + 1] = in[3];
                cb = order == 0 ? in[0] : in[2]; cr = order == 0 ? in[2] : in[0];
            }
            c[x] = vu ? cr : cb;
            c[x + 1] = vu ? cb : cr;
        }
        address_space_write(&address_space_memory, s->r[5] + y * vw,
                            MEMTXATTRS_UNSPECIFIED, l, 640);
        if (!c420 || !(y & 1)) {
            address_space_write(&address_space_memory,
                                s->r[6] + (c420 ? y / 2 : y) * vw,
                                MEMTXATTRS_UNSPECIFIED, c, 640);
        }
    }
    s->n++;
    s->r[0x60 / 4] |= 1;
    s->r[0x68 / 4] = 480;
    s->r[0x6c / 4] = 640;
    s->r[2] |= 1;
    cif_irq(s);
}

static void cif_frame(void *o)
{
    Cif *s = o;
    const char *why = cif_blind(s), *e = getenv("RK2928_CAMSTOP");

    if (!why && e && s->n >= atoi(e)) {
        why = "RK2928_CAMSTOP";
    }
    if (why != s->why) {
        qemu_log_mask(LOG_UNIMP, "cif at %" PRId64 " ms: %s\n",
                      qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL), why ? why : "frames");
        s->why = why;
    }
    timer_mod(s->t, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 66);
    if (!why) {
        s->r[2] |= 0x200;               /* input end, memory 1 ms later */
        cif_irq(s);
        timer_mod(s->dma, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + 1);
    }
}

static uint64_t cif_read(void *o, hwaddr a, unsigned sz)
{
    return a < 0x100 ? ((Cif *)o)->r[a / 4] : 0;
}

static void cif_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    Cif *s = o;

    if (a >= 0x100) {
        return;
    }
    qemu_log_mask(LOG_UNIMP, "cif: +0x%02x = 0x%08x\n", (unsigned)a, (unsigned)v);
    if (a == 8) {
        s->r[2] &= ~v;
    } else {
        s->r[a / 4] = v;
    }
    cif_irq(s);
}

static const MemoryRegionOps cif_ops = {
    .read = cif_read, .write = cif_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static void cif_create(DeviceState *gic, Bank *cru)
{
    Cif *s = g_new0(Cif, 1);

    cam_cru = cru;
    s->irq = qdev_get_gpio_in(gic, 8);
    s->t = timer_new_ms(QEMU_CLOCK_VIRTUAL, cif_frame, s);
    s->dma = timer_new_ms(QEMU_CLOCK_VIRTUAL, cif_dma, s);
    timer_mod(s->t, 66);
    memory_region_init_io(&s->mr, NULL, &cif_ops, s, "cif", 0x2000);
    memory_region_add_subregion(get_system_memory(), 0x1010a000, &s->mr);
}

/* ACT8931 on I2C0 as plain register storage: the 3.0 kernel polls it for ever */
static uint8_t act[256], act_ptr;

static uint8_t ft_get(void)
{
    if (ft.ptr == 0xa8 && getenv("RK2928_TOUCH") && !ft.t) {
        ft.t = timer_new_ms(QEMU_CLOCK_VIRTUAL, ft_tick, NULL);
        timer_mod(ft.t, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) +
                  1000 * atoi(getenv("RK2928_TOUCH")));
    }
    return ft.r[ft.ptr++];
}

typedef struct RkI2c {
    MemoryRegion mr;
    qemu_irq irq;
    int n, left_addr;
    int sel;                            /* 0 none, 1 touch, 2 ACT8931, 3 GC0308 */
    uint32_t r[9], tx[8], rx[8];
} RkI2c;

static void ri_irq(RkI2c *s)
{
    qemu_set_irq(s->irq, (s->r[6] & s->r[7]) != 0);
}

static int ri_dev(RkI2c *s, int addr)
{
    uint32_t mux = grf_bank->r[(s->n == 2 ? 0xd0 : 0xa8) / 4];
    bool pads = s->n == 2 ? (mux >> 8 & 0xf) == 0xf : true;
    bool sw = grf_bank->r[0x144 / 4] & (1u << (11 + s->n));
    bool ok = pads && sw && s->n == 2 && addr == 0x38 && ft_ack();

    if (sw && s->n == 0 && addr == 0x5b) {
        return 2;
    }
    if (sw && s->n == 1 && addr == 0x21 && cam_awake()) {
        return 3;
    }
    qemu_log_mask(LOG_UNIMP, "i2c%d: addr 0x%02x %s%s%s div 0x%08x\n", s->n,
                  addr, ok ? "ack" : "nak", pads ? "" : " (pads)",
                  sw ? "" : " (GRF)", s->r[1]);
    return ok;
}

static void ri_send(RkI2c *s, int cnt)
{
    for (int i = 0; i < cnt; i++) {
        uint8_t b = s->tx[i / 4] >> (i % 4 * 8);
        if (s->left_addr == 2) {        /* right after START */
            s->sel = ri_dev(s, b >> 1);
            s->left_addr = 1;
            if (!s->sel) {
                s->r[7] |= 1 << 6;
                return;
            }
        } else if (s->left_addr == 1) {
            *(s->sel == 1 ? &ft.ptr : s->sel == 3 ? &gc.ptr : &act_ptr) = b;
            s->left_addr = 0;
        } else if (s->sel == 2) {
            act[act_ptr++] = b;
        } else if (s->sel == 3) {
            gc_put(b);
        } else {
            qemu_log_mask(LOG_UNIMP, "ft: reg 0x%02x = 0x%02x\n", ft.ptr, b);
            ft.r[ft.ptr++] = b;
        }
    }
    s->r[7] |= 1 << 2;
}

static void ri_recv(RkI2c *s, int cnt)
{
    int mode = s->r[0] >> 1 & 3;

    if (mode == 1) {                    /* address, register, restart */
        s->sel = ri_dev(s, (s->r[2] & 0xff) >> 1);
        if (s->sel && s->r[3] & (1 << 24)) {
            *(s->sel == 1 ? &ft.ptr : s->sel == 3 ? &gc.ptr : &act_ptr) = s->r[3];
        }
    }
    if (!s->sel) {
        s->r[7] |= 1 << 6;
        return;
    }
    memset(s->rx, 0, sizeof(s->rx));
    for (int i = 0; i < cnt && i < 32; i++) {
        s->rx[i / 4] |= (uint32_t)(s->sel == 1 ? ft_get() : s->sel == 3 ? gc_get() : act[act_ptr++]) << (i % 4 * 8);
    }
    s->r[7] |= 1 << 3;
}

static uint64_t ri_read(void *o, hwaddr a, unsigned sz)
{
    RkI2c *s = o;

    if (a >= 0x200 && a < 0x220) {
        return s->rx[(a - 0x200) / 4];
    }
    return a <= 0x20 ? s->r[a / 4] : 0;
}

static void ri_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    RkI2c *s = o;

    if (a >= 0x100 && a < 0x120) {
        s->tx[(a - 0x100) / 4] = v;
        return;
    }
    if (a > 0x20) {
        return;
    }
    if (a == 0x1c) {
        s->r[7] &= ~v;
    } else {
        s->r[a / 4] = v;
    }
    if (a == 0 && (v & 1)) {
        if (v & 8) {
            s->left_addr = 2;
            s->r[7] |= 1 << 4;
        }
        if (v & 16) {
            s->r[7] |= 1 << 5;
        }
    } else if (a == 0x10 && (s->r[0] & 1)) {
        ri_send(s, v);
    } else if (a == 0x14 && (s->r[0] & 1)) {
        ri_recv(s, v);
    }
    ri_irq(s);
}

static const MemoryRegionOps ri_ops = {
    .read = ri_read, .write = ri_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static void touch_create(DeviceState *gic)
{
    static const struct { hwaddr base; int spi; } b[4] = {
        { 0x20072000, 24 }, { 0x20056000, 25 }, { 0x2005a000, 26 },
        { 0x2005e000, 27 }
    };
    MemoryRegion *sys = get_system_memory();

    for (int i = 0; i < 4; i++) {
        RkI2c *s = g_new0(RkI2c, 1);
        s->n = i;
        s->irq = qdev_get_gpio_in(gic, b[i].spi);
        memory_region_init_io(&s->mr, NULL, &ri_ops, s, "rk30-i2c", 0x1000);
        memory_region_add_subregion(sys, b[i].base, &s->mr);
    }
    gpio3.irq = qdev_get_gpio_in(gic, 39);
    memory_region_init_io(&gpio3.mr, NULL, &gpio_ops, &gpio3, "gpio3", 0x100);
    memory_region_add_subregion(sys, 0x20088000, &gpio3.mr);
    memset(&ft.r[3], 0xff, 30);
    ft.r[0x80] = 0x16;
    ft.r[0x88] = 0x0a;
    ft.r[0xa3] = 0x55;
    ft.r[0xa6] = 0x0e;
    ft.r[0xa8] = 0x79;
}

static void rk2928_init(MachineState *m)
{
    MemoryRegion *sys = get_system_memory(), *rom = g_new(MemoryRegion, 1);
    Object *cpu = object_new(ARM_CPU_TYPE_NAME("cortex-a9"));
    DeviceState *mp;
    bool full = getenv("RK2928_FULL") != NULL;
    Bank *cam = NULL;

    object_property_set_int(cpu, "midr", 0x413fc090, &error_fatal);
    object_property_set_int(cpu, "reset-cbar", 0x1013c000, &error_fatal);
    object_property_set_bool(cpu, "has_el3", full, &error_fatal);
    qdev_realize(DEVICE(cpu), NULL, &error_fatal);

    memory_region_add_subregion(sys, 0x60000000, m->ram);
    if (getenv("RK2928_ROM")) {     /* the DDR init looks for the size by wrap-around */
        MemoryRegion *wrap = g_new(MemoryRegion, 1);
        memory_region_init_alias(wrap, NULL, "ram-wrap", m->ram, 0, m->ram_size);
        memory_region_add_subregion(sys, 0xa0000000, wrap);
    }
    memory_region_init_ram(rom, NULL, "start-stub", 0x10000, &error_fatal);
    memory_region_add_subregion(sys, 0, rom);
    if (getenv("RK2928_ROM")) {     /* the board's own BootROM, runs from reset at 0 */
        rom_add_file_fixed(getenv("RK2928_ROM"), 0, -1);
    }
    create_unimplemented_device("rk2928-io", 0x10000000, 0x11000000);

    if (full) {
        MemoryRegion *imem = g_new(MemoryRegion, 1);
        MemoryRegion *uext = g_new0(MemoryRegion, 1);

        memory_region_init_ram(imem, NULL, "imem", 0x2000, &error_fatal);
        memory_region_add_subregion(sys, 0x10080000, imem);
        /* Start values are assumptions: GPLL 594 MHz, others 600, 1 GiB in 2 ranks */
        Bank *cru, *b = cru = bank_create("cru", 0x20000000, true, true);
        cam = cru;
        for (int i = 0; i < 4; i++) {
            b->r[i * 4] = 2 << 12 | 50;
            b->r[i * 4 + 1] = 1 << 12 | 1 << 6 | 1;
        }
        b->r[12] = 2 << 12 | 99;
        b->r[13] = 1 << 12 | 1 << 6 | 2;
        b->r[0x40 / 4] = getenv("RK2928_ROM") ? 0 : 0x1111;
        b->r[0x44 / 4 + 10] = 1 << 8 | 2 << 12 | 1; /* peri: 297, 148.5, 74 */
        b->r[0x44 / 4 + 11] = 1 << 6 | 15;  /* sdmmc: gpll / 16 */
        b = grf_bank = bank_create("grf", 0x20008000, true, false);
        b->r[0x1cc / 4] = 1 << 11 | 1 << 9 | 2 << 6;
        /* registers of the DW UART that a 16550 does not have */
        memory_region_init_io(uext, NULL, &uext_ops, NULL, "uart2-ext", 0xe0);
        memory_region_add_subregion(sys, 0x20068020, uext);
        if (getenv("RK2928_LCDC")) {
            lcdc_create(cru, b);
        }
        b = bank_create("ddr-pctl", 0x20004000, false, false);
        b->pctl = true;
        b->r[2] = getenv("RK2928_ROM") ? 0 : 3;
        b = bank_create("ddr-phy", 0x2000a000, false, false);
        for (int i = 0; i < 0x400; i++) {
            b->r[i] = 3;                /* training done */
        }
        sysbus_create_simple("l2x0", 0x10138000, NULL);
    }

    mp = qdev_new(TYPE_A9MPCORE_PRIV);
    qdev_prop_set_uint32(mp, "num-cpu", 1);
    qdev_prop_set_uint32(mp, "num-irq", 128);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(mp), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(mp), 0, 0x1013c000);
    sysbus_connect_irq(SYS_BUS_DEVICE(mp), 0,
                       qdev_get_gpio_in(DEVICE(cpu), ARM_CPU_IRQ));
    sysbus_connect_irq(SYS_BUS_DEVICE(mp), 1,
                       qdev_get_gpio_in(DEVICE(cpu), ARM_CPU_FIQ));

    serial_mm_init(sys, 0x20068000, 2, qdev_get_gpio_in(mp, 22), 1500000,
                   serial_hd(0), DEVICE_LITTLE_ENDIAN);
    if (full) {
        touch_create(mp);
        cif_create(mp, cam);
        dwmmc_create(mp, 0x10214000, qdev_get_gpio_in(mp, 14));
        /* USB host port; the PHY, its GRF bits and the port power are not modelled */
        DeviceState *usb = qdev_new(TYPE_DWC2_USB);
        object_property_add_const_link(OBJECT(usb), "dma-mr", OBJECT(sys));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(usb), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(usb), 0, 0x101c0000);
        sysbus_connect_irq(SYS_BUS_DEVICE(usb), 0, qdev_get_gpio_in(mp, 11));
    }
    dwt_create("timer0", 0x20044000, 4, qdev_get_gpio_in(mp, 28));
    dwt_create("timer1", 0x20046000, 5, qdev_get_gpio_in(mp, 29));
}

static void rk2928_machine_init(MachineClass *mc)
{
    mc->desc = "Rockchip RK2928 test model (R104 stage 0)";
    mc->init = rk2928_init;
    mc->max_cpus = 1;
    mc->default_ram_size = 1 * GiB;
    mc->default_ram_id = "ram";
    mc->ignore_memory_transaction_failures = false;
}
DEFINE_MACHINE("rk2928", rk2928_machine_init)
