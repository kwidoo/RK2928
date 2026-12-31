/*
 * r104-cam: camera test for the R104, without libc, so that the same file runs
 * on Linux 6.1 and on the factory 3.0 kernel (glibc refuses 3.0).
 *
 *   r104-cam test [frames] [file.ppm]   statistics, last frame to file
 *   r104-cam live [seconds]             picture on the display
 *   r104-cam pattern 0|1|2              test image of the sensor (6.1 only)
 * Options before the command: -d N (/dev/videoN), -u (NV16 instead of NV12)
 */
#include <linux/videodev2.h>
#include <linux/fb.h>
#include <linux/fcntl.h>
#include <asm/unistd.h>
#include <asm/mman.h>
#include <linux/poll.h>

typedef unsigned char u8; typedef unsigned int u32;
#define W 640
#define H 480
#define NB 4

static long sc(long n, long a, long b, long c, long d, long e, long f)
{
	register long r7 asm("r7") = n, r0 asm("r0") = a, r1 asm("r1") = b, r2 asm("r2") = c;
	register long r3 asm("r3") = d, r4 asm("r4") = e, r5 asm("r5") = f;
	asm volatile("swi 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
	return r0;
}
#define ioctl(f, r, p) sc(__NR_ioctl, f, (long)(r), (long)(p), 0, 0, 0)
#define open(p, f, m) sc(__NR_open, (long)(p), f, m, 0, 0, 0)
#define write(f, p, n) sc(__NR_write, f, (long)(p), n, 0, 0, 0)
#define mmap(n, f, o) ((u8 *)sc(__NR_mmap2, 0, n, PROT_READ | PROT_WRITE, 1 /* MAP_SHARED */, f, (o) >> 12))
#define bad(p) ((unsigned long)(p) > -4096ul)

void *memset(void *d, int c, unsigned n) { u8 *p = d; while (n--) *p++ = c; return d; }
void *memcpy(void *d, const void *s, unsigned n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }

int raise(int s) { return sc(__NR_exit, 128 + s, 0, 0, 0, 0, 0); }	/* libgcc: division by zero */
static char ob[256]; static int on;
static void flush(void) { write(1, ob, on); on = 0; }
static void ps(const char *s) { while (*s) { ob[on++] = *s; if (*s++ == '\n' || on > 200) flush(); } }
static void pn(int v) { char b[12]; int i = 11; unsigned u = v < 0 ? -v : v; b[i] = 0; do b[--i] = '0' + u % 10; while (u /= 10); if (v < 0) b[--i] = '-'; ps(b + i); }
static void die(const char *s, long r) { ps("r104-cam: FAIL: "); ps(s); ps(", error "); pn(r); ps("\n"); sc(__NR_exit, 1, 0, 0, 0, 0, 0); }
static int num(const char *s) { int v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + *s++ - '0'; return v; }
static int eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int ms(void) { long t[2]; sc(__NR_clock_gettime, 1, (long)t, 0, 0, 0, 0); return t[0] * 1000 + t[1] / 1000000; }

static u8 *buf[NB]; static int nv16, vfd;
static int clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

/* full range BT.601; b, g, r bytes in bits 0, 8, 16 */
static u32 rgb(const u8 *f, int x, int y)
{
	const u8 *c = f + W * H + (nv16 ? y : y / 2) * W + (x & ~1);
	int Y = f[y * W + x], u = c[0] - 128, v = c[1] - 128;

	return clip(Y + (454 * u >> 8)) | clip(Y - ((88 * u + 183 * v) >> 8)) << 8 | clip(Y + (359 * v >> 8)) << 16;
}

static void stats(const u8 *f)
{
	/* mean of nine fields; bars and a real scene are easy to tell apart */
	int mn = 255, mx = 0, i, x, y;

	for (i = 0; i < W * H; i++) { if (f[i] < mn) mn = f[i]; if (f[i] > mx) mx = f[i]; }
	ps("luma min "); pn(mn); ps(" max "); pn(mx); ps("\n");
	for (i = 0; i < 8; i++) {	/* eight columns: Y, Cb, Cr */
		int s = 0, u = 0, v = 0, n = 0;
		for (y = 40; y < H - 40; y += 8)
			for (x = i * 80 + 16; x < i * 80 + 64; x += 8) {
				const u8 *c = f + W * H + (nv16 ? y : y / 2) * W + x;
				s += f[y * W + x]; u += c[0]; v += c[1]; n++;
			}
		ps("  column "); pn(i); ps(": Y "); pn(s / n); ps(" Cb "); pn(u / n); ps(" Cr "); pn(v / n); ps("\n");
	}
}

static u8 line[W * 3];
static void ppm(const char *name, const u8 *f)
{
	int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC, 0644), x, y;

	if (fd < 0) die(name, fd);
	write(fd, "P6\n640 480\n255\n", 15);
	for (y = 0; y < H; y++) {
		for (x = 0; x < W; x++) { u32 p = rgb(f, x, y); line[3 * x] = p >> 16; line[3 * x + 1] = p >> 8; line[3 * x + 2] = p; }
		write(fd, line, sizeof(line));
	}
	sc(__NR_close, fd, 0, 0, 0, 0, 0);
	ps("saved "); ps(name); ps("\n");
}

