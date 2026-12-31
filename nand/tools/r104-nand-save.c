// SPDX-License-Identifier: GPL-2.0
/*
 * r104-nand-save: copies chosen blocks of the R104 NAND to stdout. Reads only: the device is
 * opened O_RDONLY, no writing ioctl is in this file.
 *   scan            text, one line per block: page 0 and page 1, state and the 32 spare bytes
 *   clean Z B...    like save, for a kernel whose driver does not reset the BCH engine (before patch 0025):
 *                   an uncorrectable read there spoils the next corrected ones. Page Z (no bit errors) is
 *                   read before every page, a page counts only if two reads that needed no read-retry
 *                   (told by their time) agree; state 5 = never got such a pair, do not trust the data
 *   save B...       every page of the blocks, decoded: record header, 8192 data, 32 spare bytes
 * Erased pages of "save" are only a header. Header: "R4NP", block, page, state, corrected bits, length (LE32).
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

enum { GOOD, FIXED, ERASED, BAD, ERR, SUSPECT };
static int fd;
static struct mtd_info_user mi;
static unsigned char buf[8192], oob[32];

static int all_ff(const unsigned char *p, int n) { while (n && *p == 0xff) { p++; n--; } return !n; }

static int readoob(unsigned int page, int n)
{
	struct mtd_oob_buf64 o = { .start = (__u64)page * 8192, .length = n, .usr_ptr = (__u64)(unsigned long)oob };

	memset(oob, 0xff, sizeof(oob));
	return ioctl(fd, MEMREADOOB64, &o);
}

static int rd(unsigned int page, unsigned int *n)
{
	struct mtd_ecc_stats a, b;
	ssize_t r;

	*n = 0;
	if (ioctl(fd, ECCGETSTATS, &a))
		return ERR;
	r = pread64(fd, buf, 8192, (off64_t)page * 8192);
	if (r != 8192 && errno != EBADMSG && errno != EUCLEAN)
		return ERR;
	if (ioctl(fd, ECCGETSTATS, &b))
		return ERR;
	*n = b.corrected - a.corrected;
	if (b.failed != a.failed)
		return BAD;
	if (all_ff(buf, 8192)) {
		if (readoob(page, 32) || all_ff(oob, 32))
			return ERASED;
	}
	return *n ? FIXED : GOOD;
}

static long now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000L + t.tv_nsec / 1000; }

static int rd_clean(unsigned int z, unsigned int page, unsigned int *n)
{
	static unsigned char keep[8192];
	int i, s = BAD, have = 0, fails = 0;
	long t;

	for (i = 0; i < 24; i++) {
		if (rd(z, n) != GOOD)
			return ERR;
		t = now();
		s = rd(page, n);
		t = now() - t;
		if (s == ERASED || s == ERR)
			return s;
		if (s == BAD) {
			if (++fails == 3 && !have)
				return BAD;
			continue;
		}
		if (t > 2300)
			continue;
		if (have && !memcmp(keep, buf, 8192))
			return s;
		memcpy(keep, buf, 8192);
		have = 1;
	}
	return s == BAD ? BAD : SUSPECT;
}

static void out(const void *p, size_t n) { if (fwrite(p, 1, n, stdout) != n) { perror("stdout"); exit(1); } }

static void rec(unsigned int page, unsigned int state, unsigned int bits, unsigned int len)
{
	unsigned int h[6] = { 0x504e3452, page / 256, page % 256, state, bits, len };

	out(h, sizeof(h));
}

int main(int c, char **v)
{
	unsigned int b, p, n, z = 0, cnt[6] = { 0 };
	int i, k, s;

	fd = open(getenv("R104_MTD") ?: "/dev/mtd0ro", O_RDONLY);
	if (c < 2 || fd < 0 || ioctl(fd, MEMGETINFO, &mi) || mi.writesize != 8192 || mi.oobsize != 640 || mi.erasesize != 256 * 8192) {
		fprintf(stderr, "r104-nand-save scan | save B...; NAND: %s\n", strerror(errno));
		return 1;
	}
	if (!strcmp(v[1], "scan")) {
		for (b = 0; b < 4096; b++) {
			printf("%u", b);
			for (p = 0; p < 2; p++) {
				s = rd(b * 256 + p, &n);
				readoob(b * 256 + p, 32);
				printf(" %c%u ", "gceUX"[s], n);
				for (k = 0; k < 32; k++)
					printf("%02x", oob[k]);
			}
			putchar('\n');
		}
		return fflush(stdout) ? 1 : 0;
	}
	k = !strcmp(v[1], "clean") && c > 3;
	if (k)
		z = strtoul(v[2], 0, 0);
	else if (strcmp(v[1], "save"))
		return 2;
	for (i = 2 + k; i < c; i++) {
		b = strtoul(v[i], 0, 0);
		for (p = 0; p < 256 && b < 4096; p++) {
			s = k ? rd_clean(z, b * 256 + p, &n) : rd(b * 256 + p, &n);
			cnt[s]++;
			if (s == ERASED || s == ERR) {
				rec(b * 256 + p, s, n, 0);
				continue;
			}
			readoob(b * 256 + p, 32);
			rec(b * 256 + p, s, n, 8224);
			out(buf, 8192);
			out(oob, 32);
		}
	}
	fprintf(stderr, "good %u, corrected %u, erased %u, unreadable %u, errors %u, suspect %u\n", cnt[0], cnt[1], cnt[2], cnt[3], cnt[4], cnt[5]);
	return fflush(stdout) ? 1 : 0;
}
