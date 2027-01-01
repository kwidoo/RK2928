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
#include "sysemu/runstate.h"
#include "sysemu/reset.h"
#include "qemu/bitops.h"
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

static int (*gpio_hold)(void);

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
    if (b->cru && a >= 0xd0 && a < 0xf8) {
        qemu_log_mask(LOG_UNIMP, "R104: CLKGATE_CON%d write 0x%08x -> 0x%04x at %d ms\n", (int)(a - 0xd0) / 4, (unsigned)v, b->r[a / 4],
                      (int)qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL));
    }
    if (b->cru && (a == 0x100 || a == 0x104)) {
        qemu_log_mask(LOG_UNIMP, "R104: at %d ms global reset +0x%03x = 0x%04x, MODE 0x%04x, power hold %d\n", (int)qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL),
                      (unsigned)a, (unsigned)v, b->r[0x40 / 4],
                      gpio_hold ? gpio_hold() : -1);
        if (v == 0xeca8 && a == 0x104) {
            qemu_system_reset_request(SHUTDOWN_CAUSE_GUEST_RESET);
        }
    }
    if (b->cru && a == 0x4c) {
        clksel2 = *r;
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

static void cpu_do_reset(void *o) { cpu_reset(CPU(o)); }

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

static void lcdc_create(Bank *cru, Bank *grf)
{
    Lcdc *s = g_new0(Lcdc, 1);

    s->cru = cru;
    s->grf = grf;
    s->gpio3 = bank_create("gpio3", 0x20088000, false, false);
    s->pwm0 = bank_create("pwm", 0x20050000, false, false);
    s->cru->log = s->grf->log = s->gpio3->log = s->pwm0->log = true;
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
 * Power side of the R104: GPIO banks 0, 1 and 3, I2C0 with an ACT8931 at 0x5b, SARADC.
 * Environment: R104_CHARGER=1, R104_KEYS=1 (press the power key at 25 s, volume up at 27 s).
 * Every write to the PMIC and to GPIO1 is logged with -d unimp.
 */
static bool pmic_off;
static struct GpioBank {
    MemoryRegion mr;
    int n;
    uint32_t r[0x40], ext, raw;
    qemu_irq irq;
} *gpio_bank[4];

static uint32_t gpio_level(struct GpioBank *g)
{
    return (g->r[0] & g->r[1]) | (g->ext & ~g->r[1]);
}

static int gpio_hold_level(void)
{
    return gpio_level(gpio_bank[1]) >> 1 & 1;
}

/* edge bits are latched, level bits (type 0) follow the pin and its polarity */
static uint32_t gpio_raw(struct GpioBank *g)
{
    uint32_t edge = g->r[0x38 / 4], match = ~(gpio_level(g) ^ g->r[0x3c / 4]);

    return (g->raw & edge) | (match & ~edge & ~g->r[1]);
}

static uint32_t gpio_pending(struct GpioBank *g)
{
    return gpio_raw(g) & g->r[0x30 / 4] & ~g->r[0x34 / 4];
}

static void gpio_irq(struct GpioBank *g)
{
    qemu_set_irq(g->irq, gpio_pending(g) != 0);
}

static void gpio_input(struct GpioBank *g, int bit, bool v)
{
    uint32_t old = gpio_level(g), now, up;

    g->ext = deposit32(g->ext, bit, 1, v);
    now = gpio_level(g);
    up = g->r[0x3c / 4];
    g->raw |= g->r[0x38 / 4] & (((now & ~old) & up) | ((old & ~now) & ~up));
    gpio_irq(g);
}

static uint64_t gpio_read(void *o, hwaddr a, unsigned sz)
{
    struct GpioBank *g = o;

    switch (a) {
    case 0x40: return gpio_pending(g);
    case 0x44: return gpio_raw(g);
    case 0x50: return gpio_level(g);
    }
    return a < 0x100 ? g->r[a / 4] : 0;
}

static void gpio_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    struct GpioBank *g = o;
    bool was = gpio_level(g) & 2;

    if (g->n < 2) {
        qemu_log_mask(LOG_UNIMP, "gpio%d WRITE +0x%02x = 0x%08x\n", g->n, (unsigned)a, (unsigned)v);
    }
    if (a == 0x4c) {
        g->raw &= ~v;
    } else if (a < 0x100) {
        g->r[a / 4] = v;
    }
    gpio_irq(g);
    if (g->n == 1 && was && !(gpio_level(g) & 2)) {
        qemu_log_mask(LOG_UNIMP, "R104: GPIO1_A1 low, PMIC off bit %s\n", pmic_off ? "set" : "NOT set");
        qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
    }
}

static const MemoryRegionOps gpio_ops = {
    .read = gpio_read, .write = gpio_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1, .valid.max_access_size = 4,
    .impl.min_access_size = 4, .impl.max_access_size = 4,
};

static struct GpioBank *gpio_create(int n, hwaddr base, qemu_irq irq)
{
    struct GpioBank *g = g_new0(struct GpioBank, 1);

    g->n = n;
    g->irq = irq;
    g->ext = 0xffffffff;
    memory_region_init_io(&g->mr, NULL, &gpio_ops, g, "gpio", 0x1000);
    memory_region_add_subregion(get_system_memory(), base, &g->mr);
    return gpio_bank[n] = g;
}

typedef struct RkI2c {
    MemoryRegion mr;
    qemu_irq irq;
    uint32_t r[0x100];
    uint8_t reg[256];
} RkI2c;

#define I2C_R(a) s->r[(a) >> 2]

static void i2c_irq(RkI2c *s)
{
    qemu_set_irq(s->irq, (I2C_R(0x18) & I2C_R(0x1c)) != 0);
}

static uint64_t i2c_read(void *o, hwaddr a, unsigned sz)
{
    RkI2c *s = o;
    return s->r[a / 4];
}

static void i2c_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    RkI2c *s = o;
    uint8_t *b;
    int i;

    if (a == 0x1c) {
        I2C_R(0x1c) &= ~v;
        i2c_irq(s);
        return;
    }
    s->r[a / 4] = v;
    if (a == 0x00) {
        I2C_R(0x1c) |= (v & 9) == 9 ? 0x10 : 0;     /* START done */
        I2C_R(0x1c) |= (v & 0x11) == 0x11 ? 0x20 : 0; /* STOP done */
    } else if (a == 0x10 && v) {                    /* transmit TXDATA */
        b = (uint8_t *)&I2C_R(0x100);
        if (b[0] != 0x5b << 1) {
            I2C_R(0x1c) |= 0x40;
        } else {
            for (i = 2; i < v; i++) {
                qemu_log_mask(LOG_UNIMP, "act8931 WRITE 0x%02x: 0x%02x -> 0x%02x\n",
                              b[1] + i - 2, s->reg[(uint8_t)(b[1] + i - 2)], b[i]);
                s->reg[(uint8_t)(b[1] + i - 2)] = b[i];
            }
            if (s->reg[1] & 0x20) {
                pmic_off = true;
            }
            I2C_R(0x1c) |= 4;
        }
    } else if (a == 0x14 && v) {                    /* register read */
        b = (uint8_t *)&I2C_R(0x200);
        if ((I2C_R(0x08) & 0xfe) != 0x5b << 1) {
            I2C_R(0x1c) |= 0x40;
        } else {
            for (i = 0; i < v && i < 32; i++) {
                b[i] = s->reg[(uint8_t)(I2C_R(0x0c) + i)];
            }
            I2C_R(0x1c) |= 8;
        }
    }
    i2c_irq(s);
}

