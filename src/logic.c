// Pure functions: no libc, no state. Unit-tested on any host (test/unit).
#include "speakeasy.h"

usize slen(const char *s) {
	usize n = 0;
	while (s[n]) n++;
	return n;
}
int prefix(const char *s, const char *p) {
	while (*p)
		if (*s++ != *p++) return 0;
	return 1;
}
int same(const char *a, const char *b) {
	while (*a && *a == *b) a++, b++;
	return *a == *b;
}
int has(const char *s, const char *needle) {
	for (; *s; s++) {
		int i = 0;
		while (needle[i] && s[i] == needle[i]) i++;
		if (!needle[i]) return 1;
	}
	return 0;
}
int hexval(char c) {
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
const char *parse_int(const char *p, int *out) {
	int sign = 1, n = 0, digits = 0;
	if (*p == '-') sign = -1, p++;
	while (*p >= '0' && *p <= '9' && digits < 9) n = n * 10 + (*p++ - '0'), digits++;
	if (!digits) return 0;
	*out = sign * n;
	return p;
}


// Q-Link modes 1-15, numbered as the Q-Link overlay's tiles (8 on the top row, 7 below).
const char *const MODE_NAMES[NMODES + 1] = {
    0,      "volume", "send1",  "send3",    "project1", "track",  "padscene", "midi",   "stepseq",
    "pan",  "send2",  "send4",  "project2", "trackfx",  "padparam", "screen",
};

int mode_by_name(const char *s) {
	int v;
	const char *end = parse_int(s, &v);
	if (end && !*end) return v >= 1 && v <= NMODES ? v : 0;
	for (int i = 1; i <= NMODES; i++)
		if (same(s, MODE_NAMES[i])) return i;
	return 0;
}

// MPC OS 3.11's QLinkMode enum: 0 Screen, 1 Project 1, 2 Project 2, 3 Program (Track),
// 4 PadScene, 5 PadParameter, 6 Track FX, 7 MIDI, 8 Volume, 9 Pan, 10-13 Send 1-4, 14 Step Seq.
const signed char MPC311_ENUM_OF[NMODES + 1] = {-1, 8, 10, 12, 1, 3, 4, 7, 14, 9, 11, 13, 2, 6, 5, 0};
const signed char MPC311_MODE_OF[15] = {15, 4, 12, 5, 6, 14, 13, 7, 1, 9, 2, 10, 3, 11, 8};

// The Q-Link mode notes in the control-surface table Akai's SDK lists as shared by every model.
// No current MPC has these buttons, but every firmware takes them. Project toggles 1 <-> 2.
u8 mode_button(int mode) {
	switch (mode) {
	case 4: case 12: return 0x3b; // Project 1, Project 2
	case 5: return 0x3c;          // Track
	case 6: return 0x3d;          // Pad Scene
	case 14: return 0x3e;         // Pad Param
	case 15: return 0x3f;         // Screen
	}
	return 0;
}

int midi_msg_len(u8 s) {
	if (s >= 0xf8) return 1;
	if (s >= 0xc0 && s <= 0xdf) return 2;
	if (s >= 0x80 && s <= 0xef) return 3;
	if (s == 0xf1 || s == 0xf3) return 2;
	if (s == 0xf2) return 3;
	return 1;
}

// Running status is followed within one buffer; sysex is skipped; realtime bytes (0xf8-0xff) may sit
// anywhere, even between a message's data bytes, and are skipped.
static void scan(const u8 *b, ssize n, void (*note)(int, int), void (*cc)(int, int)) {
	u8 status = 0;
	for (ssize i = 0; i < n;) {
		u8 c = b[i];
		if (c >= 0xf8) { // realtime
			i++;
			continue;
		}
		if (c == 0xf0) { // sysex, to its end
			while (i < n && b[i] != 0xf7) i++;
			i++;
			status = 0;
			continue;
		}
		if (c & 0x80) {
			status = c >= 0xf0 ? 0 : c; // system common cancels running status
			i++;
			continue;
		}
		if (!status) { // data with no status: skip
			i++;
			continue;
		}
		u8 kind = status & 0xf0;
		int len = kind == 0xc0 || kind == 0xd0 ? 1 : 2, got = 0;
		u8 d[2] = {0, 0};
		while (i < n && got < len) {
			if (b[i] >= 0xf8) {
				i++;
				continue;
			}
			if (b[i] & 0x80) break; // a new status before the data was complete
			d[got++] = b[i++];
		}
		if (got < len) continue;
		if (kind == 0x90 && note) note(d[0], d[1]);
		else if (kind == 0x80 && note) note(d[0], 0);
		else if (kind == 0xb0 && cc) cc(d[0], d[1]);
	}
}
void scan_out(const u8 *b, ssize n, void (*led)(int, int)) { scan(b, n, 0, led); }
void scan_in(const u8 *b, ssize n, void (*note)(int, int), void (*cc)(int, int)) { scan(b, n, note, cc); }

// Q-Link overlay tile centres in raw touchscreen units (Live III): columns every 207 from
// x=303, rows at y=1782 (tiles 1-8) and y=1332 (tiles 9-15).
#define TILE_X0 303
#define TILE_DX 207
static const int TILE_ROW_Y[2] = {1782, 1332};
void tile_center(int mode, int *x, int *y) {
	int i = mode - 1, row = i / 8, col = i % 8;
	*x = TILE_X0 + col * TILE_DX;
	*y = TILE_ROW_Y[row];
}
int tile_at(int x, int y) {
	int row = y > (TILE_ROW_Y[0] + TILE_ROW_Y[1]) / 2 ? 0 : 1;
	int dy = y - TILE_ROW_Y[row];
	if (dy < -230 || dy > 230) return 0;
	if (x < TILE_X0 - TILE_DX / 2) return 0;
	int col = (x - TILE_X0 + TILE_DX / 2) / TILE_DX;
	if (col > 7 || (row == 1 && col > 6)) return 0;
	return row * 8 + col + 1;
}

int bank_steps(int from, int to) {
	if (from < 1 || from > 4 || to < 1 || to > 4) return 0;
	int s = (to - from + 4) % 4;
	return s == 3 ? -1 : s;
}

// Front-panel buttons by name: the MPC Live III's map (MPC OS 3.11).
static const struct {
	const char *name;
	u8 note;
} BUTTONS[] = {
    {"qlink", 0x00},        {"shift", 0x31},        {"step_next", 0x6c},   {"step_prev", 0x6d},
    {"bar_back", 0x47},     {"bar_forward", 0x48},  {"mode_project", 0x3b}, {"mode_track", 0x3c},
    {"mode_padscene", 0x3d}, {"mode_padparam", 0x3e}, {"mode_screen", 0x3f}, {"knob1", 0x54},
    {"knob2", 0x55},        {"knob3", 0x56},        {"knob4", 0x57},
};
int button_note(const char *name) {
	if (prefix(name, "note:")) {
		int v;
		const char *end = parse_int(name + 5, &v);
		return end && !*end && v >= 0 && v <= 127 ? v : -1;
	}
	for (usize i = 0; i < sizeof BUTTONS / sizeof *BUTTONS; i++)
		if (same(name, BUTTONS[i].name)) return BUTTONS[i].note;
	return -1;
}
const char *button_name(int note) {
	for (usize i = 0; i < sizeof BUTTONS / sizeof *BUTTONS; i++)
		if (BUTTONS[i].note == note) return BUTTONS[i].name;
	return 0;
}

char *json_str(char *out, int cap, const char *s) {
	static const char hex[] = "0123456789abcdef";
	int o = 0;
	for (; *s && o < cap - 7; s++) {
		u8 c = (u8)*s;
		if (c == '"' || c == '\\') out[o++] = '\\', out[o++] = (char)c;
		else if (c < 0x20) out[o++] = '\\', out[o++] = 'u', out[o++] = '0', out[o++] = '0', out[o++] = hex[c >> 4], out[o++] = hex[c & 15];
		else out[o++] = (char)c;
	}
	out[o] = 0;
	return out;
}
