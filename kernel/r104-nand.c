// SPDX-License-Identifier: GPL-2.0
/*
 * r104-nand: looks at the NAND of the R104 through /dev/mtd0ro. Reads only: the device is
 * opened O_RDONLY and no writing ioctl is in this file.
 *   r104-nand info
 *   r104-nand boot            ID blocks: blocks 0 to 11, first pages
 *   r104-nand sample [step]   one page of every <step>-th block: good, corrected, erased, bad
 *   r104-nand page B P [n]    n pages from block B page P: state and first bytes
 *   r104-nand dump B P n      the same pages to stdout, raw data without OOB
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

static int fd;
static struct mtd_info_user mi;
static unsigned char *buf, oob[1024];
static unsigned int ppb;

enum { GOOD, FIXED, ERASED, BAD, ERR };
static const char *const name[] = { "good", "corrected", "erased", "UNREADABLE", "ERROR" };

/* reads one page, *n = corrected bits (all steps) */
static int rd(unsigned int page, unsigned int *n)
{
	struct mtd_ecc_stats a, b;
	size_t i;
	ssize_t r;

	*n = 0;
	if (ioctl(fd, ECCGETSTATS, &a))
		return ERR;
	r = pread64(fd, buf, mi.writesize, (off64_t)page * mi.writesize);
	if (r != (ssize_t)mi.writesize && errno != EBADMSG && errno != EUCLEAN)
		return ERR;
	if (ioctl(fd, ECCGETSTATS, &b))
		return ERR;
	*n = b.corrected - a.corrected;
	if (b.failed != a.failed)
		return BAD;
	for (i = 0; i < mi.writesize && buf[i] == 0xff; i++)
		;
	if (i == mi.writesize)
		return ERASED;
	return *n ? FIXED : GOOD;
}

static void oobline(unsigned int page)
{
	struct mtd_oob_buf64 o = { .start = (__u64)page * mi.writesize, .length = 32, .usr_ptr = (__u64)(unsigned long)oob };
	int i;

	if (ioctl(fd, MEMREADOOB64, &o))
		return;
	printf("   oob");
	for (i = 0; i < 32; i++)
		printf("%s%02x", i & 3 ? "" : " ", oob[i]);
	putchar('\n');
}

static void show(unsigned int page, int full)
{
	unsigned int n;
	int i, s = rd(page, &n);

	printf("block %u page %u: %s, corrected bits %u", page / ppb, page % ppb, name[s], n);
	if (s == GOOD || s == FIXED || s == BAD) {
		printf(", data");
		for (i = 0; i < 16; i++)
			printf(" %02x", buf[i]);
	}
	putchar('\n');
	if (full)
		oobline(page);
}

int main(int argc, char **argv)
{
	unsigned int i, n, step, cnt[5] = { 0 }, max = 0, blocks;
	unsigned int B = argc > 2 ? strtoul(argv[2], 0, 0) : 0, P = argc > 3 ? strtoul(argv[3], 0, 0) : 0;
	const char *c = argc > 1 ? argv[1] : "info";
	struct timespec t0, t1;
	unsigned long long size = 0;
	FILE *f;

	setvbuf(stdout, NULL, _IOLBF, 0);
	fd = open(getenv("R104_MTD") ?: "/dev/mtd0ro", O_RDONLY);
	if (fd < 0 || ioctl(fd, MEMGETINFO, &mi)) {
		perror("NAND");
		return 1;
	}
	buf = malloc(mi.writesize);
	ppb = mi.erasesize / mi.writesize;
	blocks = 4096;
	if ((f = fopen("/sys/class/mtd/mtd0/size", "r"))) {
		if (fscanf(f, "%llu", &size) == 1)
			blocks = size / mi.erasesize;
		fclose(f);
	}
	if (!strcmp(c, "info")) {
		printf("page %u + %u, block %u KiB, size %u MiB, flags 0x%x: %s\n", mi.writesize, mi.oobsize,
		       mi.erasesize >> 10, (unsigned int)(size >> 20), mi.flags, mi.flags & MTD_WRITEABLE ? "WRITEABLE" : "read only");
	} else if (!strcmp(c, "boot")) {
		static const unsigned char tag[] = { 0x3b, 0x8c, 0xdc, 0xfc };

		for (i = 0; i < 12; i++) {
			int s = rd(i * ppb, &n);

			printf("block %2u: %s, corrected bits %u, first bytes %02x %02x %02x %02x%s\n", i, name[s], n,
			       buf[0], buf[1], buf[2], buf[3], !memcmp(buf, tag, 4) ? "  <- ID block" : "");
		}
	} else if (!strcmp(c, "sample")) {
		step = B ? B : 16;
		clock_gettime(CLOCK_MONOTONIC, &t0);
		for (i = 0; i < blocks; i += step) {
			int s = rd(i * ppb, &n);

			cnt[s]++;
			if (n > max)
				max = n;
			if (s == BAD || s == ERR)
				printf("block %u: %s\n", i, name[s]);
		}
		clock_gettime(CLOCK_MONOTONIC, &t1);
		printf("sample: good %u, corrected %u (up to %u bits in a page), erased %u, unreadable %u, errors %u; %ld ms\n",
		       cnt[GOOD], cnt[FIXED], max, cnt[ERASED], cnt[BAD], cnt[ERR],
		       (long)((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000));
	} else if (!strcmp(c, "page") && argc > 3) {
		n = argc > 4 ? strtoul(argv[4], 0, 0) : 1;
		for (i = 0; i < n; i++)
			show(B * ppb + P + i, 1);
	} else if (!strcmp(c, "dump") && argc > 4) {
		n = strtoul(argv[4], 0, 0);
		for (i = 0; i < n; i++) {
			unsigned int k;
			int s = rd(B * ppb + P + i, &k);

			fprintf(stderr, "block %u page %u: %s, corrected bits %u\n", B, P + i, name[s], k);
			if (write(1, buf, mi.writesize) != (ssize_t)mi.writesize)
				return 1;
		}
	} else {
		fprintf(stderr, "r104-nand info | boot | sample [step] | page BLOCK PAGE [n] | dump BLOCK PAGE n\n");
		return 2;
	}
	return 0;
}
