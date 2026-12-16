// The local socket clients talk to (docs/PROTOCOL.md): one command per line, one reply per line,
// and events for the topics a connection subscribes to.
//
// The hooks run on MPC's own threads and must never wait on a client, so event() only appends to
// a ring; this thread sends it out.
#include "speakeasy.h"

#define SOCKET_PATH "/run/speakeasy.sock"
#define MAXCLIENTS 16
#define LINE 512

static const char *const TOPICS[] = {"bank", "mode", "learn", "step_seq", "knob", "button", "cc", "led", "touch"};
#define NTOPICS (int)(sizeof TOPICS / sizeof *TOPICS)
static int topic_of(const char *t) {
	for (int i = 0; i < NTOPICS; i++)
		if (same(t, TOPICS[i])) return i;
	return -1;
}

static struct client {
	int fd;
	unsigned topics; // bit per TOPICS entry
	char in[LINE];
	int n, skipping; // skipping: the rest of a line too long to keep, up to its newline
} clients[MAXCLIENTS];
static volatile unsigned wanted; // any client's topics: event() skips the rest

// ---------------------------------------------------------------- the event ring ---

#define RING 64
#define EVLEN 200
static char ring[RING][EVLEN];
static unsigned rh, rt; // head (send), tail (append)
static int rlock;
static long dropped;

void event(const char *topic, const char *fmt, ...) {
	int t = topic_of(topic);
	if (t < 0 || !(__atomic_load_n(&wanted, __ATOMIC_ACQUIRE) & (1u << t))) return;
	char b[EVLEN];
	int n = snprintf(b, sizeof b, "event %s ", topic);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(b + n, sizeof b - n, fmt, ap);
	va_end(ap);
	while (__atomic_exchange_n(&rlock, 1, __ATOMIC_ACQUIRE))
		;
	if ((rt + 1) % RING == rh) dropped++;
	else {
		for (int i = 0; i < EVLEN; i++)
			if (!(ring[rt][i] = b[i])) break;
		rt = (rt + 1) % RING;
	}
	__atomic_store_n(&rlock, 0, __ATOMIC_RELEASE);
}

static void send_line(struct client *c, const char *s) {
	if (c->fd < 0) return;
	char b[1200];
	int n = 0;
	while (s[n] && n < (int)sizeof b - 1) b[n] = s[n], n++;
	b[n++] = '\n';
	if (send(c->fd, b, (usize)n, MSG_NOSIGNAL | MSG_DONTWAIT) != n) { // gone, or not reading
		r_close(c->fd);
		c->fd = -1;
	}
}

static void recompute_wanted(void) {
	unsigned w = 0;
	for (int i = 0; i < MAXCLIENTS; i++)
		if (clients[i].fd >= 0) w |= clients[i].topics;
	__atomic_store_n(&wanted, w, __ATOMIC_RELEASE);
}

static void drain(void) {
	for (;;) {
		char b[EVLEN];
		while (__atomic_exchange_n(&rlock, 1, __ATOMIC_ACQUIRE))
			;
		int have = rh != rt;
		if (have) {
			for (int i = 0; i < EVLEN; i++) b[i] = ring[rh][i];
			rh = (rh + 1) % RING;
		}
		__atomic_store_n(&rlock, 0, __ATOMIC_RELEASE);
		if (!have) break;
		char topic[16];
		int i = 0;
		for (const char *p = b + 6; *p && *p != ' ' && i < 15; p++) topic[i++] = *p;
		topic[i] = 0;
		int t = topic_of(topic);
		for (int k = 0; k < MAXCLIENTS; k++)
			if (clients[k].fd >= 0 && t >= 0 && (clients[k].topics & (1u << t))) send_line(&clients[k], b);
	}
	recompute_wanted();
}

// Learn has no single setter to hook for every box; it's compared here instead.
static void watch_learn(void) {
	static int last = -9;
	int sig = learn_on() + 3 * learn_add() + 9 * learn_range() + 27 * learn_behaviour();
	if (sig == last) return;
	int first = last == -9;
	last = sig;
	if (first || learn_on() < 0) return;
	static const char *const BEH[] = {"none", "toggle", "trigger"};
	int beh = learn_behaviour();
	event("learn", "{\"on\":%s,\"add\":%s,\"range\":%s,\"behaviour\":\"%s\"}", learn_on() ? "true" : "false",
	      learn_add() ? "true" : "false", learn_range() ? "true" : "false", beh >= 0 ? BEH[beh] : "unknown");
}

// ---------------------------------------------------------------- the connection ---

