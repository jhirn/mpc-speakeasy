// Patching MPC's code, and running work on MPC's main thread.
//
// A hook replaces a function's first 16 bytes with `ldr x16, #8; br x16; .quad hook`. A trampoline
// runs the four original instructions and jumps back to fn + 16; an `adrp` among them is rewritten
// as a literal load of the page it computes. Profiles check the four instructions before patching.
//
// MPC's own functions must run on its main thread ("MPC 3 Main", the JUCE message thread, whose
// tid is the pid). That thread spends its idle time in poll(); an eventfd added to its set wakes
// it, and queued work runs at the top of its loop, between MPC's own tasks.
#include "speakeasy.h"

extern unsigned long getauxval(unsigned long);
extern void *mmap(void *, usize, int, int, int, long);
extern int mprotect(void *, usize, int);

unsigned long image_base(void) {
	unsigned long base = getauxval(3 /* AT_PHDR */) - 64;
	return *(unsigned *)base == 0x464c457fu ? base : 0; // "\x7fELF"
}

#ifdef __aarch64__
// Make freshly written code visible to instruction fetch (no compiler-rt in the MPC).
static void flush(void *start, void *end) {
	for (unsigned long a = (unsigned long)start & ~63ul; a < (unsigned long)end; a += 64)
		__asm__ volatile("dc cvau, %0" ::"r"(a) : "memory");
	__asm__ volatile("dsb ish" ::: "memory");
	for (unsigned long a = (unsigned long)start & ~63ul; a < (unsigned long)end; a += 64)
		__asm__ volatile("ic ivau, %0" ::"r"(a) : "memory");
	__asm__ volatile("dsb ish\n\tisb" ::: "memory");
}

void *patch(unsigned long fn, int adrp_at, unsigned long adrp_value, void *hook) {
	unsigned *code = (unsigned *)fn;
	unsigned *t = mmap(0, 4096, 3, 0x22, -1, 0); // RW, private anonymous
	if (t == (void *)-1l) return 0;
	for (int i = 0; i < 4; i++) t[i] = code[i];
	if (adrp_at >= 0) t[adrp_at] = 0x58000000u | ((unsigned)(8 - adrp_at) << 5) | (code[adrp_at] & 31); // ldr xN, t[8]
	t[4] = 0x58000000u | (6u << 5) | 16; // ldr x16, t[10]
	t[5] = 0xd61f0200u;                  // br x16
	t[6] = t[7] = 0xd503201fu;           // nop
	*(unsigned long *)(t + 8) = adrp_value;
	*(unsigned long *)(t + 10) = fn + 16;
	if (mprotect(t, 4096, 5) != 0) return 0; // RX
	flush(t, t + 12);
	unsigned long page = fn & ~4095ul;
	if (mprotect((void *)page, 8192, 7) != 0) return 0;
	code[0] = 0x58000050u; // ldr x16, #8
	code[1] = 0xd61f0200u; // br x16
	*(unsigned long *)(code + 2) = (unsigned long)hook;
	mprotect((void *)page, 8192, 5);
	flush(code, code + 4);
	return t;
}
#else
void *patch(unsigned long fn, int adrp_at, unsigned long adrp_value, void *hook) {
	(void)fn, (void)adrp_at, (void)adrp_value, (void)hook;
	return 0; // aarch64 only
}
#endif

int code_matches(unsigned long fn, const unsigned *expect) {
	for (int i = 0; i < 4; i++)
		if (((unsigned *)fn)[i] != expect[i]) return 0;
	return 1;
}

// ------------------------------------------------------------ the main thread ---

static int wake = -1;
static __thread int is_main = -1;

void main_init(void) { wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC); }

static int on_main(void) {
	if (is_main < 0) is_main = syscall(SYS_gettid) == getpid();
	return is_main;
}

void main_wake(void) {
	if (wake < 0) return;
	unsigned long one = 1;
	r_write(wake, &one, 8);
}

int main_fd(void) {
	if (wake < 0 || !on_main()) return -1;
	build_run_pending(); // a request that came in while this thread was busy
	return wake;
}

void main_fired(void) {
	unsigned long v;
	r_read(wake, &v, 8);
	build_run_pending();
}

int main_poll(struct pollfd *fds, nfds_t n, int ms) {
	if (wake < 0 || !on_main() || n >= 63) return -2;
	build_run_pending();
	struct pollfd all[64];
	for (nfds_t i = 0; i < n; i++) all[i] = fds[i];
	all[n].fd = wake, all[n].events = POLLIN, all[n].revents = 0;
	int r = r_poll(all, n + 1, ms);
	if (r > 0 && all[n].revents) {
		unsigned long v;
		r_read(wake, &v, 8);
		build_run_pending();
		r--;
	}
	for (nfds_t i = 0; i < n; i++) fds[i].revents = all[i].revents;
	return r;
}
