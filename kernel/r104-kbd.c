// r104-kbd: on-screen keyboard for the Linux text console (framebuffer, no X needed).
// Show and hide: the Volume Up button, a swipe up from the bottom edge, the Hide key, or SIGUSR1.
// While the keyboard is shown the console is made shorter, so no text is covered.
// Keys go into the active console with TIOCSTI: root only, no uinput needed.
// Usage: r104-kbd          stay in the foreground
//        r104-kbd -d       go to the background
//        r104-kbd toggle   show or hide the running keyboard
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include "font.h"

#define PIDFILE "/run/r104-kbd.pid"
#define ROWS 5
#define UNITS 60		// one row is 60 units wide, a letter key is 4
#define ROW_H 56
#define BG 0x202428
#define TOGGLE_KEY KEY_VOLUMEUP
#define SLOTS 10

enum { CHR, SEQ, SHIFT, CTRL, ALT, FN, HIDE };
struct key {
	unsigned char row, w, kind;
	const char *label;	// CHR: the plain and the shifted character
	const char *seq;	// SEQ: what is sent
	const char *fnlabel, *fnseq;
	short x0, x1;
};
#define C(r, s) { r, 4, CHR, s }
#define F(r, s, n, q) { r, 4, CHR, s, 0, "F" n, q }
static struct key keys[] = {
	C(0, "`~"), F(0, "1!", "1", "\033[[A"), F(0, "2@", "2", "\033[[B"), F(0, "3#", "3", "\033[[C"),
	F(0, "4$", "4", "\033[[D"), F(0, "5%", "5", "\033[[E"), F(0, "6^", "6", "\033[17~"),
	F(0, "7&", "7", "\033[18~"), F(0, "8*", "8", "\033[19~"), F(0, "9(", "9", "\033[20~"),
	F(0, "0)", "10", "\033[21~"), F(0, "-_", "11", "\033[23~"), F(0, "=+", "12", "\033[24~"),
	{ 0, 8, SEQ, "Bksp", "\177" },
	{ 1, 6, SEQ, "Tab", "\t" }, C(1, "qQ"), C(1, "wW"), C(1, "eE"), C(1, "rR"), C(1, "tT"), C(1, "yY"),
	C(1, "uU"), C(1, "iI"), C(1, "oO"), C(1, "pP"), C(1, "[{"), C(1, "]}"), { 1, 6, CHR, "\\|" },
	{ 2, 7, CTRL, "Ctrl" }, C(2, "aA"), C(2, "sS"), C(2, "dD"), C(2, "fF"), C(2, "gG"), C(2, "hH"),
	C(2, "jJ"), C(2, "kK"), C(2, "lL"), C(2, ";:"), C(2, "'\""), { 2, 9, SEQ, "Enter", "\r" },
	{ 3, 9, SHIFT, "Shift" }, C(3, "zZ"), C(3, "xX"), C(3, "cC"), C(3, "vV"), C(3, "bB"), C(3, "nN"),
	C(3, "mM"), C(3, ",<"), C(3, ".>"), C(3, "/?"), { 3, 4, SEQ, "\200", "\033[A", "PgUp", "\033[5~" },
	{ 3, 7, SEQ, "Del", "\033[3~", "Ins", "\033[2~" },
	{ 4, 7, HIDE, "Hide" }, { 4, 5, SEQ, "Esc", "\033" }, { 4, 5, FN, "Fn" }, { 4, 5, ALT, "Alt" },
	{ 4, 23, CHR, "  " }, { 4, 4, SEQ, "\177", "\033[D", "Home", "\033[1~" },
	{ 4, 4, SEQ, "\202", "\033[B", "PgDn", "\033[6~" }, { 4, 7, SEQ, "\201", "\033[C", "End", "\033[4~" },
};
#define NKEYS ((int)(sizeof keys / sizeof *keys))

static unsigned *fb;
static int fw, fh, fl, top, shown, mod[FN + 1];		// mod: 0 off, 1 for one key, 2 locked (Shift only)
static int fontw = 8, fonth = 16;
static volatile sig_atomic_t want_toggle, want_exit;

