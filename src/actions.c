// The commands clients send (docs/PROTOCOL.md), and the status they read.
#include "speakeasy.h"

#define OK(...) snprintf(out, cap, "ok" __VA_ARGS__)
#define ERR(...) snprintf(out, cap, "err " __VA_ARGS__)

// ------------------------------------------------------------------- buttons ---

static int note_on(int note) {
	u8 b[] = {0x90, (u8)note, 0x7f};
	return inject(b, 3);
}
static int note_off(int note) {
	u8 b[] = {0x80, (u8)note, 0x00};
	return inject(b, 3);
}
// Press and release, as two reads like a real button.
static int press(int note) {
	if (!note_on(note)) return 0;
	sleep_ms(30);
	return note_off(note);
}

// A client's hint of the open popup (Sidekick's controller script knows it): trusted for 3 s.
static int popup_open(const char *name) {
	if (!st.popup[0] || now_ms() - st.popup_at > 3000) return -1; // unknown
	return name ? same(st.popup, name) : 1;
}

// ------------------------------------------------------------------ Q-Link bank ---

#define NOTE_QLINK 0x00
#define NOTE_SHIFT 0x31

// One bank step: Q-Link (Shift + Q-Link to go back), then wait for the bank LED to follow, so a
// following press isn't lost.
static int bank_step(int back) {
	int before = st.bank;
	if (back && !note_on(NOTE_SHIFT)) return 0;
	if (back) sleep_ms(20);
	int ok = press(NOTE_QLINK);
	if (back) sleep_ms(20), note_off(NOTE_SHIFT);
	for (int t = 0; ok && t < 30 && st.bank == before; t++) sleep_ms(10);
	return ok && st.bank != before;
}

static void qlink_bank(const char *arg, char *out, int cap) {
	if (!st.inject_ok || !st.bank) {
		ERR("bank: not available (injection off, or no bank LED seen yet)");
		return;
	}
	if (st.qlink_held) {
		ERR("bank: the Q-Link button is held on the MPC");
		return;
	}
	int steps;
	if (same(arg, "next")) steps = 1;
	else if (same(arg, "prev")) steps = -1;
	else {
		int b;
		const char *end = parse_int(arg, &b);
		if (!end || *end || b < 1 || b > 4) {
			ERR("bank: expects 1-4, next or prev");
			return;
		}
		steps = bank_steps(st.bank, b);
	}
	for (int i = 0; i < (steps < 0 ? -steps : steps); i++)
		if (!bank_step(steps < 0)) {
			ERR("bank: the bank LED didn't move (bank %d)", st.bank);
			return;
		}
	OK(" {\"bank\":%d}", st.bank);
}

// ------------------------------------------------------------------ Q-Link mode ---

static int hold_ms = 300, gap_ms = 2000, button_gap_ms = 150;

