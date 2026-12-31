/*
 * R104 SD loader: started by the BootROM from the SD card, starts Linux 6.1 from the same card.
 * It has no write path to the card and never touches the NAND controller.
 * The card is read with the ROM's own routine (0x1238), the one that has just loaded this code.
 */
typedef unsigned int u32;
#define R(a)	(*(volatile u32 *)(a))
#define CRU	0x20000000u
#define GRF	0x20008000u
#define GPIO1	0x20080000u
#define UART	0x20068000u
#define TIMER	0x20044000u
#define HDR_LBA	2047u			/* one sector: magic, first LBA, bytes, sum, address */
#define KDST	0x60408000u
#define KMAX	(16u << 20)
#define CHUNK	0x10000u
#define ROM_READ ((u32 (*)(u32 lba, void *buf, u32 bytes))0x1238)
#define ROM_MHZ	R(0x10080000)		/* CPU clock in MHz for the ROM's delay loop */

static void putc(char c) { u32 n = 1000000; while (!(R(UART + 0x14) & 0x20) && --n); R(UART) = c; }
static void puts(const char *s) { for (; *s; s++) { if (*s == '\n') putc('\r'); putc(*s); } }
static void hex(u32 v) { int i; for (i = 28; i >= 0; i -= 4) putc("0123456789abcdef"[(v >> i) & 15]); }
static void drain(void) { u32 n = 1000000; while (!(R(UART + 0x14) & 0x40) && --n); }
static u32 ticks(void) { return ~R(TIMER + 4); }		/* counts down at 24 MHz */

static void uart_init(void)
{
	R(CRU + 0x80) = 0x03000200;	/* UART2 from the 24 MHz crystal */
	R(GRF + 0xd0) = 0x000f000f;	/* the pads the factory loader uses */
	R(UART + 0x88) = 7;		/* reset the UART and its FIFOs */
	R(UART + 0x04) = 0;
	R(UART + 0x10) = 0;
	R(UART + 0x0c) = 0x83;
	R(UART + 0x00) = 13;		/* 115200 */
	R(UART + 0x04) = 0;
	R(UART + 0x0c) = 3;
	R(UART + 0x98) = 1;
}

static int pll(u32 con, u32 mode, u32 c0, u32 c1)
{
	u32 n = 1000000;

	R(CRU + 0x40) = mode << 16;			/* slow: 24 MHz crystal */
	R(CRU + con) = c0;
	R(CRU + con + 4) = c1;
	{ volatile u32 d = 1000; while (d--); }
	while (!(R(CRU + con + 4) & 0x400) && --n);	/* lock */
	if (!n) return -1;
	R(CRU + 0x40) = mode << 16 | mode;
	return 0;
}

/* The values the 3.0 kernel programs, which 6.1 has always started with on this board.
 * APLL stays at 600 MHz as set by the DDR init: no change of the CPU voltage is needed. */
static int clocks(void)
{
	R(CRU + 0xb0) = 0xff010301;		/* dclk_lcdc: GPLL / 4 = 74.25 MHz; these four are 3.0 values seen in the emulator */
	R(CRU + 0xc0) = 0xffff0002;		/* aclk_vio */
	R(CRU + 0xc4) = 0xffff0303;		/* video codec */
	R(CRU + 0xcc) = 0xffff0005;		/* GPU */
	R(CRU + 0x70) = 0x007f0047;		/* SD: GPLL / 8, set before GPLL goes up */
	R(CRU + 0x6c) = 0xb31f1100;		/* peri from GPLL: 297, 148.5, 148.5 MHz; dividers first too */
	if (pll(0x30, 0x1000, 0x7fff4063, 0x11ff1042)) return -1;	/* GPLL 297 MHz */
	if (pll(0x20, 0x0100, 0x7fff1085, 0x11ff1044)) return -1;	/* CPLL 798 MHz */
	R(CRU + 0x48) = 0x73003100;		/* hclk_cpu 1/2, pclk_cpu 1/4 */
	R(CRU + 0x44) = 0x3f002000;		/* aclk_cpu from GPLL */
	R(CRU + 0x4c) = 0x00300000;		/* timers from the crystal */
	return 0;
}

static void pads(void)
{
	/* as read on the board under 3.0 (bootrom/out/check.txt); bank 0 to 3, NAND pins left alone */
	R(GRF + 0xa8) = 0xffffa055;
	R(GRF + 0xac) = 0xffff4000;
	R(GRF + 0xb0) = 0xffff4045;
	R(GRF + 0xb4) = 0xffff0110;
	R(GRF + 0xb8) = 0xffff0000;
	R(GRF + 0xbc) = 0xffff4000;
	R(GRF + 0xc0) = 0x0fff0555;
	R(GRF + 0xcc) = 0xffff0000;
	R(GRF + 0xd0) = 0xffffff0f;
	R(GRF + 0xd4) = 0xffff0000;
	R(GRF + 0xd8) = 0xffff0000;
	R(GRF + 0xdc) = 0xffff0000;
	R(GRF + 0xe0) = 0xffff0004;
	R(GRF + 0xe4) = 0xffff0000;
}

static u32 hdr[128] __attribute__((aligned(8)));

static int card(u32 lba, void *p, u32 n)
{
	int t;

	for (t = 0; t < 3; t++) if (!ROM_READ(lba, p, n)) return 0;
	puts("R104-SD: read error, sector "); hex(lba); puts("\n");
	return -1;
}

u32 loader(void)
{
	u32 i, n, s, t, *p = (u32 *)KDST;

	/* keep the board powered: GPIO1_A1 high */
	R(GPIO1 + 0) |= 2;
	R(GPIO1 + 4) |= 2;
	uart_init();
	puts("\nR104-SD: loader started by the BootROM\n");
	drain();
	ROM_MHZ = 600;
	if (clocks()) { puts("R104-SD: PLL did not lock, STOP\n"); goto fail; }
	R(TIMER + 8) = 0; R(TIMER) = 0xffffffff; R(TIMER + 8) = 7;	/* free running, no interrupt */
	if (card(HDR_LBA, hdr, 512)) goto fail;
	if (hdr[0] != 0x34303152 || hdr[4] != KDST || !hdr[2] || hdr[2] > KMAX || hdr[1] < 2048) {
		puts("R104-SD: no kernel header in sector 2047, STOP\n"); goto fail;
	}
	n = (hdr[2] + 511) & ~511u;
	puts("R104-SD: reading "); hex(hdr[2]); puts(" bytes\n");
	t = ticks();
	for (i = 0; i < n; i += CHUNK)
		if (card(hdr[1] + i / 512, (char *)p + i, n - i < CHUNK ? n - i : CHUNK)) goto fail;
	for (s = 0, i = 0; i < n / 4; i++) s = ((s << 1) | (s >> 31)) + p[i];
	t = ticks() - t;
	if (s != hdr[3]) { puts("R104-SD: BAD SUM "); hex(s); puts(", STOP\n"); goto fail; }
	puts("R104-SD: sum is right, read time in 24 MHz ticks "); hex(t); puts("\nR104-SD: starting Linux\n");
	drain();
	R(TIMER + 8) = 0;
	pads();
	asm volatile("dsb" ::: "memory");
	return KDST;
fail:
	drain();
	R(TIMER + 8) = 0;
	return 0;
}
