// Speakeasy: a shared runtime for MPC add-ins, loaded into the MPC app with LD_PRELOAD.
//
// No headers but the compiler's own: it is cross-compiled without a Linux sysroot. Constants and
// layouts below are Linux (asm-generic, as aarch64 has them); the few that differ on x86-64,
// where the integration tests run, are marked.

#ifndef SPEAKEASY_H
#define SPEAKEASY_H

#include <stdarg.h>

#ifndef VERSION
#define VERSION "dev" // the build passes the VERSION file's
#endif

// Built with -fvisibility=hidden: only the libc calls Speakeasy wraps are exported. Anything else
// exported from a preloaded library would stand in for a same-named symbol of MPC's.
#define EXPORT __attribute__((visibility("default")))

typedef unsigned char u8;
typedef unsigned long usize;
typedef long ssize;
typedef unsigned long nfds_t;

struct pollfd {
	int fd;
	short events, revents;
};
struct timespec {
	long sec, nsec;
};
struct epoll_event {
	unsigned events;
	unsigned long data;
}
#ifdef __x86_64__
__attribute__((packed)) // x86-64 packs it; aarch64 doesn't
#endif
;

#define POLLIN 0x1
#define POLLHUP 0x10
#define O_RDONLY 0
#define O_WRONLY 01
#define O_RDWR 02
#define O_CREAT 0100
#define O_TRUNC 01000
#define O_APPEND 02000
#define O_NONBLOCK 04000
#define O_CLOEXEC 02000000
#define EFD_NONBLOCK 04000
#define EFD_CLOEXEC 02000000
#define CLOCK_MONOTONIC 1
#define RTLD_NEXT ((void *)-1l)
#define EPOLLIN 0x1
#define EPOLL_CTL_ADD 1
#define EPOLL_CTL_DEL 2
#define AF_UNIX 1
#define SOCK_STREAM 1
#define SOCK_NONBLOCK 04000
#define SOCK_CLOEXEC 02000000
#define MSG_NOSIGNAL 0x4000
#define MSG_DONTWAIT 0x40
#ifdef __x86_64__
#define SYS_gettid 186
#else
#define SYS_gettid 178
#endif

struct sockaddr_un {
	unsigned short family;
	char path[108];
};

extern void *dlsym(void *, const char *);
extern int eventfd(unsigned, int);
extern int mkdir(const char *, unsigned);
extern int rename(const char *, const char *);
extern int unlink(const char *);
extern int chmod(const char *, unsigned);
extern int access(const char *, int);
extern int clock_gettime(int, struct timespec *);
extern int snprintf(char *, usize, const char *, ...);
extern int vsnprintf(char *, usize, const char *, va_list);
extern int pthread_create(void *, const void *, void *(*)(void *), void *);
extern int pthread_detach(unsigned long);
extern int ioctl(int, unsigned long, ...);
extern int socket(int, int, int);
extern int bind(int, const void *, unsigned);
extern int listen(int, int);
extern int accept4(int, void *, void *, int);
extern ssize send(int, const void *, usize, int);
extern ssize recv(int, void *, usize, int);
extern long syscall(long, ...);
extern int getpid(void);
extern ssize readlink(const char *, char *, usize);
extern char *getenv(const char *);

// --- the real libc calls (resolved past this library) ---
typedef int (*open_fn)(const char *, int, ...);
typedef int (*openat_fn)(int, const char *, int, ...);
typedef int (*close_fn)(int);
typedef ssize (*read_fn)(int, void *, usize);
typedef ssize (*write_fn)(int, const void *, usize);
typedef int (*ppoll_fn)(struct pollfd *, nfds_t, const struct timespec *, const void *);
typedef int (*poll_fn)(struct pollfd *, nfds_t, int);
typedef int (*epctl_fn)(int, int, int, struct epoll_event *);
extern open_fn r_open, r_open64;
extern openat_fn r_openat, r_openat64;
extern close_fn r_close;
extern read_fn r_read;
extern write_fn r_write;
extern ppoll_fn r_ppoll;
extern poll_fn r_poll;
extern epctl_fn r_epoll_ctl;
void resolve(void);

// --- util.c ---
usize slen(const char *s);
int prefix(const char *s, const char *p);
int same(const char *a, const char *b);
int has(const char *s, const char *needle);
int hexval(char c);
long now_ms(void);
void sleep_ms(int ms);
void say(const char *fmt, ...); // to MPC's log (the acvs journal)
int read_file(const char *path, char *buf, int cap);
void first_line(const char *path, char *out, int cap);
int conf_int(const char *conf, const char *key, int def);
// Parse a decimal int (an optional '-'); returns the char after it, or 0 if there was none.
const char *parse_int(const char *p, int *out);
// A path, with SPEAKEASY_ROOT in front in test builds (the integration tests fake /etc, /proc).
const char *sys_path(const char *path);