static void qlink_mode(const char *arg, char *out, int cap) {
	int mode = mode_by_name(arg);
	if (!mode) {
		ERR("mode: expects a name (volume, pan, screen, ...) or 1-15");
		return;
	}
	if (qm_ready()) { // MPC's own setter: any mode, at once
		qm_request(mode);
		for (int t = 0; t < 50 && st.mode != mode; t++) sleep_ms(10);
		if (st.mode == mode) OK(" {\"mode\":%d,\"name\":\"%s\",\"route\":\"direct\"}", mode, MODE_NAMES[mode]);
		else ERR("mode: asked MPC for %s, still %d", MODE_NAMES[mode], st.mode);
		return;
	}
	if (!st.inject_ok) {
		ERR("mode: not available (no direct route on this build, injection off)");
		return;
	}
	if (st.qlink_held) {
		ERR("mode: the Q-Link button is held on the MPC");
		return;
	}
	u8 note = mode_button(mode);
	if (note) { // the shared-table mode notes: six modes, no overlay
		int presses = mode == 12 && st.mode != 4 ? 2 : 1; // Project 2 needs Project 1 first
		for (int i = 0; i < presses; i++) {
			if (i) sleep_ms(button_gap_ms);
			if (!press(note)) {
				ERR("mode: the press wasn't queued");
				return;
			}
		}
		if (!st.mode_exact) st.mode = mode, __atomic_add_fetch(&st.changes, 1, __ATOMIC_RELEASE);
		st.qlink_released_at = now_ms();
		OK(" {\"mode\":%d,\"name\":\"%s\",\"route\":\"button\"}", mode, MODE_NAMES[mode]);
		return;
	}
	// The rest go through the overlay: hold Q-Link, tap the tile once the overlay is up, release.
	// That needs a client's popup hint (the overlay is "Q-Links") and a registered touchscreen.
	if (!touch_ready()) {
		ERR("mode: %s needs the touchscreen, which isn't registered", MODE_NAMES[mode]);
		return;
	}
	if (popup_open(0) == 1 && !popup_open("Q-Links")) {
		ERR("mode: a popup is open on the MPC (%s)", st.popup);
		return;
	}
	long wait = st.qlink_released_at + gap_ms - now_ms();
	if (wait > 0) sleep_ms((int)wait);
	if (!note_on(NOTE_QLINK)) {
		ERR("mode: the press wasn't queued");
		return;
	}
	long t0 = now_ms();
	int open = 0;
	while (!(open = popup_open("Q-Links") == 1) && now_ms() - t0 < 1500) sleep_ms(15);
	if (!open && popup_open(0) == -1) sleep_ms(hold_ms), open = 1; // no hint: trust the hold
	long left = hold_ms - (now_ms() - t0);
	if (left > 0) sleep_ms((int)left);
	int x, y, ok = 0;
	tile_center(mode, &x, &y);
	if (open) {
		ok = tap(x, y, 1);
		sleep_ms(80);
		ok = tap(x, y, 0) && ok;
		sleep_ms(100);
	}
	note_off(NOTE_QLINK);
	if (!open) ERR("mode: the Q-Link overlay didn't open");
	else if (!ok) ERR("mode: the tap wasn't queued");
	else OK(" {\"mode\":%d,\"name\":\"%s\",\"route\":\"overlay\"}", mode, MODE_NAMES[mode]);
}

// ------------------------------------------------------------------- the knobs ---

#define NOTE_KNOB_TOUCH 0x54
#define CC_KNOB 0x10
#define KNOB_TOUCH_MS 120 // touch -> first turn
#define KNOB_IDLE_MS 400  // last turn -> release
#define KNOB_MAX_STEP 10  // steps per message
static int knob_touched = -1;
static long knob_release_at;

static void knob_release(void) {
	if (knob_touched < 0) return;
	note_off(NOTE_KNOB_TOUCH + knob_touched);
	knob_touched = -1;
}
static int knob_touch(int k) {
	if (knob_touched == k) return 1;
	knob_release();
	if (!note_on(NOTE_KNOB_TOUCH + k)) return 0;
	knob_touched = k;
	sleep_ms(KNOB_TOUCH_MS);
	return 1;
}

static void knob(const char *arg, char *out, int cap) {
	if (!st.inject_ok) {
		ERR("knob: injection is off");
		return;
	}
	int k, bank, steps;
	const char *p;
	if (prefix(arg, "touch ") && (p = parse_int(arg + 6, &k)) && !*p && k >= 1 && k <= 4) {
		if (!knob_touch(k - 1)) ERR("knob: not queued");
		else knob_release_at = now_ms() + 60000, OK("");
		return;
	}
	if (same(arg, "release")) {
		knob_release();
		OK("");
		return;
	}
	// turn <bank 1-4> <knob 1-4> <steps>: select the bank, touch the knob, turn, let go when idle
	if (prefix(arg, "turn ") && (p = parse_int(arg + 5, &bank)) && *p == ' ' && (p = parse_int(p + 1, &k)) && *p == ' ' &&
	    (p = parse_int(p + 1, &steps)) && !*p && bank >= 1 && bank <= 4 && k >= 1 && k <= 4 && steps && steps >= -127 && steps <= 127) {
		if (st.qlink_held) {
			ERR("knob: the Q-Link button is held on the MPC");
			return;
		}
		if (st.bank != bank) {
			knob_release();
			char b[8], r[128];
			snprintf(b, sizeof b, "%d", bank);
			qlink_bank(b, r, sizeof r);
			if (st.bank != bank) {
				snprintf(out, cap, "%s", r);
				return;
			}
		}
		if (!knob_touch(k - 1)) {
			ERR("knob: not queued");
			return;
		}
		while (steps) {
			int n = steps > KNOB_MAX_STEP ? KNOB_MAX_STEP : steps < -KNOB_MAX_STEP ? -KNOB_MAX_STEP : steps;
			u8 cc[] = {0xb0, (u8)(CC_KNOB + k - 1), (u8)(n > 0 ? n : 128 + n)};
			if (!inject(cc, 3)) break;
			steps -= n;
		}
		knob_release_at = now_ms() + KNOB_IDLE_MS;
		OK("");
		return;
	}
	ERR("knob: expects touch <1-4>, release, or turn <bank 1-4> <knob 1-4> <steps -127..127>");
}

