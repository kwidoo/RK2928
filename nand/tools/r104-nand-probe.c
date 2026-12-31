/* reads only: probe N page... : reads the listed pages in order, N rounds; prints time, stats, crc, bits differing from the first read */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <mtd/mtd-user.h>
static unsigned char f[64][8192], b[8192];
int main(int c, char **v)
{
	int fd = open("/dev/mtd0ro", O_RDONLY), n = atoi(v[1]), r, i, j, s; struct mtd_ecc_stats a, z; struct timespec t, u;
	for (r = 0; r < n; r++) for (i = 2; i < c && i < 66; i++) {
		long pg = strtol(v[i], 0, 0); unsigned d = 0, st[8] = {0}, x = 0;
		memset(b, 0xa5, 8192); ioctl(fd, ECCGETSTATS, &a); clock_gettime(CLOCK_MONOTONIC, &t);
		s = pread64(fd, b, 8192, (off64_t)pg * 8192); clock_gettime(CLOCK_MONOTONIC, &u); ioctl(fd, ECCGETSTATS, &z);
		if (!r) memcpy(f[i - 2], b, 8192);
		for (j = 0; j < 8192; j++) { int q = __builtin_popcount(b[j] ^ f[i - 2][j]); d += q; st[j / 1024] += q; x = x * 31 + b[j]; }
		printf("r%d p%lx ret %d us %lld corr %u fail %u hash %08x diff %u [%u %u %u %u %u %u %u %u]\n", r, pg, s, (u.tv_sec - t.tv_sec) * 1000000L + (u.tv_nsec - t.tv_nsec) / 1000, z.corrected - a.corrected, z.failed - a.failed, x, d, st[0], st[1], st[2], st[3], st[4], st[5], st[6], st[7]);
	}
	return 0;
}
