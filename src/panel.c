// The front panel and the touchscreen, from inside the MPC app.
//
// The MPC owns the panel's rawmidi device (/dev/snd/midiC0D0) exclusively, so no other process
// can see or send panel MIDI. Speakeasy wraps the libc calls the app uses on it:
//
//   open*/close   remember which fds are the panel (by path) and the touchscreen (by its axes)
//   read/write    see panel traffic (button notes in, LED updates out); hand the app injected bytes
//   ppoll/poll    wake the app's MIDI thread when there is something to inject
//   epoll_ctl     add an eventfd to libinput's set under the touchscreen, for injected touches
//
// These only wrap libc symbols, never addresses inside the MPC binary. What a firmware update can
// change is the panel's note map, so injecting is gated (st.inject_ok, set in start()).
#include "speakeasy.h"

struct state st = {.panel_in = -1, .last_knob = -1};
static u8 role[MAXFD];
static int role_of(int fd) { return fd >= 0 && fd < MAXFD ? role[fd] : ROLE_NONE; }

// ----------------------------------------------------------- what the panel says ---

#define CC_BANK1 0x5a // bank 1-4 LEDs (out): non-zero is the active bank
#define NOTE_QLINK 0x00
#define NOTE_KNOB_TOUCH 0x54

static void on_led(int cc, int value) {
	if (cc >= CC_BANK1 && cc < CC_BANK1 + 4 && value) {
		int b = cc - CC_BANK1 + 1;
		if (__atomic_exchange_n(&st.bank, b, __ATOMIC_ACQ_REL) != b) {
			__atomic_add_fetch(&st.changes, 1, __ATOMIC_RELEASE);
			event("bank", "{\"bank\":%d}", b);
		}
	}
	event("led", "{\"cc\":%d,\"value\":%d}", cc, value);
}

static void on_note(int note, int vel) {
	const char *name = button_name(note);
	if (name) event("button", "{\"note\":%d,\"name\":\"%s\",\"on\":%s}", note, name, vel ? "true" : "false");
	else event("button", "{\"note\":%d,\"on\":%s}", note, vel ? "true" : "false");
	if (note == NOTE_QLINK) {
		int on = vel != 0;
		if (!on && st.qlink_held) st.qlink_released_at = now_ms();
		st.qlink_held = on;
	} else if (vel && note >= NOTE_KNOB_TOUCH && note < NOTE_KNOB_TOUCH + 4) {
		st.last_knob = note - NOTE_KNOB_TOUCH, st.last_knob_bank = st.bank;
		__atomic_add_fetch(&st.knob_touches, 1, __ATOMIC_RELEASE);
		__atomic_add_fetch(&st.changes, 1, __ATOMIC_RELEASE);
		event("knob", "{\"bank\":%d,\"knob\":%d,\"touches\":%u}", st.bank, st.last_knob + 1, st.knob_touches);
	}
}
static void on_cc_in(int cc, int value) { event("cc", "{\"cc\":%d,\"value\":%d}", cc, value); }

// Touches the app reads (real and injected): a tap on a Q-Link overlay tile while the Q-Link
// button is held picks the mode. On builds with a direct route the mode comes from MPC instead.
static int touch_x, touch_y, touch_down, tapped_in_hold;
static void watch_touch(const u8 *b, ssize n) {
	for (ssize i = 0; i + 24 <= n; i += 24) {
		unsigned short type = b[i + 16] | b[i + 17] << 8, code = b[i + 18] | b[i + 19] << 8;
		int v = (int)(b[i + 20] | b[i + 21] << 8 | b[i + 22] << 16 | (unsigned)b[i + 23] << 24);
		if (type == 3 && (code == 0x35 || code == 0)) touch_x = v;
		else if (type == 3 && (code == 0x36 || code == 1)) touch_y = v;
		else if (type == 1 && code == 0x14a) {
			touch_down = v;
			event("touch", "{\"x\":%d,\"y\":%d,\"down\":%s}", touch_x, touch_y, v ? "true" : "false");
			if (v && !st.qlink_held) tapped_in_hold = 0;
		} else if (type == 0 && touch_down == 1) {
			touch_down = 2;
			if (st.qlink_held && !tapped_in_hold && !st.mode_exact) {
				tapped_in_hold = 1;
				int m = tile_at(touch_x, touch_y);
				if (m && __atomic_exchange_n(&st.mode, m, __ATOMIC_ACQ_REL) != m) {
					__atomic_add_fetch(&st.changes, 1, __ATOMIC_RELEASE);
					event("mode", "{\"mode\":%d,\"name\":\"%s\",\"exact\":false}", m, MODE_NAMES[m]);
				}
			}
		}
	}
}

