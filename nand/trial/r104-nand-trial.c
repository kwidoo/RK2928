// SPDX-License-Identifier: GPL-2.0
/*
 * r104-nand-trial: first writes to the NAND of the R104 from Linux 6.1. Needs the TRIAL build
 * of the driver, which lets only blocks 1781 and 1914 be written. The same list is here.
 *   r104-nand-trial look              state of both blocks, reads only
 *   r104-nand-trial run B full|slc    guard sums, erase, write, read back, guard sums again
 *   r104-nand-trial verify B full|slc read and compare, for later; reads only
 *   r104-nand-trial refuse            asks for writes the driver has to refuse (emulator)
 * full: all 256 pages. slc: only the 128 lower pages of the MLC pairs, upper pages stay erased.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <mtd/mtd-user.h>

#define PG 8192
#define PPB 256
static const unsigned int trial[] = { 1781, 1914 };
static int fd;
static unsigned char buf[PG] __attribute__((aligned(8))), want[PG] __attribute__((aligned(8)));

enum { DATA, ERASED, BAD, ERR };

static int allowed(unsigned int b) { return b == trial[0] || b == trial[1]; }

static int rd(unsigned int page, unsigned int *bits)
{
	struct mtd_ecc_stats a, b;
	ssize_t r;
	int i;

	*bits = 0;
	if (ioctl(fd, ECCGETSTATS, &a))
		return ERR;
	errno = 0;
	r = pread64(fd, buf, PG, (off64_t)page * PG);
	if (r != PG && errno != EBADMSG && errno != EUCLEAN)
		return ERR;
	if (ioctl(fd, ECCGETSTATS, &b))
		return ERR;
	*bits = b.corrected - a.corrected;
	if (b.failed != a.failed)
		return BAD;
	for (i = 0; i < PG && buf[i] == 0xff; i++)
		;
	return i == PG ? ERASED : DATA;
}

/* lower pages: 0 1 2 3 6 7 10 11 ... 250 251; upper: 4 5 8 9 ... 252 253 254 255 */
static int lower(int p) { return p < 2 || ((p & 2) && p < 254); }