// --- logic.c: pure functions, unit-tested on any host ---
#define NMODES 15
extern const char *const MODE_NAMES[NMODES + 1];          // 1-15, the overlay's tiles in order
int mode_by_name(const char *s);                           // "pan" or "9" -> 9; 0 if none
extern const signed char MPC311_ENUM_OF[NMODES + 1];       // mode 1-15 -> MPC OS 3.11 enum 0-14
extern const signed char MPC311_MODE_OF[15];                // enum -> mode
u8 mode_button(int mode);                                  // the shared-table mode note, 0 if none
int midi_msg_len(u8 status);                               // bytes in a message with this status
// Scan what the app writes to the panel: calls led(cc, value) for each controller change.
void scan_out(const u8 *b, ssize n, void (*led)(int cc, int value));
// Scan what the app reads from the panel: calls note(note, velocity) for each note on/off
// (velocity 0 for off) and cc(cc, value).
void scan_in(const u8 *b, ssize n, void (*note)(int n, int v), void (*cc)(int c, int v));
void tile_center(int mode, int *x, int *y);
int tile_at(int x, int y);
// The bank steps from `from` to `to` (1-4): forward presses, negative for back. Picks the shorter way.
int bank_steps(int from, int to);
// A panel button by name ("shift", "qlink", "step_next", ...) or "note:<n>"; -1 if unknown.
int button_note(const char *name);
const char *button_name(int note); // the name, or 0
// JSON-escape s into out (no quotes added). Returns out.
char *json_str(char *out, int cap, const char *s);

// --- state shared across modules ---
#define MAXFD 4096
enum { ROLE_NONE, ROLE_IN, ROLE_OUT, ROLE_INOUT, ROLE_TOUCH };

struct state {
	char fw[32], device[16];
	int tested;      // this build and device are in the profile table
	int control;     // speakeasy.conf control=0: observe only
	int untested;    // speakeasy.conf untested_firmware=1
	int dev;         // speakeasy.conf dev=1: raw injection and other development commands
	int inject_ok;   // the gate: control, a tested build (or untested=1), the queue ready
	int panel_in;    // the fd the app reads the panel from, -1
	volatile int bank;  // 1-4 from the bank LEDs, 0 until seen
	volatile int mode;  // 1-15, 0 unknown
	volatile int mode_exact; // the mode comes from MPC's own setter
	int touch_registered;
	long reads, writes, injected, delivered;
	volatile int qlink_held;
	long qlink_released_at;
	volatile int last_knob, last_knob_bank; // 0-3, 1-4
	volatile unsigned knob_touches;
	volatile unsigned changes; // bumped on anything clients may want at once
	char popup[32];            // a client's hint: the open popup ("" none)
	long popup_at;             // when the hint came; it's trusted for 3 s
};
extern struct state st;
extern char addin_dir[256];

// --- panel.c ---
int inject(const u8 *b, int n);    // queue MIDI into the app's panel reads
int inject_touch(const int (*ev)[3], int count);
int tap(int x, int y, int down);
int touch_ready(void);
void panel_start(void);            // once the panel shows up

// --- patch.c ---
void *patch(unsigned long fn, int adrp_at, unsigned long adrp_value, void *hook);
int code_matches(unsigned long fn, const unsigned *expect);
unsigned long image_base(void);
int main_fd(void);          // the main thread's wake eventfd (on the main thread), else -1
void main_fired(void);      // clear it, run what's queued
int main_poll(struct pollfd *fds, nfds_t n, int ms); // the main thread's own poll; -2 elsewhere
void main_wake(void);       // ask the main thread to run what's queued
void main_init(void);

// --- mpc311.c (and future builds' files) ---
struct profile {
	const char *build;   // /etc/version
	const char *version; // MPC OS
	void (*install)(void);
};
extern const struct profile *profile; // this build's, or 0
void profiles_select(void);
void build_run_pending(void); // on the main thread: apply what clients asked for
int qm_ready(void);
void qm_request(int mode);   // 1-15
int learn_ready(void);
int learn_on(void);          // 1 on, 0 off, -1 unknown
int learn_add(void), learn_range(void), learn_behaviour(void); // -1 unknown
void learn_request(int what, int value); // LEARN_*
enum { LEARN_ON, LEARN_ADD, LEARN_RANGE, LEARN_BEHAVIOUR };
int step_seq(int *bar, int *page, int *pages); // 1 when known

// --- actions.c ---
// Run one command line; writes the reply ("ok ..." or "err ...") into out.
void command(const char *line, char *out, int cap);
void actions_tick(void); // the control thread, every few ms: knob releases and the like
void status_json(char *out, int cap);

// --- server.c ---
void server_start(void);
void event(const char *topic, const char *fmt, ...); // to subscribers

#endif