// ------------------------------------------------------------- the injection queues ---

static u8 q[512];
static unsigned qh, qt; // head (read), tail (write), modulo sizeof q
static int qlock;
static int wake_fd = -1; // readable while q has bytes

static void lock(void) {
	while (__atomic_exchange_n(&qlock, 1, __ATOMIC_ACQUIRE))
		;
}
static void unlock(void) { __atomic_store_n(&qlock, 0, __ATOMIC_RELEASE); }
static int q_has(void) { return __atomic_load_n(&qh, __ATOMIC_ACQUIRE) != __atomic_load_n(&qt, __ATOMIC_ACQUIRE); }

int inject(const u8 *b, int n) {
	if (!st.inject_ok || wake_fd < 0 || st.panel_in < 0 || n <= 0) return 0;
	lock();
	unsigned used = (qt - qh) % sizeof q;
	if (used + n >= sizeof q) {
		unlock();
		return 0;
	}
	for (int i = 0; i < n; i++) q[(qt + i) % sizeof q] = b[i];
	__atomic_store_n(&qt, (qt + n) % sizeof q, __ATOMIC_RELEASE);
	unsigned long one = 1;
	r_write(wake_fd, &one, 8);
	unlock();
	st.injected += n;
	return 1;
}

// One whole MIDI message per read: the real panel delivers one per read, and the app handles
// only the first message of a read.
static usize q_msg_len(void) {
	usize avail = (qt - qh) % sizeof q;
	if (q[qh] == 0xf0) {
		for (usize i = 1; i < avail; i++)
			if (q[(qh + i) % sizeof q] == 0xf7) return i + 1;
		return avail;
	}
	usize len = (usize)midi_msg_len(q[qh]);
	return len < avail ? len : avail;
}

static ssize q_read(u8 *buf, usize cap) {
	lock();
	usize n = 0, len = qh != qt ? q_msg_len() : 0;
	while (qh != qt && n < cap && n < len) {
		buf[n++] = q[qh];
		qh = (qh + 1) % sizeof q;
	}
	if (qh == qt) {
		unsigned long v;
		r_read(wake_fd, &v, 8); // nonblocking: reset the eventfd
	}
	unlock();
	st.delivered += n;
	return (ssize)n;
}

// Touches: whole input_events, read by libinput from the touchscreen's fd.
static u8 tq[24 * 32];
static unsigned tqh, tqt;
static int touch_fd = -1, touch_wake = -1, touch_ep = -1;
static int tq_has(void) { return __atomic_load_n(&tqh, __ATOMIC_ACQUIRE) != __atomic_load_n(&tqt, __ATOMIC_ACQUIRE); }
int touch_ready(void) { return touch_ep >= 0 && touch_wake >= 0; }

static void put_event(u8 *e, unsigned short type, unsigned short code, int value) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	long sec = t.sec, usec = t.nsec / 1000;
	for (int i = 0; i < 8; i++) e[i] = (u8)(sec >> (8 * i)), e[8 + i] = (u8)(usec >> (8 * i));
	e[16] = (u8)type, e[17] = (u8)(type >> 8), e[18] = (u8)code, e[19] = (u8)(code >> 8);
	for (int i = 0; i < 4; i++) e[20 + i] = (u8)((unsigned)value >> (8 * i));
}

int inject_touch(const int (*ev)[3], int count) {
	if (!st.inject_ok || !touch_ready()) return 0;
	lock();
	unsigned used = (tqt - tqh) % sizeof tq;
	if (used + count * 24 >= sizeof tq) {
		unlock();
		return 0;
	}
	for (int k = 0; k < count; k++) {
		u8 e[24];
		put_event(e, (unsigned short)ev[k][0], (unsigned short)ev[k][1], ev[k][2]);
		for (int i = 0; i < 24; i++) tq[(tqt + k * 24 + i) % sizeof tq] = e[i];
	}
	__atomic_store_n(&tqt, (tqt + count * 24) % sizeof tq, __ATOMIC_RELEASE);
	unsigned long one = 1;
	r_write(touch_wake, &one, 8);
	unlock();
	return 1;
}