static long now(void)
{
	struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000;
}
static void rect(int x0, int y0, int x1, int y1, unsigned c)
{
	for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) fb[y * fl + x] = c;
}
static unsigned mix(unsigned a, unsigned b, int n)	// n = 15: all b
{
	unsigned r = 0;
	for (int s = 0; s < 24; s += 8) r |= (((a >> s & 255) * (15 - n) + (b >> s & 255) * n) / 15) << s;
	return r;
}
static const struct glyph *gl(int small, unsigned char c) { return (small ? font1 : font0) + (c < 32 ? 0 : c - 32); }
static int width(int small, const char *s) { int w = 0; for (; *s; s++) w += gl(small, *s)->adv; return w; }
static void text(int small, int x, int y, const char *s, unsigned bg, unsigned fg)
{
	for (; *s; s++) {
		const struct glyph *g = gl(small, *s);
		for (int j = 0, n = 0; j < (small ? FONT1_H : FONT0_H); j++) for (int i = 0; i < g->w; i++, n++) {
			int v = font_px[g->off + n / 2] >> (n & 1 ? 0 : 4) & 15;
			if (v && x + i < fw) fb[(y + j) * fl + x + i] = mix(bg, fg, v);
		}
		x += g->adv;
	}
}
static void draw(const struct key *k, int down)
{
	int y = top + k->row * ROW_H, on = k->kind >= SHIFT && k->kind <= FN ? mod[k->kind] : 0;
	unsigned bg = down ? 0x3d7bd9 : on == 2 ? 0xc07818 : on ? 0x2f5fa8 : k->kind == CHR ? 0x4a5058 : 0x343a42, fg = 0xffffff;
	char s[2] = { 0 };
	const char *t = k->label;
	int small = 1;

	rect(k->x0 + 2, y + 2, k->x1 - 2, y + ROW_H - 2, bg);
	if (mod[FN] && k->fnlabel) t = k->fnlabel;
	else if (k->kind == CHR) {
		s[0] = k->label[!!mod[SHIFT]]; t = s; small = 0;
		if (k->label[0] != ' ' && (k->label[0] < 'a' || k->label[0] > 'z')) {
			char c[2] = { k->label[!mod[SHIFT]] };
			text(1, k->x1 - 8 - width(1, c), y + 4, c, bg, 0xa0a8b0);
		}
	} else if ((unsigned char)t[0] >= 127) small = 0;
	text(small, (k->x0 + k->x1 - width(small, t)) / 2, y + (ROW_H - (small ? FONT1_H : FONT0_H)) / 2 + 1, t, bg, fg);
}
static void draw_all(void)
{
	rect(0, top - 4, fw, fh, BG);
	for (int i = 0; i < NKEYS; i++) draw(&keys[i], 0);
}
// The gaps between the keys have a known colour: if it is gone, the console has painted over the keyboard.
static int damaged(void)
{
	for (int i = 0; i < 16; i++) {
		int y = i & 1 ? fh - 1 : top - 2;
		if ((fb[y * fl + i * (fw - 1) / 15] & 0xffffff) != BG) return 1;
	}
	return 0;
}
static int tty(void) { return open("/dev/tty0", O_RDWR | O_NOCTTY | O_CLOEXEC | O_NONBLOCK); }
static int graphics(void)
{
	int d = tty(), m = KD_TEXT;
	if (d >= 0) { ioctl(d, KDGETMODE, &m); close(d); }
	return m != KD_TEXT;
}
static int console_rows(int rows)
{
	struct vt_sizes v = { .v_rows = rows, .v_cols = fw / fontw };
	int d = tty(), r = -1;
	if (d >= 0) { r = ioctl(d, VT_RESIZE, &v); if (r) perror("r104-kbd: VT_RESIZE"); close(d); }
	return r;
}
static void show(int on)
{
	if (on == shown || (on && graphics())) return;
	if (on && console_rows((top - 4) / fonth)) return;
	shown = on;
	memset(mod, 0, sizeof mod);
	if (on) draw_all();
	else if (!graphics()) { rect(0, top - 4, fw, fh, 0); console_rows(fh / fonth); }
}
static void send(const char *s, int n)
{
	int d = tty();
	if (d < 0) return;
	for (; n-- > 0; s++) if (ioctl(d, TIOCSTI, s)) { perror("r104-kbd: TIOCSTI"); break; }
	close(d);
}
static void type(const struct key *k)
{
	char b[16]; int n = 0;
	const char *q = mod[FN] && k->fnseq ? k->fnseq : k->kind == SEQ ? k->seq : 0;

	if (mod[ALT]) b[n++] = 27;
	if (q) { int l = strlen(q); memcpy(b + n, q, l); n += l; }
	else {
		char c = k->label[!!mod[SHIFT]];
		if (mod[CTRL]) {
			if (c == ' ') c = 0;
			else if (c == '/') c = 31;
			else if (c == '?') c = 127;
			else if (c >= '@' && c <= '~') c &= 31;
		}
		b[n++] = c;
	}
	send(b, n);
}
static int modifier(const struct key *k) { return k->kind >= SHIFT && k->kind <= FN; }
// Modifiers work for the next key. Shift twice stays on until it is pressed again.
static void press(const struct key *k)
{
	if (modifier(k)) {
		mod[k->kind] = k->kind == SHIFT ? (mod[SHIFT] + 1) % 3 : !mod[k->kind];
		draw_all(); return;
	}
	type(k);
}
static void used(void)		// called when a key goes up
{
	int any = mod[SHIFT] == 1 || mod[CTRL] || mod[ALT] || mod[FN];
	if (mod[SHIFT] == 1) mod[SHIFT] = 0;
	mod[CTRL] = mod[ALT] = mod[FN] = 0;
	if (any) draw_all();
}
static struct key *find(int x, int y)
{
	if (y < top || y >= top + ROWS * ROW_H) return 0;
	for (int i = 0; i < NKEYS; i++)
		if (keys[i].row == (y - top) / ROW_H && x >= keys[i].x0 && x < keys[i].x1) return &keys[i];
	return 0;
}