static void on_line(struct client *c, char *line) {
	char out[1200];
	int len = (int)slen(line);
	while (len && (line[len - 1] == '\r' || line[len - 1] == ' ')) line[--len] = 0;
	if (!len) return;
	if (prefix(line, "subscribe ")) {
		unsigned t = 0;
		const char *p = line + 10;
		while (*p) {
			char w[16];
			int i = 0;
			while (*p == ' ') p++;
			while (*p && *p != ' ' && i < 15) w[i++] = *p++;
			w[i] = 0;
			if (!i) break;
			if (same(w, "all")) t = (1u << NTOPICS) - 1;
			else if (topic_of(w) >= 0) t |= 1u << topic_of(w);
			else {
				snprintf(out, sizeof out, "err subscribe: unknown topic '%s'", w);
				send_line(c, out);
				return;
			}
		}
		c->topics |= t;
		recompute_wanted();
		int n = snprintf(out, sizeof out, "ok {\"topics\":[");
		for (int i = 0, first = 1; i < NTOPICS; i++)
			if (c->topics & (1u << i)) n += snprintf(out + n, sizeof out - n, "%s\"%s\"", first ? "" : ",", TOPICS[i]), first = 0;
		snprintf(out + n, sizeof out - n, "]}");
		send_line(c, out);
		return;
	}
	if (same(line, "unsubscribe")) {
		c->topics = 0;
		recompute_wanted();
		send_line(c, "ok");
		return;
	}
	command(line, out, sizeof out);
	send_line(c, out);
}

static void on_readable(struct client *c) {
	ssize r = recv(c->fd, c->in + c->n, (usize)(LINE - 1 - c->n), MSG_DONTWAIT);
	if (r <= 0) {
		r_close(c->fd);
		c->fd = -1;
		c->topics = 0;
		recompute_wanted();
		return;
	}
	c->n += (int)r;
	for (;;) {
		int nl = -1;
		for (int i = 0; i < c->n; i++)
			if (c->in[i] == '\n') {
				nl = i;
				break;
			}
		if (nl < 0) {
			if (c->n >= LINE - 1) { // a line longer than any command: drop it, to its newline
				if (!c->skipping) send_line(c, "err line too long");
				c->skipping = 1;
				c->n = 0;
			}
			return;
		}
		c->in[nl] = 0;
		if (c->skipping) c->skipping = 0;
		else on_line(c, c->in);
		if (c->fd < 0) return;
		int rest = c->n - nl - 1;
		for (int i = 0; i < rest; i++) c->in[i] = c->in[nl + 1 + i];
		c->n = rest;
	}
}

static const char *socket_path(void) {
#ifdef SPEAKEASY_TEST_HOOKS
	const char *p = getenv("SPEAKEASY_SOCKET");
	if (p && *p) return p;
#endif
	return SOCKET_PATH;
}

static void *serve(void *arg) {
	(void)arg;
	for (int i = 0; i < MAXCLIENTS; i++) clients[i].fd = -1;
	int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
	struct sockaddr_un a = {AF_UNIX, {0}};
	const char *path = socket_path();
	for (int i = 0; path[i] && i < (int)sizeof a.path - 1; i++) a.path[i] = path[i];
	unlink(path);
	if (ls < 0 || bind(ls, &a, sizeof a) != 0 || listen(ls, 8) != 0) {
		say("couldn't listen on %s", path);
		return 0;
	}
	chmod(path, 0660);
	say("listening on %s", path);
	for (;;) {
		struct pollfd p[MAXCLIENTS + 1];
		int map[MAXCLIENTS + 1], n = 0;
		p[n].fd = ls, p[n].events = POLLIN, p[n].revents = 0, map[n++] = -1;
		for (int i = 0; i < MAXCLIENTS; i++)
			if (clients[i].fd >= 0) p[n].fd = clients[i].fd, p[n].events = POLLIN, p[n].revents = 0, map[n++] = i;
		r_poll(p, (nfds_t)n, 20);
		for (int i = 0; i < n; i++) {
			if (!p[i].revents) continue;
			if (map[i] < 0) {
				int fd = accept4(ls, 0, 0, SOCK_CLOEXEC | SOCK_NONBLOCK);
				if (fd < 0) continue;
				int k = 0;
				while (k < MAXCLIENTS && clients[k].fd >= 0) k++;
				if (k == MAXCLIENTS) {
					r_close(fd);
					continue;
				}
				clients[k].fd = fd, clients[k].topics = 0, clients[k].n = 0, clients[k].skipping = 0;
			} else on_readable(&clients[map[i]]);
		}
		actions_tick();
		watch_learn();
		drain();
	}
	return 0;
}

void server_start(void) {
	unsigned long th;
	if (pthread_create(&th, 0, serve, 0) == 0) pthread_detach(th);
}
