/*
 * r104-sound: sound test for the R104, without libc, so that the same file runs
 * on Linux 6.1 and on the factory 3.0 kernel (glibc refuses 3.0).
 *
 *   r104-sound tone [Hz] [seconds] [percent] [l|r]   sine, 440 Hz, 2 s, 10 %
 *   r104-sound sides [percent]                       left, then right, then both
 *   r104-sound play file.wav [percent]               16 bit, mono or stereo
 *   r104-sound rec file.wav [seconds]                stereo, 48 kHz, 5 s
 *   r104-sound echo [seconds] [percent]              record, then play it back
 *   r104-sound speaker on|off                        amplifier (6.1 only)
 *   r104-sound mic 0..15                             microphone gain (6.1 only)
 * The level is limited by this program only, the codec has no volume.
 */
#include <linux/fcntl.h>
#include <linux/ioctl.h>
#include <asm/unistd.h>
#include <sound/asound.h>

typedef unsigned char u8; typedef unsigned int u32; typedef short s16;

static long sc(long n, long a, long b, long c, long d, long e, long f)
{
	register long r7 asm("r7") = n, r0 asm("r0") = a, r1 asm("r1") = b, r2 asm("r2") = c;
	register long r3 asm("r3") = d, r4 asm("r4") = e, r5 asm("r5") = f;
	asm volatile("swi 0" : "+r"(r0) : "r"(r7), "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5) : "memory");
	return r0;
}
#define ioctl(f, r, p) sc(__NR_ioctl, f, (long)(r), (long)(p), 0, 0, 0)
#define open(p, f, m) sc(__NR_open, (long)(p), f, m, 0, 0, 0)
#define close(f) sc(__NR_close, f, 0, 0, 0, 0, 0)
#define write(f, p, n) sc(__NR_write, f, (long)(p), n, 0, 0, 0)
#define read(f, p, n) sc(__NR_read, f, (long)(p), n, 0, 0, 0)

void *memset(void *d, int c, unsigned n) { u8 *p = d; while (n--) *p++ = c; return d; }
void *memcpy(void *d, const void *s, unsigned n) { u8 *p = d; const u8 *q = s; while (n--) *p++ = *q++; return d; }
int raise(int s) { return sc(__NR_exit, 128 + s, 0, 0, 0, 0, 0); }

static char ob[256]; static int on;
static void flush(void) { write(1, ob, on); on = 0; }
static void ps(const char *s) { while (*s) { ob[on++] = *s; if (*s++ == '\n' || on > 200) flush(); } }
static void pn(int v) { char b[12]; int i = 11; unsigned u = v < 0 ? -v : v; b[i] = 0; do b[--i] = '0' + u % 10; while (u /= 10); if (v < 0) b[--i] = '-'; ps(b + i); }
static void die(const char *s, long r) { ps("r104-sound: FAIL: "); ps(s); if (r) { ps(", error "); pn(r); } ps("\n"); sc(__NR_exit, 1, 0, 0, 0, 0, 0); }
static int num(const char *s) { int v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + *s++ - '0'; return v; }
static int eq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int range(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

#define PERIOD 1024
#define BUFFER 4096
static int pcm, xruns;

static void set(struct snd_pcm_hw_params *p, int n, u32 v)
{
	struct snd_interval *i = &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];

	i->min = i->max = v;
	i->openmin = i->openmax = 0;
	i->integer = 1;
}

static void mask(struct snd_pcm_hw_params *p, int n, int bit)
{
	struct snd_mask *m = &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK];

	memset(m, 0, sizeof(*m));
	m->bits[bit / 32] = 1u << bit % 32;
}