static struct { int id, isnew, x, y, sx, sy, dead; struct key *k; long next; } s[SLOTS];
static void touch_frame(void)
{
	for (int i = 0; i < SLOTS; i++) {
		if (s[i].id < 0) {
			struct key *k = s[i].k;
			s[i].k = 0;
			if (k && shown) { draw(k, 0); if (!modifier(k)) used(); }
			continue;
		}
		if (s[i].isnew) {
			s[i].isnew = 0; s[i].sx = s[i].x; s[i].sy = s[i].y; s[i].dead = 0; s[i].k = 0;
			if (!shown) continue;
			s[i].dead = 1;
			struct key *k = find(s[i].x, s[i].y);
			if (!k) continue;
			if (k->kind == HIDE) { show(0); continue; }
			s[i].k = k; press(k); s[i].next = now() + 450;
			if (!modifier(k)) draw(k, 1);
		} else if (!s[i].dead && !shown && s[i].sy >= fh - 45 && s[i].sy - s[i].y > 100) {
			s[i].dead = 1; show(1);
		}
	}
}
static void on_signal(int n) { if (n == SIGUSR1) want_toggle = 1; else want_exit = 1; }
static int has(int fd, int type, int code)
{
	unsigned char b[KEY_MAX / 8 + 1] = { 0 };
	return ioctl(fd, EVIOCGBIT(type, sizeof b), b) >= 0 && b[code / 8] >> code % 8 & 1;
}