static const MemoryRegionOps i2c_ops = {
    .read = i2c_read, .write = i2c_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1, .valid.max_access_size = 4,
    .impl.min_access_size = 4, .impl.max_access_size = 4,
};

typedef struct Adc {
    MemoryRegion mr;
    qemu_irq irq;
    uint32_t ctrl, dly;
    uint32_t val[8];
} Adc;
static Adc *adc;

static uint64_t adc_read(void *o, hwaddr a, unsigned sz)
{
    Adc *s = o;
    return a == 0 ? s->val[s->ctrl & 7] : a == 8 ? s->ctrl : a == 12 ? s->dly : 0;
}

static void adc_write(void *o, hwaddr a, uint64_t v, unsigned sz)
{
    Adc *s = o;

    if (a == 8) {
        s->ctrl = v | (v & 8 ? 0x40 : 0);           /* conversion ends at once */
        qemu_set_irq(s->irq, (s->ctrl & 0x60) == 0x60);
    } else if (a == 12) {
        s->dly = v;
    }
}

static const MemoryRegionOps adc_ops = {
    .read = adc_read, .write = adc_write, .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4, .valid.max_access_size = 4,
};

static QEMUTimer *key_timer;
static void key_step(void *o)
{
    static int n;
    static const int ms[] = { 200, 1800, 300 };

    switch (n) {
    case 0: gpio_input(gpio_bank[0], 25, 0); break;
    case 1: gpio_input(gpio_bank[0], 25, 1); break;
    case 2: adc->val[1] = 512; break;
    case 3: adc->val[1] = 1020; return;
    }
    timer_mod(key_timer, qemu_clock_get_ms(QEMU_CLOCK_VIRTUAL) + ms[n++]);
}

