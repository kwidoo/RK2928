/*
 * R104: what the 3.0 kernel did for 6.1 so far, when the factory loader starts 6.1 directly from NAND.
 * PLLs, bus dividers, pads and the PWM that sets the logic voltage as under 3.0. Touches no NAND and no SD
 * register, writes nothing anywhere but CRU, GRF, GPIO0, GPIO1, GPIO3, PWM0, PWM2,
 * UART2 and the LDO registers of the ACT8931. The state left by the loader is printed first.
 */
typedef unsigned int u32;
#define R(a)	(*(volatile u32 *)(a))
#define CRU	0x20000000u
#define GRF	0x20008000u
#define GPIO1	0x20080000u
#define GPIO3	0x20088000u
#define UART	0x20068000u

static void putc(char c) { u32 n = 1000000; while (!(R(UART + 0x14) & 0x20) && --n); R(UART) = c; }
static void puts(const char *s) { for (; *s; s++) { if (*s == '\n') putc('\r'); putc(*s); } }
static void hex(u32 v) { int i; for (i = 28; i >= 0; i -= 4) putc("0123456789abcdef"[(v >> i) & 15]); }
static void drain(void) { u32 n = 1000000; while (!(R(UART + 0x14) & 0x40) && --n); }
static void dump(const char *s, u32 a, u32 n)
{
	puts(s);
	for (u32 i = 0; i < n; i++) { putc(' '); hex(R(a + i * 4)); }
	puts("\n");
}

/*
 * Way back to 3.0 when 6.1 is in the boot partition: "volume up" or "back" held at power-on. They are on
 * SARADC channel 1 (about 480 and 713 of 1023; released 1023). "Volume down" (0) is not ours: the loader
 * itself goes to its USB mode on it. Without a key nothing is changed and 6.1 starts.
 */
static u32 adc(u32 ch)
{
	u32 n = 1000000, v;

	R(0x2006c008) = 0;
	{ volatile u32 d = 2000; while (d--); }
	R(0x2006c008) = ch | 0x28;			/* power on, convert, as the loader does */
	{ volatile u32 d = 2000; while (d--); }
	while (!(R(0x2006c008) & 0x40) && --n);
	v = n ? R(0x2006c000) & 0x3ff : 0x3ff;
	R(0x2006c008) = 0;
	return v;
}

static void way_back(void)
{
	u32 hits = 0, v = 0;

	for (u32 i = 0; i < 10; i++) {
		v = adc(1);
		if (v >= 380 && v <= 830) hits++;
	}
	puts("R104-NAND: key channel "); hex(v); puts("\n");
	if (hits < 9) return;
	puts("R104-NAND: key held, starting the recovery partition (3.0)\n"); drain();
	{ volatile u32 d = 3000000; while (d--); }	/* time to let the key go */
	R(GRF + 0x1d8) = 0xffffc303; R(GRF + 0x1dc) = 0xffff5242;	/* one shot, the loader clears it */
	R(GRF + 0x140) = 0x10000000;			/* boot ROM back at address 0, or the reset hangs */
	asm volatile("dsb" ::: "memory");
	R(CRU + 0x40) = 0x11010000;			/* APLL, CPLL, GPLL to the crystal; the DDR PLL keeps running */
	asm volatile("dsb" ::: "memory");
	R(CRU + 0x104) = 0xeca8;
	for (;;) ;
}

/*
 * vdd_core (logic, DDR controller, GPU) comes from a regulator steered by PWM2 on GPIO0_D4. 3.0 runs it at
 * 1.2 V with these numbers. After a reset the PWM stands still, and giving the pad to it then (as the first
 * version did) leaves the line at a constant level: 6.1 hung at random places.
 * PWM0 (backlight) is started too, with the period of 3.0 and no light: if it stands still when Linux comes, the PWM driver
 * switches off the clock that all PWMs share, PWM2 stops and the voltage is gone again (hang at 0.36 s).
 */
#define PWM2	0x20050020u
#define PWM0	0x20050000u
static void backlight(void)
{
	R(CRU + 0xec) = 0x04000000;			/* pclk_pwm on */
	R(PWM0 + 0xc) = 0;
	R(PWM0 + 0) = 0;
	R(PWM0 + 4) = 0x1220a;				/* active low: dark, or the panel shows white until Linux draws */
	R(PWM0 + 8) = 0x1220a;
	R(PWM0 + 0xc) = 9;
	R(GRF + 0xb4) = 0x00300010;			/* GPIO0_D2 = PWM0 */
}