static u8 *fb; static struct fb_fix_screeninfo fi; static struct fb_var_screeninfo vi;
static void fb_open(void)
{
	int fd = open("/dev/fb0", O_RDWR, 0); long r;

	if (fd < 0) die("/dev/fb0", fd);
	if ((r = ioctl(fd, FBIOGET_FSCREENINFO, &fi)) || (r = ioctl(fd, FBIOGET_VSCREENINFO, &vi))) die("fb info", r);
	if (vi.bits_per_pixel != 32 || vi.xres < W || vi.yres < H) die("display mode", vi.bits_per_pixel);
	fb = mmap(fi.smem_len, fd, 0);
	if (bad(fb)) die("fb mmap", (long)fb);
}
static void show(const u8 *f)
{
	int ox = (vi.xres - W) / 2, oy = (vi.yres - H) / 2 + vi.yoffset, x, y;

	for (y = 0; y < H; y++) {
		u32 *d = (u32 *)(fb + (oy + y) * fi.line_length) + ox;
		for (x = 0; x < W; x++) {
			u32 p = rgb(f, x, y);
			d[x] = (p & 255) << vi.blue.offset | (p >> 8 & 255) << vi.green.offset | (p >> 16) << vi.red.offset;
		}
	}
}

static int run(int frames, int secs, const char *file)
{
	struct v4l2_format f; struct v4l2_requestbuffers rb; struct v4l2_buffer b; struct v4l2_capability cap;
	long memfd = open("/dev/mem", 2 | 010000, 0); if (bad(memfd)) die("mem", memfd);
	int i, type = V4L2_BUF_TYPE_VIDEO_CAPTURE, t0, t1 = 0, t2 = 0, n = 0, lost = 0, seq = -1; long r;

	if ((r = ioctl(vfd, VIDIOC_QUERYCAP, &cap))) die("QUERYCAP", r);
	ps("driver "); ps((char *)cap.driver); ps(", "); ps((char *)cap.card); ps("\n");
	memset(&f, 0, sizeof(f)); f.type = type;
	f.fmt.pix.width = W; f.fmt.pix.height = H; f.fmt.pix.field = V4L2_FIELD_NONE;
	f.fmt.pix.pixelformat = nv16 ? V4L2_PIX_FMT_NV16 : V4L2_PIX_FMT_NV12;
	if ((r = ioctl(vfd, VIDIOC_S_FMT, &f))) die("S_FMT", r);
	if (f.fmt.pix.width != W || f.fmt.pix.height != H) die("size", f.fmt.pix.width);
	memset(&rb, 0, sizeof(rb)); rb.count = NB; rb.type = type; rb.memory = V4L2_MEMORY_OVERLAY;
	if ((r = ioctl(vfd, VIDIOC_REQBUFS, &rb)) || rb.count < 2) die("REQBUFS", r);
	for (i = 0; i < rb.count && i < NB; i++) {
		memset(&b, 0, sizeof(b)); b.type = type; b.memory = V4L2_MEMORY_OVERLAY; b.index = i;
		b.m.offset = 0x91800000u + i * 0x100000; b.length = W * H * 2; buf[i] = mmap(W * H * 2, memfd, b.m.offset); if (bad(buf[i])) die("mmap", (long)buf[i]);
		if ((r = ioctl(vfd, VIDIOC_QBUF, &b))) die("QBUF", r);
	}
	t0 = ms();
	if ((r = ioctl(vfd, VIDIOC_STREAMON, &type))) die("STREAMON", r);
	for (;;) {
		struct pollfd p = { vfd, POLLIN, 0 };

		r = sc(__NR_poll, (long)&p, 1, 5000, 0, 0, 0);
		if (r <= 0 || (p.revents & POLLERR)) { ioctl(vfd, VIDIOC_STREAMOFF, &type); die(n ? "frames have stopped" : "no frame in 5 s", r); }
		memset(&b, 0, sizeof(b)); b.type = type; b.memory = V4L2_MEMORY_OVERLAY;
		if ((r = ioctl(vfd, VIDIOC_DQBUF, &b))) die("DQBUF", r); b.m.offset = 0x91800000u + b.index * 0x100000; b.length = W * H * 2;
		t2 = ms(); if (!n++) t1 = t2;
		if (seq >= 0 && (int)b.sequence > seq + 1) lost += b.sequence - seq - 1;
		seq = b.sequence;
		if (fb) show(buf[b.index]);
		if (secs ? t2 - t0 > secs * 1000 : n >= frames) break;
		if ((r = ioctl(vfd, VIDIOC_QBUF, &b))) die("QBUF", r);
	}
	ps("frames "); pn(n); ps(", first after "); pn(t1 - t0); ps(" ms, ");
	r = n > 1 && t2 > t1 ? (n - 1) * 10000 / (t2 - t1) : 0; pn(r / 10); ps("."); pn(r % 10); ps(" fps, skipped by the reader "); pn(lost); ps("\n");
	stats(buf[b.index]);
	if (file) ppm(file, buf[b.index]);
	if ((r = ioctl(vfd, VIDIOC_STREAMOFF, &type))) die("STREAMOFF", r);
	ps("r104-cam: OK\n");
	return 0;
}

