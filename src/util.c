// Small helpers: strings, time, files, the log.
#include "speakeasy.h"

open_fn r_open, r_open64;
openat_fn r_openat, r_openat64;
close_fn r_close;
read_fn r_read;
write_fn r_write;
ppoll_fn r_ppoll;
poll_fn r_poll;
epctl_fn r_epoll_ctl;

void resolve(void) {
	if (__atomic_load_n(&r_read, __ATOMIC_ACQUIRE)) return;
	r_open = (open_fn)dlsym(RTLD_NEXT, "open");
	r_open64 = (open_fn)dlsym(RTLD_NEXT, "open64");
	r_openat = (openat_fn)dlsym(RTLD_NEXT, "openat");
	r_openat64 = (openat_fn)dlsym(RTLD_NEXT, "openat64");
	r_close = (close_fn)dlsym(RTLD_NEXT, "close");
	r_write = (write_fn)dlsym(RTLD_NEXT, "write");
	r_ppoll = (ppoll_fn)dlsym(RTLD_NEXT, "ppoll");
	r_poll = (poll_fn)dlsym(RTLD_NEXT, "poll");
	r_epoll_ctl = (epctl_fn)dlsym(RTLD_NEXT, "epoll_ctl");
	if (!r_open64) r_open64 = r_open;
	if (!r_openat64) r_openat64 = r_openat;
	__atomic_store_n(&r_read, (read_fn)dlsym(RTLD_NEXT, "read"), __ATOMIC_RELEASE);
}

long now_ms(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.sec * 1000 + t.nsec / 1000000;
}
void sleep_ms(int ms) { r_poll(0, 0, ms); }

void say(const char *fmt, ...) {
	char b[320];
	int n = snprintf(b, sizeof b, "speakeasy: ");
	va_list ap;
	va_start(ap, fmt);
	n += vsnprintf(b + n, sizeof b - n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof b - 2) n = sizeof b - 2;
	b[n++] = '\n';
	r_write(2, b, (usize)n);
}

const char *sys_path(const char *path) {
#ifdef SPEAKEASY_TEST_HOOKS
	static char buf[4][300];
	static int k;
	const char *root = getenv("SPEAKEASY_ROOT");
	if (root && *root && (prefix(path, "/etc/") || prefix(path, "/proc/"))) {
		char *b = buf[k++ & 3];
		snprintf(b, 300, "%s%s", root, path);
		return b;
	}
#endif
	return path;
}

int read_file(const char *path, char *buf, int cap) {
	int fd = r_open(sys_path(path), O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	int n = 0;
	for (;;) {
		ssize r = r_read(fd, buf + n, cap - 1 - n);
		if (r <= 0) break;
		n += (int)r;
	}
	r_close(fd);
	buf[n] = 0;
	return n;
}

void first_line(const char *path, char *out, int cap) {
	char b[96];
	out[0] = 0;
	if (read_file(path, b, sizeof b) <= 0) return;
	int i = 0;
	while (b[i] && b[i] != '\n' && i < cap - 1) out[i] = b[i], i++;
	out[i] = 0;
}

// "key=value" from a conf file, or def. Comments (#) and blanks are skipped.
int conf_int(const char *conf, const char *key, int def) {
	for (const char *l = conf; *l;) {
		while (*l == ' ' || *l == '\t') l++;
		if (prefix(l, key) && l[slen(key)] == '=') {
			int v;
			if (parse_int(l + slen(key) + 1, &v)) return v;
		}
		while (*l && *l != '\n') l++;
		if (*l) l++;
	}
	return def;
}
