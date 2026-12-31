// r104-touch [seconds]: prints touches as text and draws them on /dev/fb0, then a summary.
// Five white crosses are targets, a touch leaves a coloured spot: it must be under the finger.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include <signal.h>
#include <linux/input.h>
static int tty = -1;
static void text(int sig) { if (tty >= 0) ioctl(tty, KDSETMODE, KD_TEXT); if (sig) _exit(3); }
static unsigned *fb;
static int fw, fh, fl;
static void spot(int x, int y, int r, unsigned c)
{
	for (int j = y - r; j <= y + r; j++) for (int i = x - r; i <= x + r; i++)
		if (fb && i >= 0 && j >= 0 && i < fw && j < fh) fb[j * fl + i] = c;
}
static void screen(void)
{
	struct fb_var_screeninfo v; struct fb_fix_screeninfo f; int d = open("/dev/fb0", O_RDWR), i, k;
	if (d < 0 || ioctl(d, FBIOGET_VSCREENINFO, &v) || ioctl(d, FBIOGET_FSCREENINFO, &f) || v.bits_per_pixel != 32) {
		puts("touch: no screen, text only"); return;
	}
	fw = v.xres; fh = v.yres; fl = f.line_length / 4;
	fb = mmap(0, f.line_length * fh, PROT_READ | PROT_WRITE, MAP_SHARED, d, 0);
	if (fb == MAP_FAILED) { fb = 0; return; }
	// graphics mode: the kernel log must not scroll the picture
	signal(SIGINT, text); signal(SIGTERM, text); signal(SIGHUP, text);
	if ((tty = open("/dev/tty1", O_RDWR | O_NOCTTY)) >= 0) ioctl(tty, KDSETMODE, KD_GRAPHICS);
	for (i = 0; i < fl * fh; i++) fb[i] = 0;
	for (k = 0; k < 5; k++) {
		int x = k == 4 ? fw / 2 : k & 1 ? fw - 60 : 60, y = k == 4 ? fh / 2 : k & 2 ? fh - 60 : 60;
		for (i = -25; i <= 25; i++) { spot(x + i, y, 1, 0xffffff); spot(x, y + i, 1, 0xffffff); }
	}
}
static const char *const zone[9] = { "top left", "top", "top right", "left", "centre", "right",
	"bottom left", "bottom", "bottom right" };
int main(int c, char **v)
{
	int secs = c > 1 ? atoi(v[1]) : 60, fd = -1, i, slot = 0, down = 0, maxf = 0, taps = 0, ev = 0;
	int id[16], x[16], y[16], isnew[16] = { 0 }, seen = 0, x0 = 9999, x1 = -1, y0 = 9999, y1 = -1;
	struct input_absinfo ax = { 0 }, ay = { 0 };
	char p[32], n[80] = "";
	struct timespec t, e;

	setvbuf(stdout, NULL, _IOLBF, 0);
	for (i = 0; i < 16; i++) { id[i] = -1; x[i] = y[i] = -1; }
	for (i = 0; i < 16; i++) {
		snprintf(p, sizeof p, "/dev/input/event%d", i);
		if ((fd = open(p, O_RDONLY | O_NONBLOCK)) < 0) continue;
		if (ioctl(fd, EVIOCGNAME(sizeof n), n) >= 0 && strstr(n, "ft5x06")) break;
		close(fd); fd = -1;
	}
	if (fd < 0) { puts("touch: no input device"); return 1; }
	ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ax); ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay);
	printf("touch: %s \"%s\", X %d..%d, Y %d..%d, listening %d s\n", p, n, ax.minimum, ax.maximum,
	       ay.minimum, ay.maximum, secs);
	// evdev sends only changes: take the last values of every finger first
	struct { __u32 code; __s32 v[16]; } st;
	st.code = ABS_MT_POSITION_X; if (ioctl(fd, EVIOCGMTSLOTS(sizeof st), &st) >= 0) memcpy(x, st.v, sizeof x);
	st.code = ABS_MT_POSITION_Y; if (ioctl(fd, EVIOCGMTSLOTS(sizeof st), &st) >= 0) memcpy(y, st.v, sizeof y);
	screen();
	clock_gettime(CLOCK_MONOTONIC, &e); e.tv_sec += secs;
	for (;;) {
		struct pollfd f = { fd, POLLIN, 0 };
		struct input_event b[64];
		int k, r;
		clock_gettime(CLOCK_MONOTONIC, &t);
		if (t.tv_sec >= e.tv_sec) break;
		if (poll(&f, 1, 500) <= 0) continue;
		if ((r = read(fd, b, sizeof b)) <= 0) continue;
		for (k = 0; k < r / (int)sizeof *b; k++) {
			int val = b[k].value;
			ev++;
			if (b[k].type == EV_ABS && slot < 16) switch (b[k].code) {
			case ABS_MT_SLOT: slot = val & 15; break;
			case ABS_MT_TRACKING_ID:
				if (val >= 0 && id[slot] < 0) { down++; isnew[slot] = 1; }
				if (val < 0 && id[slot] >= 0) { down--; printf("  finger %d up   X %4d Y %4d\n", slot, x[slot], y[slot]); }
				id[slot] = val; if (down > maxf) maxf = down; break;
			case ABS_MT_POSITION_X: x[slot] = val; break;
			case ABS_MT_POSITION_Y: y[slot] = val; break;
			}
			if (b[k].type == EV_SYN && b[k].code == SYN_DROPPED) puts("  events lost");
			if (b[k].type == EV_SYN && b[k].code == SYN_REPORT) for (i = 0; i < 16; i++) {
				static const unsigned col[5] = { 0xff3030, 0x30ff30, 0x4080ff, 0xffff30, 0xff40ff };
				if (id[i] < 0) continue;
				spot(x[i], y[i], isnew[i] ? 6 : 2, col[i % 5]);
				if (x[i] < x0) x0 = x[i];
				if (x[i] > x1) x1 = x[i];
				if (y[i] < y0) y0 = y[i];
				if (y[i] > y1) y1 = y[i];
				if (isnew[i]) {
					int q = x[i] * 3 / (ax.maximum + 1), w = y[i] * 3 / (ay.maximum + 1);
					if (q > 2) q = 2;
					if (w > 2) w = 2;
					isnew[i] = 0; taps++; seen |= 1 << (w * 3 + q);
					printf("  finger %d down X %4d Y %4d  %s\n", i, x[i], y[i], zone[w * 3 + q]);
				}
			}
		}
	}
	text(0);
	printf("touch: %d events, %d touches, up to %d fingers, X %d..%d, Y %d..%d, corners %d of 4\n", ev, taps, maxf,
	       taps ? x0 : 0, x1, taps ? y0 : 0, y1, !!(seen & 1) + !!(seen & 4) + !!(seen & 64) + !!(seen & 256));
	return taps ? 0 : 2;
}