static void unplug(void *o)
{
    gpio_input(gpio_bank[1], 12, 1);
}

static void power_create(DeviceState *mp)
{
    MemoryRegion *sys = get_system_memory();
    RkI2c *s = g_new0(RkI2c, 1);
    /* what the 3.0 kernel writes: its table index for each rail */
    static const uint8_t rail[7][3] = {
        { 0x20, 0x22, 57 }, { 0x30, 0x32, 30 }, { 0x40, 0x42, 29 },
        { 0x50, 0x51, 52 }, { 0x54, 0x55, 36 }, { 0x60, 0x61, 55 }, { 0x64, 0x65, 58 },
    };
    struct GpioBank *g;
    bool chg = getenv("R104_CHARGER") != NULL;

    gpio_create(0, 0x2007c000, qdev_get_gpio_in(mp, 36));
    g = gpio_create(1, 0x20080000, qdev_get_gpio_in(mp, 37));
    g->r[0] = g->r[1] = 2;                          /* power hold, GPIO1_A1 */
    g->ext = deposit32(g->ext, 12, 1, !chg);
    if (!getenv("RK2928_LCDC")) {                   /* else the display model has bank 3 */
        g = gpio_create(3, 0x20088000, qdev_get_gpio_in(mp, 39));
        g->r[1] = 1 << 27;                          /* Wi-Fi supply on */
    }

    for (int i = 0; i < 7; i++) {
        s->reg[rail[i][0]] = rail[i][2];
        if (i < 3) {
            s->reg[rail[i][0] + 1] = rail[i][2];
        }
        s->reg[rail[i][1]] = 0x81;
    }
    s->reg[1] = 1;
    s->reg[0x78] = 0x30 | (chg ? 2 : 0);
    s->reg[0x7a] = chg ? 0x20 : 0;
    s->irq = qdev_get_gpio_in(mp, 24);
    memory_region_init_io(&s->mr, NULL, &i2c_ops, s, "i2c0", 0x400);
    memory_region_add_subregion(sys, 0x20072000, &s->mr);

    adc = g_new0(Adc, 1);
    adc->irq = qdev_get_gpio_in(mp, 17);
    adc->val[0] = 641;
    adc->val[1] = getenv("R104_KEY") ? atoi(getenv("R104_KEY")) : 1020;	/* a key held at power-on */
    adc->val[3] = 394;
    memory_region_init_io(&adc->mr, NULL, &adc_ops, adc, "saradc", 0x100);
    memory_region_add_subregion(sys, 0x2006c000, &adc->mr);
    if (getenv("R104_UNPLUG")) {                     /* second at which the charger is pulled out */
        timer_mod(timer_new_ms(QEMU_CLOCK_VIRTUAL, unplug, NULL), atoi(getenv("R104_UNPLUG")) * 1000);
    }
    if (getenv("R104_KEYS")) {
        key_timer = timer_new_ms(QEMU_CLOCK_VIRTUAL, key_step, NULL);
        timer_mod(key_timer, 25000);
    }
}

