// SPDX-License-Identifier: GPL-2.0
/*
 * r104-nand-guard: reads only.
 *   r104-nand-guard save FILE      sums of pages outside the area for Debian (blocks 640-3827): loader, kernels, 3.0, neighbours, samples
 *   r104-nand-guard compare FILE   the same pages again, says what differs
 *   r104-nand-guard bits           every page of the area "debian": corrected bits, unreadable pages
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
#define FIRST 640
#define END 3828

static int fd;
static unsigned int buf[PG / 4];

/* 0 if unreadable, else the sum; *bits = corrected bits */
static unsigned int rd(long long page, unsigned int *bits, int *erased)
{
	struct mtd_ecc_stats a, b;
	unsigned int c = ~0u, i, f = ~0u;
	ssize_t r;

	if (ioctl(fd, ECCGETSTATS, &a))
		return 0;
	errno = 0;
	r = pread64(fd, buf, PG, page * PG);
	if ((r != PG && errno != EBADMSG && errno != EUCLEAN) || ioctl(fd, ECCGETSTATS, &b) || b.failed != a.failed)
		return 0;
	*bits = b.corrected - a.corrected;
	for (i = 0; i < PG / 4; i++) {
		f &= buf[i];
		c = (c ^ buf[i]) * 2654435761u;
		c ^= c >> 15;
	}
	if (erased)
		*erased = f == ~0u;
	return c | 1;
}

static int guarded(unsigned int b, unsigned int p)
{
	if (b >= FIRST && b < END)
		return 0;
	if (b < 12)
		return p < 8;
	if (b < 48 || (b >= FIRST - 4 && b < FIRST) || (b >= END && b < END + 8) || (b >= 1912 && b < 1918))
		return 1;
	return p == 0 && (b < FIRST ? b % 4 == 0 : b % 32 == 0);
}

int main(int argc, char **argv)
{
	int cmp = argc == 3 && !strcmp(argv[1], "compare"), er;
	unsigned int b, p, n = 0, bad = 0, diff = 0, c, o, bits;
	time_t t = time(NULL);
	FILE *f = NULL;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc == 2 && !strcmp(argv[1], "bits")) {
		unsigned int h[8] = { 0 }, max = 0, maxp = 0, empty = 0, N;
		unsigned long long sum = 0;
		struct mtd_info_user mi;

		fd = open("/dev/mtd1ro", O_RDONLY);
		if (fd < 0 || ioctl(fd, MEMGETINFO, &mi) || mi.erasesize != PPB / 2 * PG)
			return puts("no area"), 1;
		N = mi.size / mi.erasesize;
		for (b = 0; b < N; b++) {
			long long ofs = (long long)b * mi.erasesize;

			if (ioctl(fd, MEMGETBADBLOCK, &ofs) > 0)
				continue;
			for (p = 0; p < PPB / 2; p++) {
				c = rd((long long)b * PPB / 2 + p, &bits, &er);
				if (!c) {
					bad++;
					printf("area block %u page %u UNREADABLE\n", b, p);
					continue;
				}
				if (er) {
					empty++;
					if (p == 2)	/* the two headers only: the rest is empty too */
						break;
					continue;
				}
				n++;
				sum += bits;
				h[bits < 7 ? bits : 7]++;
				if (bits > max)
					max = bits, maxp = b * 1000 + p;
			}
		}
		printf("bits: %u pages with data, unreadable %u, corrected bits mean %llu.%02llu, max %u of 320 (block %u page %u)\n",
		       n, bad, n ? sum / n : 0, n ? sum * 100 / n % 100 : 0, max, maxp / 1000, maxp % 1000);
		printf("pages with 0..6 and more bits:");
		for (b = 0; b < 8; b++)
			printf(" %u", h[b]);
		printf("; %ld s\n", (long)(time(NULL) - t));
		return bad != 0;
	}
	if (argc != 3 || (!cmp && strcmp(argv[1], "save"))) {
		puts("r104-nand-guard save FILE | compare FILE | bits");
		return 2;
	}
	fd = open("/dev/mtd0ro", O_RDONLY);
	f = fopen(argv[2], cmp ? "r" : "w");
	if (fd < 0 || !f)
		return perror("open"), 1;
	for (b = 0; b < 4096; b++)
		for (p = 0; p < PPB; p++) {
			if (!guarded(b, p))
				continue;
			n++;
			c = rd(b * PPB + p, &bits, NULL);
			bad += !c;
			if (!cmp) {
				fprintf(f, "%x\n", c);
				continue;
			}
			if (fscanf(f, "%x", &o) != 1)
				return puts("short file"), 1;
			if (o && c && o != c) {
				diff++;
				printf("GUARD: block %u page %u CHANGED\n", b, p);
			} else if (!o != !c) {
				printf("guard: block %u page %u %s\n", b, p, c ? "readable now" : "not readable now");
			}
		}
	if (fclose(f))
		return perror("file"), 1;
	printf("guard %s: %u pages, unreadable %u, %s; %ld s\n", argv[1], n, bad,
	       cmp ? diff ? "CHANGED" : "nothing changed" : "saved", (long)(time(NULL) - t));
	return diff != 0;
}