int main(int c, char **v)
{
	struct fb_var_screeninfo vi; struct fb_fix_screeninfo fi;
	struct pollfd p[2] = { { -1, POLLIN }, { -1, POLLIN } };	// touchscreen, buttons
	struct input_absinfo ax, ay;
	int d, i, slot = 0, x = 0, row = -1;
	char b[32];

	if (c > 1 && !strcmp(v[1], "toggle")) {
		FILE *f = fopen(PIDFILE, "r"); int pid = 0;
		if (!f || fscanf(f, "%d", &pid) != 1 || pid < 2 || kill(pid, SIGUSR1)) { puts("r104-kbd: not running"); return 1; }
		return 0;
	}
	if ((d = open("/dev/fb0", O_RDWR | O_CLOEXEC)) < 0 || ioctl(d, FBIOGET_VSCREENINFO, &vi) || ioctl(d, FBIOGET_FSCREENINFO, &fi)) {
		perror("r104-kbd: /dev/fb0"); return 1;
	}
	fw = vi.xres; fh = vi.yres; fl = fi.line_length / 4; top = fh - ROWS * ROW_H;
	if (vi.bits_per_pixel != 32 || fw < 800 || fh < 480) { puts("r104-kbd: needs 32 bits per pixel and at least 800x480"); return 1; }
	fb = mmap(0, fi.line_length * fh, PROT_READ | PROT_WRITE, MAP_SHARED, d, 0);
	if (fb == MAP_FAILED) { perror("r104-kbd: mmap"); return 1; }
	for (i = 0; i < NKEYS; i++) {
		if (keys[i].row != row) { row = keys[i].row; x = 0; }
		keys[i].x0 = x * fw / UNITS; x += keys[i].w; keys[i].x1 = x * fw / UNITS;
	}
	if ((d = tty()) >= 0) {
		struct console_font_op o = { .op = KD_FONT_OP_GET, .width = 32, .height = 32, .charcount = 512 };
		if (!ioctl(d, KDFONTOP, &o) && o.width && o.height) { fontw = o.width; fonth = o.height; }
		close(d);
	}
	for (int t = 0; t < 20 && p[0].fd < 0; t++) {
		if (t) sleep(1);
		for (i = 0; i < 16; i++) {
			snprintf(b, sizeof b, "/dev/input/event%d", i);
			if ((d = open(b, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0) continue;
			if (p[0].fd < 0 && has(d, EV_ABS, ABS_MT_POSITION_X) && has(d, EV_ABS, ABS_MT_SLOT)) p[0].fd = d;
			else if (p[1].fd < 0 && has(d, EV_KEY, TOGGLE_KEY)) p[1].fd = d;
			else close(d);
		}
	}
	if (p[0].fd < 0) { puts("r104-kbd: no touchscreen"); return 1; }
	if (ioctl(p[0].fd, EVIOCGABS(ABS_MT_POSITION_X), &ax) || ioctl(p[0].fd, EVIOCGABS(ABS_MT_POSITION_Y), &ay) ||
	    ax.maximum < 1 || ay.maximum < 1) { puts("r104-kbd: bad touchscreen range"); return 1; }
	if (p[1].fd < 0) puts("r104-kbd: no Volume Up button, use the swipe");
	if ((d = open(PIDFILE, O_RDWR | O_CREAT | O_CLOEXEC, 0644)) < 0 || flock(d, LOCK_EX | LOCK_NB)) { puts("r104-kbd: already running"); return 1; }
	if (c > 1 && !strcmp(v[1], "-d") && daemon(0, 0)) return 1;
	i = snprintf(b, sizeof b, "%d\n", getpid());
	if (ftruncate(d, 0) || write(d, b, i) != i) return 1;
	struct sigaction sa = { .sa_handler = on_signal };
	sigaction(SIGUSR1, &sa, 0); sigaction(SIGTERM, &sa, 0); sigaction(SIGINT, &sa, 0); sigaction(SIGHUP, &sa, 0);
	for (i = 0; i < SLOTS; i++) s[i].id = -1;

	while (!want_exit) {
		struct input_event e[64];
		int wait = shown ? 500 : -1, r;
		for (i = 0; i < SLOTS; i++) if (s[i].k && !modifier(s[i].k)) {
			long w = s[i].next - now();
			if (w < 0) w = 0;
			if (w < wait) wait = w;
		}
		r = poll(p, 2, wait);
		if (want_toggle) { want_toggle = 0; show(!shown); }
		if (r < 0) { if (errno == EINTR) continue; break; }
		for (i = 0; i < 2; i++) if (p[i].revents & (POLLERR | POLLHUP | POLLNVAL)) { if (!i) want_exit = 1; p[i].fd = -1; }
		if (p[1].revents & POLLIN && (r = read(p[1].fd, e, sizeof e)) > 0)
			for (i = 0; i < r / (int)sizeof *e; i++)
				if (e[i].type == EV_KEY && e[i].code == TOGGLE_KEY && e[i].value == 1) show(!shown);
		if (p[0].revents & POLLIN && (r = read(p[0].fd, e, sizeof e)) > 0)
			for (i = 0; i < r / (int)sizeof *e; i++) {
				int val = e[i].value;
				if (e[i].type == EV_SYN && e[i].code == SYN_DROPPED) for (int j = 0; j < SLOTS; j++) s[j].id = -1;
				if (e[i].type == EV_SYN && e[i].code == SYN_REPORT) touch_frame();
				if (e[i].type == EV_ABS && e[i].code == ABS_MT_SLOT) slot = val;
				if (e[i].type != EV_ABS || slot < 0 || slot >= SLOTS) continue;
				if (e[i].code == ABS_MT_TRACKING_ID) { if (val >= 0) s[slot].isnew = 1; s[slot].id = val; }
				if (e[i].code == ABS_MT_POSITION_X) s[slot].x = val * (fw - 1) / ax.maximum;
				if (e[i].code == ABS_MT_POSITION_Y) s[slot].y = val * (fh - 1) / ay.maximum;
			}
		if (!shown) continue;
		for (i = 0; i < SLOTS; i++) if (s[i].k && !modifier(s[i].k) && now() >= s[i].next) { type(s[i].k); s[i].next = now() + 60; }
		if (!graphics() && damaged()) draw_all();
	}
	show(0); unlink(PIDFILE);
	return 0;
}