static void start(int rec, int rate)
{
	static struct snd_pcm_hw_params h; static struct snd_pcm_sw_params s;
	long r;

	pcm = open(rec ? "/dev/snd/pcmC0D0c" : "/dev/snd/pcmC0D0p", O_RDWR, 0);
	if (pcm < 0) die("no sound device", pcm);
	memset(&h, 0xff, sizeof(h));
	h.flags = h.rmask = h.cmask = h.info = 0;
	for (u32 i = 0; i < sizeof(h.intervals) / sizeof(*h.intervals); i++) {
		memset(&h.intervals[i], 0, sizeof(*h.intervals)); h.intervals[i].max = ~0u;
	}
	mask(&h, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
	mask(&h, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
	mask(&h, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
	set(&h, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
	set(&h, SNDRV_PCM_HW_PARAM_RATE, rate);
	set(&h, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD);
	set(&h, SNDRV_PCM_HW_PARAM_BUFFER_SIZE, BUFFER);
	h.rmask = ~0u;
	if ((r = ioctl(pcm, SNDRV_PCM_IOCTL_HW_PARAMS, &h))) die("parameters refused", r);
	s.period_step = 1;
	s.avail_min = PERIOD;
	s.start_threshold = rec ? 1 : BUFFER;
	s.stop_threshold = BUFFER;
	s.boundary = BUFFER;
	while (s.boundary * 2 <= 0x7fffffff - BUFFER) s.boundary *= 2;
	if ((r = ioctl(pcm, SNDRV_PCM_IOCTL_SW_PARAMS, &s))) die("software parameters refused", r);
	if ((r = ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE, 0))) die("prepare", r);
}

static void xfer(int rec, s16 *b, int frames)
{
	while (frames > 0) {
		struct snd_xferi x = { .buf = b, .frames = frames };
		long r = ioctl(pcm, rec ? SNDRV_PCM_IOCTL_READI_FRAMES : SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x);

		if (r == -32) {			/* EPIPE: too late */
			xruns++;
			if ((r = ioctl(pcm, SNDRV_PCM_IOCTL_PREPARE, 0))) die("prepare", r);
			continue;
		}
		if (r < 0) die(rec ? "read" : "write", r);
		b += x.result * 2; frames -= x.result;
	}
}

static void finish(int rec)
{
	if (!rec) {
		long r = ioctl(pcm, SNDRV_PCM_IOCTL_DRAIN, 0);
		if (r) die("drain", r);
	}
	close(pcm);
	ps("r104-sound: "); ps(rec ? "recorded" : "played"); ps(", late "); pn(xruns); ps(" times\n");
	xruns = 0;
}

static s16 buf[PERIOD * 2];

static void tone(int hz, int sec10, int percent, int side)
{
	const int rate = 48000, n = rate / 10 * sec10, ramp = 2400;
	double w = 6.283185307179586 * hz / rate, w2 = w * w, a = 327.0 * percent;
	double si = w * (1 - w2 / 6 * (1 - w2 / 20 * (1 - w2 / 42 * (1 - w2 / 72))));
	double co = 1 - w2 / 2 * (1 - w2 / 12 * (1 - w2 / 30 * (1 - w2 / 56 * (1 - w2 / 90))));
	double x = 1, y = 0;

	ps("r104-sound: "); pn(hz); ps(" Hz, "); pn(percent); ps(" %, ");
	ps(side == 1 ? "left" : side == 2 ? "right" : "both sides"); ps("\n");
	start(0, rate);
	for (int i = 0; i < n; ) {
		int k;
		for (k = 0; k < PERIOD; k++, i++) {
			double t = x * co - y * si, g = i < ramp ? i : n - i < ramp ? (n > i ? n - i : 0) : ramp;
			s16 v = y * a * g / ramp;

			y = y * co + x * si; x = t;
			buf[2 * k] = side == 2 ? 0 : v; buf[2 * k + 1] = side == 1 ? 0 : v;
		}
		xfer(0, buf, PERIOD);
	}
	finish(0);
}

static u32 le(const u8 *p, int n) { u32 v = 0; while (n--) v = v << 8 | p[n]; return v; }

static int all(int f, void *p, int n)
{
	int g = 0;

	while (g < n) { int r = read(f, (u8 *)p + g, n - g); if (r <= 0) break; g += r; }
	return g;
}

static void play(const char *name, int percent)
{
	u8 h[40]; int ch = 0, rate = 0, f = open(name, O_RDONLY, 0); u32 left;
	static s16 in[PERIOD * 2];

	if (f < 0) die("cannot open the file", f);
	if (all(f, h, 12) != 12 || le(h, 4) != 0x46464952 || le(h + 8, 4) != 0x45564157) die("not a WAV file", 0);
	for (;;) {
		if (all(f, h, 8) != 8) die("no data in the file", 0);
		left = le(h + 4, 4);
		if (le(h, 4) == 0x61746164) break;
		if (le(h, 4) == 0x20746d66 && left >= 16 && left <= 40) {
			all(f, h, left);
			if ((le(h, 2) != 1 && le(h, 2) != 0xfffe) || le(h + 14, 2) != 16) die("only 16 bit PCM", 0);
			ch = le(h + 2, 2); rate = le(h + 4, 4);
		} else {
			left += left & 1;
			while (left) { u32 k = left > sizeof(in) ? sizeof(in) : left; if (all(f, in, k) != k) die("short file", 0); left -= k; }
		}
	}
	if (ch < 1 || ch > 2) die("only mono or stereo", 0);
	ps("r104-sound: "); pn(rate); ps(" Hz, channels "); pn(ch); ps(", "); pn(percent); ps(" %\n");
	start(0, rate);
	while (left) {
		u32 k = PERIOD * 2 * ch; int g;

		if (k > left) k = left;
		g = all(f, in, k); left = g < k ? 0 : left - g; g /= 2 * ch;
		for (int i = 0; i < g; i++) {
			buf[2 * i] = in[i * ch] * percent / 100; buf[2 * i + 1] = in[i * ch + ch - 1] * percent / 100;
		}
		xfer(0, buf, g);
	}
	finish(0);
}

#define RATE 48000		/* one clock for both directions */
#define MAXSEC 30
static s16 mem[RATE * MAXSEC * 2]; static int mid[2];

/* peak without the constant part, per side; the first half second is the codec settling */
static int record(int sec)
{
	int n = RATE * sec, top = 0;

	ps("r104-sound: recording "); pn(sec); ps(" s, speak now\n");
	start(1, RATE);
	for (int i = 0; i < n; i += 800) xfer(1, mem + 2 * i, 800);
	finish(1);
	for (int c = 0; c < 2; c++) {
		int mean = 0, pk = 0, cl = 0, from = RATE / 2;

		for (int i = from; i < n; i += 64) mean += mem[2 * i + c];
		mid[c] = mean /= (n - from) / 64;
		for (int i = 0; i < n; i++) {
			int v = mem[2 * i + c], a = v - mean;
			if (i >= from) { if (a < 0) a = -a; if (a > pk) pk = a; if (v > 32700 || v < -32700) cl++; }
		}
		ps(c ? "  right" : "  left"); ps(": peak "); pn(pk); ps(", constant part "); pn(mean); ps(", clipped samples "); pn(cl); ps("\n");
		if (pk > top) top = pk;
	}
	return top;
}

static void rec(const char *name, int sec)
{
	u32 n = RATE * sec * 4, h[11] = { 0x46464952, 36 + n, 0x45564157, 0x20746d66, 16, 2 << 16 | 1, RATE, RATE * 4, 16 << 16 | 4, 0x61746164, n };
	int f = open(name, O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (f < 0) die("cannot create the file", f);
	record(sec);
	write(f, h, 44);
	if (write(f, mem, n) != n) die("the file was not written in full", 0);
	close(f);
	ps("r104-sound: written to "); ps(name); ps("\n");
}

static void echo(int sec, int percent)
{
	int top = record(sec), gain;		/* gain in 1/256, at most 16 */

	gain = range(top ? 327 * percent * 256 / top : 0, 0, 4096);
	ps("r104-sound: playing it back, gain "); pn(gain * 100 / 256); ps(" %\n");
	start(0, RATE);
	for (int i = RATE / 2; i + PERIOD <= RATE * sec; i += PERIOD) {
		for (int k = 0; k < 2 * PERIOD; k++) buf[k] = range((mem[2 * i + k] - mid[k & 1]) * gain / 256, -327 * percent, 327 * percent);
		xfer(0, buf, PERIOD);
	}
	finish(0);
}

static void control(const char *name, int v, int n)
{
	static struct snd_ctl_elem_value e;
	int f = open("/dev/snd/controlC0", O_RDWR, 0); long r;

	if (f < 0) die("no sound device", f);
	e.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
	for (int i = 0; name[i]; i++) e.id.name[i] = name[i];
	for (int i = 0; i < n; i++) e.value.integer.value[i] = v;
	r = ioctl(f, SNDRV_CTL_IOCTL_ELEM_WRITE, &e);
	if (r < 0) die(name, r);
	ps(name); ps(": "); pn(v); ps("\n");
}

__attribute__((used)) void cmain(long *sp)
{
	int c = sp[0]; char **v = (char **)(sp + 1); const char *x = c > 1 ? v[1] : "";
#define ARG(n, d, lo, hi) range(c > n ? num(v[n]) : d, lo, hi)
	if (eq(x, "tone")) tone(ARG(2, 440, 20, 8000), 10 * ARG(3, 2, 1, 60), ARG(4, 10, 1, 100), c > 5 ? v[5][0] == 'l' ? 1 : v[5][0] == 'r' ? 2 : 0 : 0);
	else if (eq(x, "sides")) { int p = ARG(2, 10, 1, 100); tone(440, 15, p, 1); tone(880, 15, p, 2); tone(660, 15, p, 0); }
	else if (eq(x, "play") && c > 2) play(v[2], ARG(3, 30, 1, 100));
	else if (eq(x, "rec") && c > 2) rec(v[2], ARG(3, 5, 1, MAXSEC));
	else if (eq(x, "echo")) echo(ARG(2, 5, 1, MAXSEC), ARG(3, 30, 1, 100));
	else if (eq(x, "speaker") && c > 2) control("Speaker Switch", eq(v[2], "on"), 1);
	else if (eq(x, "mic") && c > 2) control("Mic Capture Volume", ARG(2, 15, 0, 15), 2);
	else { ps("r104-sound tone [Hz] [s] [%] [l|r] | sides [%] | play file.wav [%] | rec file.wav [s]\n"); ps("  echo [s] [%] | speaker on|off | mic 0..15\n"); sc(__NR_exit, 2, 0, 0, 0, 0, 0); }
	flush();
	sc(__NR_exit, 0, 0, 0, 0, 0, 0);
}
asm(".globl _start\n_start: mov r0, sp\n bic sp, sp, #7\n bl cmain\n");
