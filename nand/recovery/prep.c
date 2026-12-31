/*
 * R104: what the 3.0 kernel did for 6.1 so far, when the factory loader starts 6.1 directly from NAND.
 * PLLs, bus dividers and pads as under 3.0. Touches no NAND and no SD register, writes nothing anywhere
 * but CRU, GRF, GPIO1 and UART2. The state left by the loader is printed first.
 */
typedef unsigned int u32;
#define R(a)	(*(volatile u32 *)(a))
#define CRU	0x20000000u
#define GRF	0x20008000u
#define GPIO1	0x20080000u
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
	int e;

	puts("\nR104-NAND: 6.1 image started by the loader, r1 "); hex(machine); puts(" r2 "); hex(tags); puts("\n");
	dump("R104-NAND: PLL ", CRU, 17); dump("R104-NAND: SEL ", CRU + 0x44, 35); dump("R104-NAND: GRF ", GRF + 0xa8, 16);
	drain();
	R(GPIO1 + 0) |= 2;				/* GPIO1_A1 high keeps the board powered, as the loader does */
	R(GPIO1 + 4) |= 2;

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