/* Mostly noise, and the cases that hurt without a scrambler: zeros, ones, text */
static void pattern(unsigned int b, int p)
{
	unsigned int x = (b << 8 | p) * 2654435761u ^ 0x52313034, i, *w = (unsigned int *)want;

	if (p % 8 == 5)
		memset(want, 0, PG);
	else if (p % 8 == 6)
		memset(want, 0xff, PG);
	else if (p % 8 == 7)
		for (i = 0; i < PG; i++)
			want[i] = "R104 NAND trial, Linux 6.1\n"[i % 27];
	else
		for (i = 0; i < PG / 4; i++) {
			x ^= x << 13; x ^= x >> 17; x ^= x << 5;
			w[i] = x;
		}
	memcpy(want, (unsigned int[2]){ 0x54343031, b << 8 | p }, 8);	/* "104T" and the address */
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static unsigned int sum(void)
{
	unsigned int c = ~0u, i, *w = (unsigned int *)buf;

	for (i = 0; i < PG / 4; i++) {
		c = (c ^ w[i]) * 2654435761u;
		c ^= c >> 15;
	}
	return c;
}

/* Guard: loader, kernels, 3.0, both halves of the pairs around, a page of every 32nd block */
static unsigned int gpage[24000], gsum[24000], gn;

static int guard(int second)
{
	unsigned int b, p, bits, i, diff = 0, bad = 0;

	if (!second)
		for (b = 0; b < 4096; b++) {
			int near = (b >= 1778 && b <= 1783) || (b >= 1912 && b <= 1917);

			if (!allowed(b) && (b < 48 || near || b % 32 == 0))
				for (p = 0; p < (b < 12 ? 8 : PPB); p += b < 48 || near ? 1 : PPB)
					gpage[gn++] = b * PPB + p;
		}
	for (i = 0; i < gn; i++) {
		int s = second && !gsum[i] ? BAD : rd(gpage[i], &bits);	/* no second try, it only takes time */
		unsigned int c = s == BAD || s == ERR ? 0 : sum() | 1;

		if (!second)
			gsum[i] = c;
		else if (gsum[i] && c && gsum[i] != c) {
			diff++;
			printf("GUARD: block %u page %u CHANGED\n", gpage[i] / PPB, gpage[i] % PPB);
		} else if (!gsum[i] != !c)
			printf("guard: block %u page %u %s\n", gpage[i] / PPB, gpage[i] % PPB,
			       c ? "readable now, was not before" : "not readable now, was before");
		bad += !c;
	}
	printf("guard %s: %u pages, unreadable %u%s\n", second ? "after" : "before", gn, bad,
	       second ? diff ? ", CHANGED" : ", nothing changed" : "");
	return diff;
}

static int verify(unsigned int b, int slc)
{
	unsigned int n[4] = { 0 }, sum[4] = { 0 }, max[4] = { 0 }, bits, wrong = 0, bad = 0, left = 0, i;
	int p;
	double t = now();

	for (p = 0; p < PPB; p++) {
		int s = rd(b * PPB + p, &bits);

		if (slc && !lower(p)) {
			left += s != ERASED;
			continue;
		}
		pattern(b, p);
		if (s == BAD || s == ERR) {
			bad++;
			printf("block %u page %d: %s\n", b, p, s == BAD ? "UNREADABLE" : "ERROR");
			continue;
		}
		if (memcmp(buf, want, PG)) {
			wrong++;
			printf("block %u page %d: WRONG DATA\n", b, p);
		}
		i = p & 3;
		n[i]++; sum[i] += bits;
		if (bits > max[i])
			max[i] = bits;
	}
	printf("block %u %s: wrong %u, unreadable %u, not erased where it should be %u; %.1f s\n", b,
	       slc ? "slc" : "full", wrong, bad, left, now() - t);
	for (i = 0; i < 4; i++)
		if (n[i])
			printf("  pages mod 4 = %u: %u pages, corrected bits mean %u.%u, max %u of 320\n", i, n[i],
			       sum[i] / n[i], sum[i] * 10 / n[i] % 10, max[i]);
	printf("VERIFY %u: %s\n", b, wrong || bad || left ? "FAILED" : "OK");
	return wrong || bad || left;
}

static void look(unsigned int b)
{
	unsigned int c[4] = { 0 }, bits, total = 0;
	int p;

	for (p = 0; p < PPB; p++) {
		c[rd(b * PPB + p, &bits)]++;
		total += bits;
	}
	printf("block %u: erased %u, with data %u, unreadable %u, errors %u, corrected bits %u\n", b, c[ERASED],
	       c[DATA], c[BAD], c[ERR], total);
}

static int run(unsigned int b, int slc)
{
	struct erase_info_user64 e64 = { .start = (__u64)b * PPB * PG, .length = PPB * PG };
	unsigned int bits, notff = 0, n = 0;
	double t;
	int p;

	look(b);
	if (!getenv("NOGUARD"))	/* emulator, power cuts */
		guard(0);
	t = now();
	if (ioctl(fd, MEMERASE64, &e64)) {
		printf("erase of block %u: FAILED, %s\n", b, strerror(errno));
		return 1;
	}
	printf("erase of block %u: done, %.1f ms\n", b, (now() - t) * 1e3);
	for (p = 0; p < PPB; p++)
		notff += rd(b * PPB + p, &bits) != ERASED;
	printf("after erase: pages not empty %u\n", notff);
	if (notff)
		return 1;
	t = now();
	for (p = 0; p < PPB; p++) {
		if (slc && !lower(p))
			continue;
		pattern(b, p);
		errno = 0;
		if (pwrite64(fd, want, PG, (off64_t)(b * PPB + p) * PG) != PG) {
			printf("write of block %u page %d: FAILED, %s\n", b, p, strerror(errno));
			return 1;
		}
		n++;
	}
	printf("write: %u pages, %.1f ms a page\n", n, (now() - t) * 1e3 / n);
	p = verify(b, slc);
	p |= guard(1) != 0;
	printf("TRIAL %u %s: %s\n", b, slc ? "slc" : "full", p ? "FAILED" : "OK");
	return p;
}

static int refuse(void)
{
	static const unsigned int t[] = { 0, 12, 14, 24, 32, 40, 47, 304, 1780, 1782, 1913, 1915, 3828, 4095 };
	struct mtd_write_req w = { .start = 1781ull * PPB * PG, .len = PG, .usr_data = (__u64)(unsigned long)want, .mode = MTD_OPS_RAW };
	struct erase_info_user64 e;
	unsigned int i, bad = 0;

	memset(want, 0, PG);
	for (i = 0; i < sizeof(t) / sizeof(*t); i++) {
		e = (struct erase_info_user64){ (__u64)t[i] * PPB * PG, PPB * PG };
		bad += !ioctl(fd, MEMERASE64, &e);
		bad += pwrite64(fd, want, PG, (off64_t)t[i] * PPB * PG) > 0;
	}
	/* more than the block, across its end, the whole chip, raw */
	e = (struct erase_info_user64){ 1781ull * PPB * PG, 2 * PPB * PG };
	bad += !ioctl(fd, MEMERASE64, &e);
	e = (struct erase_info_user64){ 1780ull * PPB * PG, 2 * PPB * PG };
	bad += !ioctl(fd, MEMERASE64, &e);
	e = (struct erase_info_user64){ 0, 4096ull * PPB * PG };
	bad += !ioctl(fd, MEMERASE64, &e);
	bad += !ioctl(fd, MEMWRITE, &w);
	printf("REFUSE: %s\n", bad ? "FAILED" : "OK");
	return bad;
}

int main(int argc, char **argv)
{
	const char *c = argc > 1 ? argv[1] : "";
	unsigned int b = argc > 2 ? strtoul(argv[2], 0, 10) : 0;
	int slc = argc > 3 && !strcmp(argv[3], "slc"), wr = !strcmp(c, "run") || !strcmp(c, "refuse");
	struct mtd_info_user mi;

	setvbuf(stdout, NULL, _IOLBF, 0);
	fd = open(wr ? "/dev/mtd0" : "/dev/mtd0ro", wr ? O_RDWR : O_RDONLY);
	if (fd < 0 || ioctl(fd, MEMGETINFO, &mi)) {
		perror("NAND");
		return 1;
	}
	if (mi.writesize != PG || mi.erasesize != PG * PPB) {
		puts("STOP: other geometry");
		return 1;
	}
	if (!strcmp(c, "look")) {
		look(trial[0]);
		look(trial[1]);
		return 0;
	}
	if (!strcmp(c, "refuse"))
		return refuse();
	if (argc == 4 && allowed(b) && (slc || !strcmp(argv[3], "full"))) {
		if (!strcmp(c, "verify"))
			return verify(b, slc);
		if (!strcmp(c, "run"))
			return run(b, slc);
	}
	fprintf(stderr, "r104-nand-trial look | run B full|slc | verify B full|slc, B = 1781 or 1914\n");
	return 2;
}