int main(int c, char **v)
{
	char dev[] = "/dev/video0"; int i = 1, r = 2;

	for (; i < c && v[i][0] == '-'; i++) {
		if (v[i][1] == 'u') nv16 = 1;
		else if (v[i][1] == 'd' && i + 1 < c) dev[10] = v[++i][0];
	}
	if (i >= c) { ps("usage: r104-cam [-d N] [-u] test [frames] [file.ppm] | live [seconds] | pattern 0|1|2\n"); return 2; }
	vfd = open(dev, O_RDWR, 0);
	if (vfd < 0) die(dev, vfd);
	if (eq(v[i], "test")) r = run(i + 1 < c ? num(v[i + 1]) : 30, 0, i + 2 < c ? v[i + 2] : 0);
	else if (eq(v[i], "live")) { fb_open(); r = run(0, i + 1 < c ? num(v[i + 1]) : 30, 0); }
	else if (eq(v[i], "pattern") && i + 1 < c) {
		struct v4l2_control k = { V4L2_CID_TEST_PATTERN, num(v[i + 1]) }; long e = ioctl(vfd, VIDIOC_S_CTRL, &k);
		if (e) die("pattern", e);
		ps("pattern set\n"); r = 0;
	}
	return r;
}
asm(".globl _start\n_start: ldr r0, [sp]\n add r1, sp, #4\n bic sp, sp, #7\n bl main\n mov r7, #1\n swi 0\n");