// ------------------------------------------------------------------ Q-Link Learn ---

static void learn(const char *arg, char *out, int cap) {
	if (!learn_ready()) {
		ERR("learn: not available on this build (or not found yet)");
		return;
	}
	int what = -1, v = -1;
	if (same(arg, "on") || same(arg, "off")) what = LEARN_ON, v = same(arg, "on");
	else if (prefix(arg, "add ")) what = LEARN_ADD, v = same(arg + 4, "on") ? 1 : same(arg + 4, "off") ? 0 : -1;
	else if (prefix(arg, "range ")) what = LEARN_RANGE, v = same(arg + 6, "on") ? 1 : same(arg + 6, "off") ? 0 : -1;
	else if (prefix(arg, "behaviour ")) {
		const char *b = arg + 10;
		what = LEARN_BEHAVIOUR, v = same(b, "none") ? 0 : same(b, "toggle") ? 1 : same(b, "trigger") ? 2 : -1;
	}
	if (what < 0 || v < 0) {
		ERR("learn: expects on|off, add on|off, range on|off, behaviour none|toggle|trigger");
		return;
	}
	learn_request(what, v);
	OK("");
}

// ---------------------------------------------------------------- the commands ---

static void raw(const char *arg, char *out, int cap) {
	if (!st.dev) {
		ERR("raw: development only (dev=1 in speakeasy.conf)");
		return;
	}
	u8 b[64];
	int n = 0;
	for (const char *p = arg; *p && n < (int)sizeof b;) {
		if (*p == ' ') {
			p++;
			continue;
		}
		int hi = hexval(p[0]), lo = hexval(p[1]);
		if (hi < 0 || lo < 0) {
			ERR("raw: expects hex bytes");
			return;
		}
		b[n++] = (u8)(hi << 4 | lo);
		p += 2;
	}
	if (inject(b, n)) OK(" {\"queued\":%d}", n);
	else ERR("raw: refused (injection off, or the queue is full)");
}

static const char HELP[] =
    "version | status | press <button> | hold <button> | release <button> | tap <x> <y> | touch down <x> <y> | touch up"
    " | qlink bank <1-4|next|prev> | qlink mode <name|1-15> | knob touch <1-4> | knob release"
    " | knob turn <bank> <knob> <steps> | stepseq next|prev | learn on|off | learn add|range on|off"
    " | learn behaviour none|toggle|trigger | hint popup <name|none> | subscribe <topics|all> | help";

