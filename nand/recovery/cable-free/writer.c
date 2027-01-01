/* Runs instead of the USB command loop of loader 1.24 and uses its own sector read and write, as the
 * RockUsb commands do. Ends with an ordinary restart.
 * MODE 0: reads only, every erase or program is refused
 * MODE 1: copies 3.0 from boot to recovery (blocks 40-45), boot must be right
 * MODE 2: writes 6.1 to boot (blocks 32-33), only if recovery holds the right 3.0
 * MODE 3: way back: copies 3.0 from recovery to boot (blocks 32-37), recovery must be right */
#include "sums.h"
typedef unsigned u32; typedef unsigned char u8;
#define R(a) (*(volatile u32 *)(a))
#define IMG ((u8 *)0x71000000)
#define BUF ((u8 *)0x72000000)
#define SRC ((u8 *)0x74000000)	/* 3.0 read from the chip */
#define WRITE (MODE > 0)
#define BOOT 0xc000u
#define REC 0x14000u
#define TO (MODE == 1 ? REC : BOOT)
#define LEN (MODE == 2 ? LEN_IMG : LEN_BOOT)
#define SUM (MODE == 2 ? SUM_IMG : SUM_BOOT)
#define FIRST (MODE == 1 ? 40u : 32u)
#define LAST (MODE == 1 ? 45u : MODE == 2 ? 31u + 2 * ((LEN_IMG + 0x3fffff) >> 22) : 37u)
/* Blocks are written to the end: in a block that stays open the last page and the one 6 before it do not read
 * well (seen on the chip) */
#define FULL ((LEN + 0x3fffff) & ~0x3fffffu)
#define N 32u			/* sectors per command, as rkflashtool */
static int (*const rd)(u32, void *, u32) = (void *)0x60080b78;
static int (*const wr)(u32, void *, u32, u32) = (void *)0x60080bc4;
static u32 erased, programmed;
static void pc(char c) { u32 n = 1000000; while (!(R(0x20068014) & 0x20) && --n); R(0x20068000) = c; }
static void ps(const char *s) { for (; *s; s++) { if (*s == '\n') pc('\r'); pc(*s); } }
static void px(u32 v) { for (int i = 28; i >= 0; i -= 4) pc("0123456789abcdef"[v >> i & 15]); }
static void wait(u32 ms) { while (ms--) { volatile u32 d = 20000; while (d--); } }
static u32 sum(const u8 *p, u32 n, u32 s) { for (const u32 *q = (void *)p; n; n -= 4) s = (s << 1 | s >> 31) + *q++; return s; }

static void __attribute__((noreturn)) restart(void)
{
	ps("R104-WRITE: restart, 3.0 follows\n"); wait(300);
	R(0x200081d8) = 0xffffc300; R(0x200081dc) = 0xffff5242;		/* ordinary start */
	R(0x20008140) = 0x10000000;					/* boot ROM back at address 0, or the reset hangs */
	R(0x20000040) = 0x11010000;					/* APLL, CPLL, GPLL to the crystal; the DDR PLL must stay: this code is in DDR */
	wait(1);
	R(0x20000104) = 0xeca8;
	for (;;) ;
}

void guard(u32 row, u32 what)
{
	u32 b = row >> 12;

	if (WRITE && b >= FIRST && b <= LAST) {
		if (what == 2) erased++; else programmed++;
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
	static const char *const what[] = { "only READS", "copies 3.0 to RECOVERY", "writes 6.1 to BOOT", "copies 3.0 back to BOOT" };
	u32 from = MODE == 1 ? BOOT : REC;
	u8 *src = MODE == 2 ? IMG : SRC;
	int bad, b3, r3;

	ps("\nR104-WRITE: loader is ready, version that "); ps(what[MODE]); ps("\n");
	bad = look("parameter", 0, 16384, SUM_PARAM, 0);
	b3 = !look("boot, as 3.0", BOOT, LEN_BOOT, SUM_BOOT, 0);
	look("boot, as 6.1", BOOT, LEN_IMG, SUM_IMG, 0);
	r3 = !look("recovery, as 3.0", REC, LEN_BOOT, SUM_BOOT, 0);
	look("recovery, as 6.1", REC, LEN_IMG, SUM_IMG, 0);
	if (sum(IMG, LEN_IMG, 0) != SUM_IMG) { ps("R104-WRITE: image in RAM is damaged\n"); bad = 1; }
	if (!WRITE) { ps(!bad && (b3 || r3) ? "R104-WRITE: READ TEST OK, nothing written\n" : "R104-WRITE: STOP, not as expected, nothing written\n"); restart(); }
	/* a good 3.0 must stay in the other partition all the time */
	if (!(MODE == 1 ? b3 : r3)) { ps("R104-WRITE: no good 3.0 in the other partition\n"); bad = 1; }
	if (!bad && MODE != 2) {
		for (u32 i = 0; i < LEN_BOOT; i += N * 512) if (rd(from + i / 512, SRC + i, N)) bad = 1;
		if (sum(SRC, LEN_BOOT, 0) != SUM_BOOT) bad = 1;
	}
	if (bad) { ps("R104-WRITE: STOP, not as expected, nothing written\n"); restart(); }
	for (u32 i = LEN, x = 0x2928; i < FULL; i += 4) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; *(u32 *)(src + i) = x; }
	for (int t = 0; t < 2; t++) {
		ps("R104-WRITE: writing, do not remove power\n");
		for (u32 i = 0; i < FULL; i += N * 512) wr(TO + i / 512, (void *)(src + i), N, 0);
		ps("R104-WRITE: erase calls "); px(erased); ps(" program calls "); px(programmed); ps("\n");
		bad = look("written partition", TO, LEN, SUM, src) | look("rest of the blocks", TO + LEN / 512, FULL - LEN, sum(src + LEN, FULL - LEN, 0), src + LEN);
		if (!bad) break;
	}
	bad |= look("parameter", 0, 16384, SUM_PARAM, 0);
	bad |= look("3.0 in the other partition", from, LEN_BOOT, SUM_BOOT, 0);
	ps(bad ? "R104-WRITE: FAILED, see above\n" : "R104-WRITE: WRITTEN AND VERIFIED\n");
	restart();
}