static ssize tq_read(u8 *buf, usize cap) {
	lock();
	usize n = 0;
	while (tqh != tqt && n + 24 <= cap) {
		for (int i = 0; i < 24; i++) buf[n + i] = tq[(tqh + i) % sizeof tq];
		tqh = (tqh + 24) % sizeof tq;
		n += 24;
	}
	if (tqh == tqt) {
		unsigned long v;
		r_read(touch_wake, &v, 8);
	}
	unlock();
	return (ssize)n;
}

// A touch at (x, y) in raw touchscreen units, as the Live III's ILI210x reports it.
static int tap_seq;
int tap(int x, int y, int down) {
	if (down) {
		int ev[][3] = {{3, 0x39, 5000 + (tap_seq++ & 0xfff)}, {3, 0x35, x}, {3, 0x36, y}, {1, 0x14a, 1},
		               {3, 0, x},   {3, 1, y},  {0, 0, 0}};
		return inject_touch(ev, 7);
	}
	int ev[][3] = {{3, 0x39, -1}, {1, 0x14a, 0}, {0, 0, 0}};
	return inject_touch(ev, 3);
}

// ------------------------------------------------------------------- the wrappers ---

static int in_mpc;  // set by the constructor when this process is the MPC app
static int started; // the gate and the server, once MPC is running
static void start(void);
static void ensure_started(void) {
	if (in_mpc && !__atomic_load_n(&started, __ATOMIC_ACQUIRE)) start();
}

#define EVIOCGBIT_ABS8 ((2ul << 30) | (8ul << 16) | ('E' << 8) | (0x20 + 3)) // which absolute axes

static void untouch(void) {
	if (touch_ep >= 0 && touch_wake >= 0) r_epoll_ctl(touch_ep, EPOLL_CTL_DEL, touch_wake, 0);
	touch_ep = -1;
	touch_fd = -1;
	st.touch_registered = 0;
}

EXPORT int epoll_ctl(int ep, int op, int fd, struct epoll_event *ev) {
	resolve();
	int r = r_epoll_ctl(ep, op, fd, ev);
	if (r || fd < 0 || fd != touch_fd) return r;
	if (op == EPOLL_CTL_DEL) {
		int keep = touch_fd;
		untouch();
		touch_fd = keep;
	} else if (op == EPOLL_CTL_ADD && ev && touch_wake >= 0) {
		struct epoll_event ours = {EPOLLIN, ev->data};
		if (r_epoll_ctl(ep, EPOLL_CTL_ADD, touch_wake, &ours) == 0) {
			touch_ep = ep;
			st.touch_registered = 1;
			say("touchscreen registered");
		}
	}
	return r;
}

static const char *panel_prefix(void) {
#ifdef SPEAKEASY_TEST_HOOKS
	const char *p = getenv("SPEAKEASY_PANEL");
	if (p && *p) return p;
#endif
	return "/dev/snd/midiC";
}

static void note_open(int fd, const char *path, int flags) {
	if (fd < 0 || fd >= MAXFD || !path || !in_mpc) return;
	if (prefix(path, "/dev/input/event")) {
		role[fd] = ROLE_TOUCH; // the touchscreen is the one with multitouch X
		unsigned long abs = 0;
		if (ioctl(fd, EVIOCGBIT_ABS8, &abs) >= 0 && (abs >> 0x35 & 1)) {
			if (touch_wake < 0) touch_wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
			touch_fd = fd;
		}
		return;
	}
	if (!prefix(path, panel_prefix())) return;
	int acc = flags & 3;
	role[fd] = acc == O_WRONLY ? ROLE_OUT : acc == O_RDWR ? ROLE_INOUT : ROLE_IN;
	if (role[fd] != ROLE_OUT && st.panel_in < 0) st.panel_in = fd;
	say("panel fd %d %s (%s)", fd, path, role[fd] == ROLE_OUT ? "out" : "in");
	ensure_started();
}

