// Unit tests for src/logic.c: no libc beyond printf, runs on any host (mise run test:unit).
#include "../../src/speakeasy.h"

extern int printf(const char *, ...);

static int failed, run;
#define CHECK(cond)                                                                                \
	do {                                                                                           \
		run++;                                                                                     \
		if (!(cond)) failed++, printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
	} while (0)

static int notes[64][2], nnotes, ccs[64][2], nccs;
static void on_note(int n, int v) { notes[nnotes][0] = n, notes[nnotes++][1] = v; }
static void on_cc(int c, int v) { ccs[nccs][0] = c, ccs[nccs++][1] = v; }

static void test_strings(void) {
	CHECK(prefix("qlink mode pan", "qlink "));
	CHECK(!prefix("ql", "qlink"));
	CHECK(same("abc", "abc") && !same("abc", "abd") && !same("ab", "abc"));
	CHECK(has("x \"Enhancements.Enabled\" val=\"1\" y", "\"Enhancements.Enabled\" val=\"1\""));
	int v;
	const char *e = parse_int("-42 rest", &v);
	CHECK(e && v == -42 && *e == ' ');
	CHECK(!parse_int("x", &v));
	CHECK(hexval('a') == 10 && hexval('F') == 15 && hexval('g') == -1);
}

static void test_modes(void) {
	CHECK(mode_by_name("pan") == 9);
	CHECK(mode_by_name("screen") == 15);
	CHECK(mode_by_name("9") == 9);
	CHECK(mode_by_name("0") == 0 && mode_by_name("16") == 0 && mode_by_name("bogus") == 0);
	for (int m = 1; m <= NMODES; m++) {
		CHECK(MODE_NAMES[m] != 0);
		CHECK(mode_by_name(MODE_NAMES[m]) == m);
		CHECK(MPC311_MODE_OF[(int)MPC311_ENUM_OF[m]] == m); // the two tables invert each other
	}
	CHECK(mode_button(4) == 0x3b && mode_button(12) == 0x3b && mode_button(15) == 0x3f && mode_button(9) == 0);
}

static void test_midi(void) {
	CHECK(midi_msg_len(0x90) == 3 && midi_msg_len(0xc0) == 2 && midi_msg_len(0xf8) == 1 && midi_msg_len(0xb5) == 3);
	// note on, running-status note off (velocity 0), sysex skipped, realtime inside, a CC
	u8 b[] = {0x90, 0x31, 0x7f, 0x31, 0x00, 0xf0, 0x01, 0x02, 0xf7, 0x80, 0xf8, 0x00, 0x00, 0xb0, 0x5a, 0x7f};
	nnotes = nccs = 0;
	scan_in(b, sizeof b, on_note, on_cc);
	CHECK(nnotes == 3);
	CHECK(notes[0][0] == 0x31 && notes[0][1] == 0x7f);
	CHECK(notes[1][0] == 0x31 && notes[1][1] == 0);
	CHECK(notes[2][0] == 0x00 && notes[2][1] == 0);
	CHECK(nccs == 1 && ccs[0][0] == 0x5a && ccs[0][1] == 0x7f);
	// a truncated message at the end is ignored
	u8 t[] = {0xb0, 0x5b};
	nccs = 0;
	scan_out(t, sizeof t, on_cc);
	CHECK(nccs == 0);
}

static void test_tiles(void) {
	for (int m = 1; m <= NMODES; m++) {
		int x, y;
		tile_center(m, &x, &y);
		CHECK(tile_at(x, y) == m);
		CHECK(tile_at(x + 90, y + 200) == m);
	}
	CHECK(tile_at(0, 0) == 0);
	CHECK(tile_at(303 + 7 * 207, 1332) == 0); // the bottom row has 7 tiles
}

static void test_banks(void) {
	CHECK(bank_steps(1, 2) == 1 && bank_steps(1, 3) == 2 && bank_steps(1, 4) == -1 && bank_steps(3, 3) == 0);
	CHECK(bank_steps(4, 1) == 1 && bank_steps(2, 1) == -1 && bank_steps(0, 2) == 0);
}

static void test_buttons(void) {
	CHECK(button_note("shift") == 0x31 && button_note("qlink") == 0x00 && button_note("step_next") == 0x6c);
	CHECK(button_note("note:60") == 60 && button_note("note:128") == -1 && button_note("note:x") == -1);
	CHECK(button_note("nope") == -1);
	CHECK(same(button_name(0x31), "shift") && button_name(0x7e) == 0);
}

static void test_json(void) {
	char b[64];
	CHECK(same(json_str(b, sizeof b, "a\"b\\c\n"), "a\\\"b\\\\c\\u000a"));
}

int main(void) {
	test_strings();
	test_modes();
	test_midi();
	test_tiles();
	test_banks();
	test_buttons();
	test_json();
	printf("%d checks, %d failed\n", run, failed);
	return failed != 0;
}