static void vdd_core(void)
{
	R(PWM2 + 0xc) = 0;
	R(PWM2 + 0) = 0;
	R(PWM2 + 4) = 0x1c;
	R(PWM2 + 8) = 0x4a;
	R(PWM2 + 0xc) = 9;
	asm volatile("dsb" ::: "memory");
	R(GRF + 0xb4) = 0x03000100;			/* GPIO0_D4 = PWM2 */
	{ volatile u32 d = 600000; while (d--); }	/* a few ms to settle, before the clocks go up */
}

/*
 * ACT8931 (address 0x5b), by hand over GPIO0_A0/A1. Cold, its LDOs come up with the "on" bit clear and two of them
 * lower; 3.0 sets them. Without that the SD card answers but never gets ready (error -110), and the loader does
 * not see it either. A warm restart keeps the setting. Here they get exactly the values 3.0 leaves on this board.
 */
#define GPIO0	0x2007c000u
#define SCL	1u
#define SDA	2u
#ifndef TEST
static void line(u32 m, int up)				/* open drain: low or let go */
{
	if (up) R(GPIO0 + 4) &= ~m; else R(GPIO0 + 4) |= m;
	{ volatile u32 d = 600; while (d--); }
}
static u32 sda(void) { return !!(R(GPIO0 + 0x50) & SDA); }
#endif
static u32 bit(int out) { u32 v; line(SDA, out); line(SCL, 1); v = sda(); line(SCL, 0); return v; }
static u32 byte(u32 v, int ack) { u32 r = 0; int i; for (i = 7; i >= 0; i--) r = r << 1 | bit((v >> i) & 1); return r << 1 | bit(ack); }
static void start(void) { line(SDA, 1); line(SCL, 1); line(SDA, 0); line(SCL, 0); }
static void stop(void) { line(SDA, 0); line(SCL, 1); line(SDA, 1); }
static u32 rd(u32 reg)					/* value, or bit 15 set when nobody answers */
{
	u32 no, v;

	start(); no = byte(0xb6, 1) & 1; no |= byte(reg, 1) & 1;
	start(); no |= byte(0xb7, 1) & 1; v = byte(0xff, 1) >> 1; stop();
	return no << 15 | v;
}
static u32 wr(u32 reg, u32 v)
{
	u32 no;

	start(); no = byte(0xb6, 1) & 1;
	if (!no) { no = byte(reg, 1) & 1; no |= byte(v, 1) & 1; }
	stop();
	return no;
}
/* vcc28_cif, vcc18_cif, vcca_30, vcc_lcd: voltage first, then on. Bit 0 (in regulation) is read only. */
static const unsigned char ldo[][2] = { { 0x50, 0x34 }, { 0x54, 0x24 }, { 0x60, 0x37 }, { 0x64, 0x3a },
					{ 0x51, 0xc0 }, { 0x55, 0xc0 }, { 0x61, 0xc0 }, { 0x65, 0xc0 } };
static u32 ldo_set(void)				/* number of registers that were changed, bit 15: failed */
{
	u32 n = 0, i, v, m;

	for (i = 0; i < 8; i++) {
		m = i < 4 ? 0xff : 0xfe;
		v = rd(ldo[i][0]);
		if (v >> 15) return 0x8000 | n;
		if ((v & m) == ldo[i][1]) continue;
		if (wr(ldo[i][0], ldo[i][1])) return 0x8000 | n;
		if ((rd(ldo[i][0]) & (0x8000 | m)) != ldo[i][1]) return 0x8000 | n;
		n++;
	}
	return n;
}
#ifndef TEST
static void show(void)
{
	static const unsigned char reg[] = { 0x20, 0x22, 0x30, 0x32, 0x40, 0x42, 0x50, 0x51, 0x54, 0x55, 0x60, 0x61, 0x64, 0x65 };

	puts("R104-NAND: PMIC");
	for (u32 i = 0; i < sizeof(reg); i++) { putc(' '); hex((u32)reg[i] << 16 | rd(reg[i])); }
	puts("\n");
}
static void pmic(void)
{
	u32 dr = R(GPIO0), dd = R(GPIO0 + 4), mux = R(GRF + 0xa8) & 0xf, n;

	R(GPIO0) = dr & ~(SCL | SDA);
	R(GPIO0 + 4) = dd & ~(SCL | SDA);
	R(GRF + 0xa8) = 0x000f0000;
	show();
	n = ldo_set();
	puts("R104-NAND: LDO registers changed "); hex(n); puts("\n");
	if (n) show();
	R(GRF + 0xa8) = 0x000f0000 | mux;
	R(GPIO0 + 4) = dd; R(GPIO0) = dr;
}
#endif