void command(const char *line, char *out, int cap) {
	const char *a;
	int x, y;
	const char *p;
	if (same(line, "version")) OK(" {\"version\":\"%s\"}", VERSION);
	else if (same(line, "status")) {
		int n = snprintf(out, cap, "ok ");
		status_json(out + n, cap - n);
	} else if (same(line, "help")) OK(" %s", HELP);
	else if (prefix(line, "press ") || prefix(line, "hold ") || prefix(line, "release ")) {
		a = line + (line[0] == 'p' ? 6 : line[0] == 'h' ? 5 : 8);
		int note = button_note(a);
		if (note < 0) ERR("%s: unknown button '%s'", line[0] == 'p' ? "press" : line[0] == 'h' ? "hold" : "release", a);
		else if (!st.inject_ok) ERR("injection is off (not a tested build, or control=0)");
		else if (line[0] == 'p' ? press(note) : line[0] == 'h' ? note_on(note) : note_off(note)) OK("");
		else ERR("not queued");
	} else if (prefix(line, "tap ") && (p = parse_int(line + 4, &x)) && *p == ' ' && (p = parse_int(p + 1, &y)) && !*p) {
		if (tap(x, y, 1)) sleep_ms(80), tap(x, y, 0), OK("");
		else ERR("tap: the touchscreen isn't registered, or injection is off");
	} else if (prefix(line, "touch down ") && (p = parse_int(line + 11, &x)) && *p == ' ' && (p = parse_int(p + 1, &y)) && !*p) {
		if (tap(x, y, 1)) OK("");
		else ERR("touch: the touchscreen isn't registered, or injection is off");
	} else if (same(line, "touch up")) {
		if (tap(0, 0, 0)) OK("");
		else ERR("touch: the touchscreen isn't registered, or injection is off");
	} else if (prefix(line, "qlink bank ")) qlink_bank(line + 11, out, cap);
	else if (prefix(line, "qlink mode ")) qlink_mode(line + 11, out, cap);
	else if (prefix(line, "knob ")) knob(line + 5, out, cap);
	else if (same(line, "stepseq next") || same(line, "stepseq prev")) {
		if (!st.inject_ok) ERR("injection is off");
		else if (press(line[8] == 'n' ? button_note("step_next") : button_note("step_prev"))) OK("");
		else ERR("not queued");
	} else if (prefix(line, "learn ")) learn(line + 6, out, cap);
	else if (prefix(line, "hint popup ")) {
		a = line + 11;
		int i = 0;
		if (!same(a, "none"))
			for (; a[i] && i < (int)sizeof st.popup - 1; i++) st.popup[i] = a[i];
		st.popup[i] = 0;
		st.popup_at = now_ms();
		OK("");
	} else if (prefix(line, "raw ")) raw(line + 4, out, cap);
	else if (st.dev && prefix(line, "set hold ") && parse_int(line + 9, &x)) hold_ms = x, OK("");
	else if (st.dev && prefix(line, "set gap ") && parse_int(line + 8, &x)) gap_ms = x, OK("");
	else ERR("unknown command (try: help)");
}

void actions_tick(void) {
	if (knob_touched >= 0 && now_ms() >= knob_release_at) knob_release();
}

// --------------------------------------------------------------------- status ---

static const char *tf(int v) { return v < 0 ? "null" : v ? "true" : "false"; }

void status_json(char *out, int cap) {
	static const char *const BEH[] = {"\"none\"", "\"toggle\"", "\"trigger\""};
	char fw[64], dev[32], mode[48] = "null", stepseq[96] = "null", knob[80] = "null";
	if (st.mode) snprintf(mode, sizeof mode, "{\"mode\":%d,\"name\":\"%s\",\"exact\":%s}", st.mode, MODE_NAMES[st.mode], tf(st.mode_exact));
	int bar, page, pages;
	if (step_seq(&bar, &page, &pages)) snprintf(stepseq, sizeof stepseq, "{\"bar\":%d,\"page\":%d,\"pages\":%d}", bar, page, pages);
	if (st.last_knob >= 0) snprintf(knob, sizeof knob, "{\"bank\":%d,\"knob\":%d,\"touches\":%u}", st.last_knob_bank, st.last_knob + 1, st.knob_touches);
	int beh = learn_behaviour();
	snprintf(out, cap,
	         "{\"version\":\"%s\",\"firmware\":\"%s\",\"os\":%s%s%s,\"device\":\"%s\",\"tested\":%s,\"control\":%s,"
	         "\"panel\":{\"found\":%s,\"inject\":%s},\"touchscreen\":%s,"
	         "\"direct\":{\"qlink_mode\":%s,\"learn\":%s,\"step_seq\":%s},"
	         "\"bank\":%d,\"mode\":%s,\"learn\":{\"on\":%s,\"add\":%s,\"range\":%s,\"behaviour\":%s},"
	         "\"step_seq\":%s,\"knob\":%s,\"counters\":{\"reads\":%ld,\"writes\":%ld,\"injected\":%ld,\"delivered\":%ld}}",
	         VERSION, json_str(fw, sizeof fw, st.fw), profile ? "\"" : "", profile ? profile->version : "null", profile ? "\"" : "",
	         json_str(dev, sizeof dev, st.device), tf(st.tested), tf(st.control), tf(st.panel_in >= 0), tf(st.inject_ok),
	         tf(touch_ready()), tf(qm_ready()), tf(learn_ready()), tf(step_seq(&bar, &page, &pages)), st.bank, mode,
	         tf(learn_on()), tf(learn_add()), tf(learn_range()), beh < 0 ? "null" : BEH[beh], stepseq, knob, st.reads,
	         st.writes, st.injected, st.delivered);
}