// The mode argument is only passed with O_CREAT or O_TMPFILE (__O_TMPFILE is 020000000).
static int mode_of(int flags, va_list ap) { return flags & (O_CREAT | 020000000) ? va_arg(ap, int) : 0; }

#define OPEN_WRAPPER(name, real, ...)                                                              \
	{                                                                                              \
		resolve();                                                                                 \
		va_list ap;                                                                                \
		va_start(ap, f);                                                                           \
		int m = mode_of(f, ap);                                                                    \
		va_end(ap);                                                                                \
		int fd = real(__VA_ARGS__, f, m);                                                          \
		note_open(fd, p, f);                                                                       \
		return fd;                                                                                 \
	}
EXPORT int open(const char *p, int f, ...) OPEN_WRAPPER(open, r_open, p)
EXPORT int open64(const char *p, int f, ...) OPEN_WRAPPER(open64, r_open64, p)
EXPORT int openat(int d, const char *p, int f, ...) OPEN_WRAPPER(openat, r_openat, d, p)
EXPORT int openat64(int d, const char *p, int f, ...) OPEN_WRAPPER(openat64, r_openat64, d, p)
// Fortified callers (_FORTIFY_SOURCE) use these.
EXPORT int __open_2(const char *p, int f) { return open(p, f); }
EXPORT int __open64_2(const char *p, int f) { return open64(p, f); }

EXPORT int close(int fd) {
	resolve();
	if (fd >= 0 && fd < MAXFD && role[fd]) {
		role[fd] = ROLE_NONE;
		if (fd == st.panel_in) st.panel_in = -1;
		if (fd == touch_fd) untouch();
	}
	return r_close(fd);
}

EXPORT ssize read(int fd, void *buf, usize n) {
	resolve();
	if (fd < 0 || (fd != st.panel_in && fd != touch_fd)) return r_read(fd, buf, n);
	if (fd == touch_fd) {
		ssize r = tq_has() ? tq_read(buf, n) : r_read(fd, buf, n);
		if (r > 0) watch_touch(buf, r);
		return r;
	}
	ssize r = q_has() ? q_read(buf, n) : r_read(fd, buf, n);
	if (r > 0) {
		st.reads++;
		scan_in(buf, r, on_note, on_cc_in);
	}
	return r;
}

EXPORT ssize write(int fd, const void *buf, usize n) {
	resolve();
	ssize r = r_write(fd, buf, n);
	if (r > 0 && (role_of(fd) == ROLE_OUT || role_of(fd) == ROLE_INOUT)) {
		st.writes++;
		scan_out(buf, r, on_led);
	}
	return r;
}

static int panel_index(struct pollfd *fds, nfds_t n) {
	if (st.panel_in < 0 || !st.inject_ok) return -1;
	for (nfds_t i = 0; i < n; i++)
		if (fds[i].fd == st.panel_in && (fds[i].events & POLLIN)) return (int)i;
	return -1;
}

// Poll the caller's fds plus our eventfd. When it fires, report the panel fd readable, so the
// app reads it and gets the queued bytes from read() above. On MPC's main thread the main-thread
// eventfd is in the set too (main_fd), so a request is served when that thread is the one waiting.
#define MAXPOLL 32
static int hooked_poll(struct pollfd *fds, nfds_t n, int idx, const struct timespec *ts, const void *ss, int ms) {
	int mfd = main_fd();
	for (;;) {
		if (q_has()) {
			for (nfds_t i = 0; i < n; i++) fds[i].revents = 0;
			fds[idx].revents = POLLIN;
			return 1;
		}
		struct pollfd l[MAXPOLL + 2];
		for (nfds_t i = 0; i < n; i++) l[i] = fds[i];
		l[n].fd = wake_fd, l[n].events = POLLIN, l[n].revents = 0;
		nfds_t extra = 1;
		if (mfd >= 0) l[n + 1].fd = mfd, l[n + 1].events = POLLIN, l[n + 1].revents = 0, extra = 2;
		int r = ts || ss || ms == -2 ? r_ppoll(l, n + extra, ts, ss) : r_poll(l, n + extra, ms);
		for (nfds_t i = 0; i < n; i++) fds[i].revents = l[i].revents;
		if (r > 0 && extra == 2 && (l[n + 1].revents & POLLIN)) {
			main_fired();
			r--;
			if (r == 0) continue;
		}
		if (r <= 0 || !(l[n].revents & POLLIN)) return r;
		r--;
		if (q_has()) {
			if (!fds[idx].revents) r++;
			fds[idx].revents |= POLLIN;
		}
		if (r > 0) return r;
	}
}