#include "rk2928-nand.c"

extern bool (*dwc2_clock_off)(void);
static Bank *usb_cru, *nand_grf;
static bool usb_clock_off(void)
{
    return usb_cru->r[0xec / 4] >> 3 & 1;              /* CLKGATE_CON7, hclk_otg1 */
}

static void rk2928_init(MachineState *m)
{
    MemoryRegion *sys = get_system_memory(), *rom = g_new(MemoryRegion, 1);
    Object *cpu = object_new(ARM_CPU_TYPE_NAME("cortex-a9"));
    DeviceState *mp;
    bool full = getenv("RK2928_FULL") != NULL;

    object_property_set_int(cpu, "midr", 0x413fc090, &error_fatal);
    object_property_set_int(cpu, "reset-cbar", 0x1013c000, &error_fatal);
    object_property_set_bool(cpu, "has_el3", full, &error_fatal);
    qdev_realize(DEVICE(cpu), NULL, &error_fatal);
    qemu_register_reset(cpu_do_reset, cpu);      /* a global reset starts the loader again; GRF and GPIO keep their values */

    memory_region_add_subregion(sys, 0x60000000, m->ram);
    memory_region_init_ram(rom, NULL, "start-stub", 0x10000, &error_fatal);
    memory_region_add_subregion(sys, 0, rom);
    create_unimplemented_device("rk2928-io", 0x10000000, 0x11000000);

    if (full) {
        MemoryRegion *imem = g_new(MemoryRegion, 1);
        MemoryRegion *uext = g_new0(MemoryRegion, 1);

        memory_region_init_ram(imem, NULL, "imem", 0x2000, &error_fatal);
        memory_region_add_subregion(sys, 0x10080000, imem);
        /* Start values are assumptions: GPLL 594 MHz, others 600, 1 GiB in 2 ranks */
        Bank *cru, *b = cru = bank_create("cru", 0x20000000, true, true);
        usb_cru = cru;
        dwc2_clock_off = usb_clock_off;
        for (int i = 0; i < 4; i++) {
            b->r[i * 4] = 2 << 12 | 50;
            b->r[i * 4 + 1] = 1 << 12 | 1 << 6 | 1;
        }
        b->r[12] = 2 << 12 | 99;
        b->r[13] = 1 << 12 | 1 << 6 | 2;
        b->r[0x40 / 4] = 0x1111;
        b->r[0x44 / 4 + 10] = 1 << 8 | 2 << 12 | 1; /* peri: 297, 148.5, 74 */
        b->r[0x44 / 4 + 11] = 1 << 6 | 15;  /* sdmmc: gpll / 16 */
        b = bank_create("grf", 0x20008000, true, false);
        nand_grf = b;
        b->r[0x1cc / 4] = 1 << 11 | 1 << 9 | 2 << 6;
        /* registers of the DW UART that a 16550 does not have */
        memory_region_init_io(uext, NULL, &uext_ops, NULL, "uart2-ext", 0xe0);
        memory_region_add_subregion(sys, 0x20068020, uext);
        if (getenv("RK2928_LCDC")) {
            lcdc_create(cru, b);
        }
        b = bank_create("ddr-pctl", 0x20004000, false, false);
        b->pctl = true;
        b->r[2] = 3;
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
        power_create(mp);
        if (getenv("R104_NAND")) {
            nfc_create(usb_cru, nand_grf, qdev_get_gpio_in(mp, 18));
        }
        gpio_hold = gpio_hold_level;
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
