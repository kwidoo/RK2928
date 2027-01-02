// SPDX-License-Identifier: GPL-2.0
/*
 * r104-ubi: UBI on the "debian" area of the NAND of the R104, without mtd-utils.
 *   r104-ubi info             the area and its bad blocks, reads only
 *   r104-ubi format YES       erases every good block of the area: all data in it is lost
 *   r104-ubi attach | detach
 *   r104-ubi mkvol [MiB]      volume "debian", without a size all the space
 * Then: mount -t ubifs ubi0:debian /mnt
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <mtd/mtd-user.h>
#include <mtd/ubi-user.h>

static int mtdnum(void)
{
	char p[64], n[32];
	int i;
	FILE *f;

	for (i = 0; i < 8; i++) {
		snprintf(p, sizeof(p), "/sys/class/mtd/mtd%d/name", i);
		f = fopen(p, "r");
		if (!f)
			continue;
		if (fscanf(f, "%31s", n) == 1 && !strcmp(n, "debian")) {
			fclose(f);
			return i;
		}
		fclose(f);
	}
	return -1;
}

static long num(const char *p)
{
	long v = -1;
	FILE *f = fopen(p, "r");

	if (f && fscanf(f, "%ld", &v) != 1)
		v = -1;
	if (f)
		fclose(f);
	return v;
}

static int die(const char *s)
{
	printf("%s: %s\n", s, strerror(errno));
	return 1;
}

int main(int argc, char **argv)
{
	const char *c = argc > 1 ? argv[1] : "";
	int m = mtdnum(), fd, bad = 0, failed = 0, n = 0;
	struct mtd_info_user mi;
	struct erase_info_user64 e;
	long long size = 0, o;
	char p[64];
	FILE *f;

	setvbuf(stdout, NULL, _IOLBF, 0);
	if (m < 0) {
		puts("no area \"debian\" in this kernel");
		return 1;
	}
	if (!strcmp(c, "info") || (!strcmp(c, "format") && argc > 2 && !strcmp(argv[2], "YES"))) {
		snprintf(p, sizeof(p), "/dev/mtd%d%s", m, *c == 'i' ? "ro" : "");
		fd = open(p, *c == 'i' ? O_RDONLY : O_RDWR);
		if (fd < 0 || ioctl(fd, MEMGETINFO, &mi))
			return die(p);
		snprintf(p, sizeof(p), "/sys/class/mtd/mtd%d/size", m);
		if ((f = fopen(p, "r"))) {
			if (fscanf(f, "%lld", &size) != 1)
				size = 0;
			fclose(f);
		}
		for (o = 0; o < size; o += mi.erasesize) {
			n++;
			if (ioctl(fd, MEMGETBADBLOCK, &o) > 0) {
				bad++;
				printf("block %d of the area is bad\n", n - 1);
				continue;
			}
			e.start = o;
			e.length = mi.erasesize;
			if (*c == 'f' && ioctl(fd, MEMERASE64, &e)) {
				printf("erase of block %d of the area: %s\n", n - 1, strerror(errno));
				failed++;
				if (ioctl(fd, MEMSETBADBLOCK, &o))
					return die("mark");
			}
		}
		printf("mtd%d: %d blocks of %u KiB, page %u, bad %d%s, erase failures %d\n", m, n, mi.erasesize >> 10,
		       mi.writesize, bad, *c == 'f' ? ", the others are erased" : "", failed);
		return 0;
	}
	if (!strcmp(c, "attach")) {
		struct ubi_attach_req a = { .ubi_num = 0, .mtd_num = m };

		/*
		 * UBI counts its reserve from the whole chip, 8 blocks for each
		 * unit here: 3 % of the area, by default it would be 160 blocks.
		 */
		snprintf(p, sizeof(p), "/sys/class/mtd/mtd%d/size", m);
		f = fopen(p, "r");
		if (f) {
			if (fscanf(f, "%lld", &size) != 1)
				size = 0;
			fclose(f);
		}
		if (size > 0)
			a.max_beb_per1024 = (size >> 20) * 3 / 100 / 8 + 1;

		fd = open("/dev/ubi_ctrl", O_RDWR);
		if (fd < 0 || ioctl(fd, UBI_IOCATT, &a))
			return die("attach");
	} else if (!strcmp(c, "detach")) {
		int u = 0;

		fd = open("/dev/ubi_ctrl", O_RDWR);
		if (fd < 0 || ioctl(fd, UBI_IOCDET, &u))
			return die("detach");
		puts("detached");
		return 0;
	} else if (!strcmp(c, "mkvol")) {
		struct ubi_mkvol_req v = { .vol_id = UBI_VOL_NUM_AUTO, .alignment = 1, .vol_type = UBI_DYNAMIC_VOLUME, .name_len = 6 };
		long leb = num("/sys/class/ubi/ubi0/eraseblock_size"), av = num("/sys/class/ubi/ubi0/avail_eraseblocks");

		strcpy(v.name, "debian");
		v.bytes = argc > 2 ? atoll(argv[2]) << 20 : (long long)leb * av;
		fd = open("/dev/ubi0", O_RDWR);
		if (fd < 0 || leb < 0 || ioctl(fd, UBI_IOCMKVOL, &v))
			return die("mkvol");
	} else {
		puts("r104-ubi info | format YES | attach | detach | mkvol [MiB]");
		return 2;
	}
	printf("ubi0: %ld blocks, LEB %ld, free %ld, bad %ld, reserve for bad %ld, largest erase count %ld\n",
	       num("/sys/class/ubi/ubi0/total_eraseblocks"), num("/sys/class/ubi/ubi0/eraseblock_size"),
	       num("/sys/class/ubi/ubi0/avail_eraseblocks"), num("/sys/class/ubi/ubi0/bad_peb_count"),
	       num("/sys/class/ubi/ubi0/reserved_for_bad"), num("/sys/class/ubi/ubi0/max_ec"));
	return 0;
}
