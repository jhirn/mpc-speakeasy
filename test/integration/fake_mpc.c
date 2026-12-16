// A stand-in for the MPC app, for the integration tests (Linux). Named MPC, it opens a "panel"
// (a FIFO, under SPEAKEASY_PANEL) as the app opens /dev/snd/midiC0D0, and behaves like the app
// as far as the tests need:
//   * the panel reader logs every message it reads ("IN 90 31 7f") to FAKE_LOG;
//   * the Q-Link button moves the bank (Shift + Q-Link: back), and the bank LEDs follow, written
//     to the panel's output like the app does;
//   * the main thread idles in poll(), as MPC's does.
// The FIFO is opened read-write, so the tests can also write "hardware" presses into it.
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int in_fd = -1, out_fd = -1, bank = 1, shift;
static FILE *logf;

static void leds(void) {
	for (int b = 1; b <= 4; b++) {
		unsigned char m[3] = {0xb0, (unsigned char)(0x5a + b - 1), (unsigned char)(b == bank ? 0x7f : 0x00)};
		if (write(out_fd, m, 3) != 3) perror("led write");
	}
	fprintf(logf, "BANK %d\n", bank);
	fflush(logf);
}

static void handle(const unsigned char *m, int n) {
	fprintf(logf, "IN");
	for (int i = 0; i < n; i++) fprintf(logf, " %02x", m[i]);
	fprintf(logf, "\n");
	fflush(logf);
	if (n < 3) return;
	int on = (m[0] & 0xf0) == 0x90 && m[2];
	if (m[1] == 0x31 && (m[0] & 0xe0) == 0x80) shift = on;
	if (m[1] == 0x00 && (m[0] & 0xf0) == 0x90 && m[2]) {
		bank = shift ? (bank + 2) % 4 + 1 : bank % 4 + 1;
		leds();
	}
}

static void *panel_reader(void *arg) {
	(void)arg;
	unsigned char buf[64];
	for (;;) {
		struct pollfd p = {in_fd, POLLIN, 0};
		if (poll(&p, 1, 200) <= 0) continue;
		ssize_t r = read(in_fd, buf, sizeof buf);
		if (r > 0) handle(buf, (int)r);
	}
	return 0;
}

int main(void) {
	const char *prefix = getenv("SPEAKEASY_PANEL"), *logpath = getenv("FAKE_LOG");
	if (!prefix || !logpath) return 2;
	logf = fopen(logpath, "a");
	char in_path[512], out_path[512];
	snprintf(in_path, sizeof in_path, "%s0D0", prefix);
	snprintf(out_path, sizeof out_path, "%s0D0out", prefix);
	mkfifo(in_path, 0644);
	in_fd = open(in_path, O_RDWR | O_CLOEXEC);
	out_fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (in_fd < 0 || out_fd < 0) return 3;
	leds(); // the app lights bank 1 at start
	pthread_t t;
	pthread_create(&t, 0, panel_reader, 0);
	signal(SIGTERM, SIG_DFL);
	int idle[2];
	if (pipe(idle) != 0) return 4;
	for (;;) { // the main thread, idle in poll() like the app's
		struct pollfd p = {idle[0], POLLIN, 0};
		poll(&p, 1, 100);
	}
}