static int pll(u32 con, u32 mode, u32 c0, u32 c1)
{
	u32 n = 1000000;

	R(CRU + 0x40) = mode << 16;			/* slow: 24 MHz crystal */
	R(CRU + con) = c0;
	R(CRU + con + 4) = c1;
	{ volatile u32 d = 1000; while (d--); }
	while (!(R(CRU + con + 4) & 0x400) && --n);	/* lock */
	if (!n) return -1;				/* stays on the crystal */
	R(CRU + 0x40) = mode << 16 | mode;
	return 0;
}

void prep(u32 machine, u32 tags)
{
	u32 pwm[4];
	int e;

	for (e = 0; e < 4; e++) pwm[e] = R(PWM2 + e * 4);
	dump("\nR104-NAND: GRF ", GRF + 0xa8, 16);	/* before the pad of the backlight is changed */
	backlight();
	puts("\nR104-NAND: 6.1 image started by the loader, r1 "); hex(machine); puts(" r2 "); hex(tags); puts("\n");
	dump("R104-NAND: PLL ", CRU, 17); dump("R104-NAND: SEL ", CRU + 0x44, 35);
	dump("R104-NAND: PUL ", GRF + 0x118, 16); dump("R104-NAND: PWM ", (u32)pwm, 4);
	for (u32 i = 0; i < 4; i++) { static const u32 b[] = { GPIO0, 0x20080000, 0x20084000, 0x20088000 }; dump("R104-NAND: GPIO", b[i], 2); }
	R(GPIO1 + 0) |= 2;				/* GPIO1_A1 high keeps the board powered, as the loader does */
	R(GPIO1 + 4) |= 2;

	if (WAY_BACK) way_back();
	pmic();

	/* GPIO outputs 3.0 leaves and no 6.1 driver sets; a warm restart keeps them, power off does not */
	R(GPIO0 + 0) &= ~(1u << 24); R(GPIO0 + 4) |= 1u << 24;	/* GPIO0_D0 low, use unknown */
	R(GPIO1 + 0) &= ~(1u << 3); R(GPIO1 + 4) |= 1u << 3;	/* GPIO1_A3 low, use unknown */
	R(GPIO3 + 0) &= ~(1u << 29); R(GPIO3 + 4) |= 1u << 29;	/* GPIO3_D5 low, use unknown */
	R(GPIO3 + 0) |= 1u << 11; R(GPIO3 + 4) |= 1u << 11;	/* GPIO3_B3 high, belongs to the rear camera variants */
	vdd_core();
	puts("R104-NAND: logic voltage set as under 3.0\n"); drain();

	/* dividers go first, then the PLLs go up */
	R(CRU + 0xb0) = 0xff010301;			/* dclk_lcdc: GPLL / 4 = 74.25 MHz */
	R(CRU + 0xc0) = 0xffff0002;			/* aclk_vio, as under 3.0 */
	R(CRU + 0xc4) = 0xffff0303;			/* video codec */
	R(CRU + 0xcc) = 0xffff0005;			/* GPU */
	R(CRU + 0x70) = 0x007f0047;			/* SD: GPLL / 8 */
	R(CRU + 0x6c) = 0xb31f1100;			/* peri from GPLL: 297, 148.5, 148.5 MHz */
	e = pll(0x30, 0x1000, 0x7fff4063, 0x11ff1042);		/* GPLL 297 MHz */
	e |= pll(0x20, 0x0100, 0x7fff1085, 0x11ff1044) * 2;	/* CPLL 798 MHz */
	R(CRU + 0x48) = 0x73003100;			/* hclk_cpu 1/2, pclk_cpu 1/4 */
	R(CRU + 0x44) = 0x3f002000;			/* aclk_cpu from GPLL */
	R(CRU + 0x4c) = 0x00300000;			/* timers from the crystal */

	/* pads as read on the board under 3.0; NAND pins (GPIO1_D, 2_A: 0xc4, 0xc8) left alone */
	R(GRF + 0xa8) = 0xffffa055; R(GRF + 0xac) = 0xffff4000; R(GRF + 0xb0) = 0xffff4045; R(GRF + 0xb4) = 0xffff0110;
	R(GRF + 0xb8) = 0xffff0000; R(GRF + 0xbc) = 0xffff4000; R(GRF + 0xc0) = 0x0fff0555; R(GRF + 0xcc) = 0xffff0000;
	R(GRF + 0xd0) = 0xffffff0f; R(GRF + 0xd4) = 0xffff0000; R(GRF + 0xd8) = 0xffff0000; R(GRF + 0xdc) = 0xffff0000;
	R(GRF + 0xe0) = 0xffff0004; R(GRF + 0xe4) = 0xffff0000;
	asm volatile("dsb" ::: "memory");
	puts(e ? "R104-NAND: PLL DID NOT LOCK, starting Linux on the crystal\n" : "R104-NAND: clocks and pads set, starting Linux\n");
	drain();
}
