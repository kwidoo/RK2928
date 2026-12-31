/* Runs instead of the USB command loop of loader 1.24 and uses its own sector read and write, as the
 * RockUsb commands do. WRITE=0: reads only, every erase or program is refused. WRITE=1: writes the
 * recovery partition; anything outside erase blocks 40 and 41 is refused. Ends with an ordinary restart. */
#include "sums.h"
typedef unsigned u32; typedef unsigned char u8;
#define R(a) (*(volatile u32 *)(a))
#define IMG ((u8 *)0x71000000)
#define BUF ((u8 *)0x72000000)
#define N 32u			/* sectors per command, as rkflashtool */
static int (*const rd)(u32, void *, u32) = (void *)0x60080b78;
static int (*const wr)(u32, void *, u32, u32) = (void *)0x60080bc4;
static u32 erased, programmed, seen[2];
static void pc(char c) { u32 n = 1000000; while (!(R(0x20068014) & 0x20) && --n); R(0x20068000) = c; }
static void ps(const char *s) { for (; *s; s++) { if (*s == '\n') pc('\r'); pc(*s); } }
static void px(u32 v) { for (int i = 28; i >= 0; i -= 4) pc("0123456789abcdef"[v >> i & 15]); }
static void wait(u32 ms) { while (ms--) { volatile u32 d = 20000; while (d--); } }
static u32 sum(const u8 *p, u32 n, u32 s) { for (const u32 *q = (void *)p; n; n -= 4) s = (s << 1 | s >> 31) + *q++; return s; }

static void __attribute__((noreturn)) restart(void)
{
	ps("R104-WRITE: restart, 3.0 follows\n"); wait(300);
	R(0x200081d8) = 0xffffc300; R(0x200081dc) = 0xffff5242;		/* ordinary start */
	R(0x20000040) = 0x00010000;					/* only the ARM PLL to the crystal, as the loader does; the DDR PLL must stay: this code is in DDR */
	wait(1);
	R(0x20000104) = 0xeca8;
	for (;;) ;
}

void guard(u32 row, u32 what)
{
	u32 b = row >> 12;

	if (WRITE && (b == 40 || b == 41)) {
		if (what == 2) erased++; else programmed++;
		seen[b - 40]++;
		return;
	}
	ps("\nR104-WRITE: STOPPED "); ps(what == 2 ? "erase" : "program"); ps(" of block "); px(b); ps(", nothing sent to the chip\n");
	restart();
}

/* sum of a partition; compares with p when given */
static int look(const char *name, u32 lba, u32 bytes, u32 want, const u8 *p)
{
	u32 s = 0, err = 0, dif = 0;

	for (u32 i = 0; i < bytes; i += N * 512) {
		if (rd(lba + i / 512, BUF, N)) { err++; continue; }
		s = sum(BUF, N * 512, s);
		if (p) for (u32 k = 0; k < N * 512; k += 4) if (*(u32 *)(BUF + k) != *(u32 *)(p + i + k)) { dif++; break; }
	}
	ps("R104-WRITE: "); ps(name); ps(" sum "); px(s); ps(s == want ? " right" : " OTHER"); ps(", read errors "); px(err);
	if (p) { ps(", different pieces "); px(dif); }
	ps("\n");
	return s != want || err || dif;
}

void __attribute__((noreturn)) main(void)
{
	int bad;

	ps(WRITE ? "\nR104-WRITE: loader is ready, version that WRITES recovery\n" : "\nR104-WRITE: loader is ready, version that only READS\n");
	bad = look("parameter", 0, 16384, SUM_PARAM, 0);
	bad |= look("boot (3.0)", 0xc000, LEN_BOOT, SUM_BOOT, 0);
	look("recovery now, factory", 0x14000, LEN_REC, SUM_REC, 0);
	look("recovery now, 6.1", 0x14000, LEN_IMG, SUM_IMG, 0);
	if (sum(IMG, LEN_IMG, 0) != SUM_IMG) { ps("R104-WRITE: image in RAM is damaged\n"); bad = 1; }
	if (bad) { ps("R104-WRITE: STOP, not as expected, nothing written\n"); restart(); }
	if (!WRITE) { ps("R104-WRITE: READ TEST OK, nothing written\n"); restart(); }
	for (int t = 0; t < 2; t++) {
		ps("R104-WRITE: writing recovery, do not remove power\n");
		for (u32 i = 0; i < LEN_IMG; i += N * 512) wr(0x14000 + i / 512, IMG + i, N, 0);
		ps("R104-WRITE: erase calls "); px(erased); ps(" program calls "); px(programmed); ps("\n");
		bad = look("recovery", 0x14000, LEN_IMG, SUM_IMG, IMG);
		if (!bad) break;
	}
	bad |= look("parameter", 0, 16384, SUM_PARAM, 0);
	bad |= look("boot (3.0)", 0xc000, LEN_BOOT, SUM_BOOT, 0);
	ps(bad ? "R104-WRITE: FAILED, see above\n" : "R104-WRITE: WRITTEN AND VERIFIED\n");
	restart();
}