EXPORT int ppoll(struct pollfd *fds, nfds_t n, const struct timespec *ts, const void *ss) {
	resolve();
	ensure_started();
	int idx = n <= MAXPOLL ? panel_index(fds, n) : -1;
	if (idx < 0) return r_ppoll(fds, n, ts, ss);
	return hooked_poll(fds, n, idx, ts, ss, -2);
}

EXPORT int poll(struct pollfd *fds, nfds_t n, int ms) {
	resolve();
	ensure_started();
	int idx = n <= MAXPOLL ? panel_index(fds, n) : -1;
	if (idx >= 0) return hooked_poll(fds, n, idx, 0, 0, ms < 0 ? -1 : ms); // the panel first
	if (ms != 0) {
		int r = main_poll(fds, n, ms);
		if (r != -2) return r;
	}
	return r_poll(fds, n, ms);
}

EXPORT int __poll_chk(struct pollfd *fds, nfds_t n, int ms, usize len) {
	(void)len;
	return poll(fds, n, ms);
}
EXPORT int __ppoll_chk(struct pollfd *fds, nfds_t n, const struct timespec *ts, const void *ss, usize len) {
	(void)len;
	return ppoll(fds, n, ts, ss);
}
EXPORT ssize __read_chk(int fd, void *buf, usize n, usize len) {
	(void)len;
	return read(fd, buf, n);
}

// ------------------------------------------------------------- starting up ---

char addin_dir[256];
static const char *const DEVICES[] = {"ACVG"}; // the MPC Live III: the panel map and tiles above

static void start(void) {
	if (__atomic_exchange_n(&started, 1, __ATOMIC_ACQ_REL)) return;
	static char conf[2048];
	char path[300];
	snprintf(path, sizeof path, "%s/speakeasy.conf", addin_dir);
	if (read_file(path, conf, sizeof conf) < 0) conf[0] = 0;
	st.control = conf_int(conf, "control", 1);
	st.untested = conf_int(conf, "untested_firmware", 0);
	st.dev = conf_int(conf, "dev", 0);
	int dev_ok = 0;
	for (usize i = 0; i < sizeof DEVICES / sizeof *DEVICES; i++) dev_ok |= same(st.device, DEVICES[i]);
	st.tested = profile && dev_ok;
	wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
	st.inject_ok = st.control && (st.tested || st.untested) && wake_fd >= 0;
	say("v%s, MPC OS build %s, device %s: %s; injection %s", VERSION, st.fw, st.device,
	    st.tested ? "tested" : "not tested", st.inject_ok ? "on" : "off");
	server_start();
}

typedef struct {
	const char *fname;
	void *fbase;
	const char *sname;
	void *saddr;
} dl_info;
extern int dladdr(const void *, dl_info *);

static int is_mpc(void) {
	char exe[256];
	ssize n = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (n <= 0) return 0;
	exe[n] = 0;
#ifdef SPEAKEASY_TEST_HOOKS
	const char *want = getenv("SPEAKEASY_EXE");
	if (want && *want) return same(exe, want);
#endif
	return n >= 4 && same(exe + n - 4, "/MPC"); // not a helper the app starts (a shell)
}

__attribute__((constructor)) static void on_load(void) {
	resolve();
	if (!is_mpc()) return;
	dl_info info;
	if (dladdr((void *)on_load, &info) && info.fname) {
		int i = 0, last = -1;
		for (; info.fname[i] && i < (int)sizeof addin_dir - 1; i++) {
			addin_dir[i] = info.fname[i];
			if (info.fname[i] == '/') last = i;
		}
		addin_dir[last > 0 ? last : 0] = 0;
	}
	first_line("/etc/version", st.fw, sizeof st.fw);
	first_line("/proc/device-tree/inmusic,product-code", st.device, sizeof st.device);
	main_init();
	profiles_select(); // patches this build's functions, before MPC starts any thread
	in_mpc = 1;
}
