// MPC OS 3.11 (build 20261129170449): MPC's own functions, called directly.
//
// Addresses are relative to the MPC binary's image (Ghidra shows them 0x100000 higher). Nothing
// is patched unless /etc/version is this build and each function starts with the instructions
// listed here. How they were found: docs/REVERSE-ENGINEERING.md.
#include "speakeasy.h"

const struct profile *profile;

#define ADRP_PAGE 0x80a3000ul // what the setters' adrp computes (MPC's stack guard page)
static unsigned long base;

// ------------------------------------------------------------------ Q-Link mode ---
// MPC keeps the Q-Link mode in a property of its QLinkModeController (controller + 0x68, value at
// property + 0x50): an enum 0-14. The overlay's tiles, the mode notes, MIDI Learn and project load
// all change it through Property<QLinkMode>::set, on the main thread.
//   Reading: the setter is hooked; the controller's own calls at project load reveal which
//            property is the mode, and from then on every change is seen.
//   Setting: QLinkModeController::setMode(this, &mode), MPC's own (it also guards Step Seq),
//            on the main thread. Setting the property alone doesn't move the Q-Links.
#define QM_PROP_SET 0x1e25880ul      // Property<QLinkMode>::set(prop, int)
#define QM_SET_MODE 0x1e63960ul      // QLinkModeController::setMode(this, const int *)
#define QM_CTRL_CODE 0x1e639e0ul     // the controller's own functions that call the setter,
#define QM_CTRL_CODE_END 0x1e63cd8ul // the project-load listener (0x1e63ca0) among them
#define QM_PROP_OFF 0x68
static const unsigned QM_PROP_SET_INS[4] = {0xd503233f, 0xd101c3ff, 0xd00313e2, 0xf9442c42};
static const unsigned QM_SET_MODE_INS[4] = {0xd503233f, 0xa9be7bfd, 0x910003fd, 0xa90153f3};
static void (*qm_prop_set_orig)(long, int);
static void (*qm_set_mode)(long, const int *);
static volatile long qm_prop;
static volatile int qm_pending; // enum + 1, 0 = none

static void qm_prop_set_hook(long prop, int value) {
	if (!qm_prop) {
		unsigned long lr = (unsigned long)__builtin_return_address(0);
		if (lr >= base + QM_CTRL_CODE && lr < base + QM_CTRL_CODE_END) {
			qm_prop = prop;
			st.mode_exact = 1;
			say("Q-Link mode: found MPC's own; switching modes directly");
		}
	}
	qm_prop_set_orig(prop, value);
	if (prop == qm_prop && value >= 0 && value < 15) {
		int m = MPC311_MODE_OF[value];
		if (__atomic_exchange_n(&st.mode, m, __ATOMIC_ACQ_REL) != m) {
			__atomic_add_fetch(&st.changes, 1, __ATOMIC_RELEASE);
			event("mode", "{\"mode\":%d,\"name\":\"%s\",\"exact\":true}", m, MODE_NAMES[m]);
		}
	}
}

int qm_ready(void) { return qm_prop && qm_set_mode && st.control; }
void qm_request(int mode) {
	if (mode < 1 || mode > NMODES) return;
	__atomic_store_n(&qm_pending, MPC311_ENUM_OF[mode] + 1, __ATOMIC_RELEASE);
	main_wake();
}

// ------------------------------------------------------------ the step sequencer ---
// MPC's "Editing bar 2, page 1" notice is handed the step sequencer and reads it: the bar at
// +0x160, the 16-step page at +0x10b70, steps per bar at +0x138. Hooked, the first notice gives
// the object; its fields are read from then on.
#define SS_NOTICE 0x2113890ul
static const unsigned SS_NOTICE_INS[4] = {0xd503233f, 0xd10143ff, 0xaa0103e3, 0x9002fc82};
static volatile long ss_obj;
static void (*ss_notice_orig)(long, long);
static void ss_notice_hook(long self, long obj) {
	ss_obj = obj;
	ss_notice_orig(self, obj);
	__atomic_add_fetch(&st.changes, 1, __ATOMIC_RELEASE);
	int bar, page, pages;
	if (step_seq(&bar, &page, &pages)) event("step_seq", "{\"bar\":%d,\"page\":%d,\"pages\":%d}", bar, page, pages);
}
int step_seq(int *bar, int *page, int *pages) {
	long o = ss_obj;
	if (!o) return 0;
	long b = *(long *)(o + 0x160), p = *(long *)(o + 0x10b70), steps = *(long *)(o + 0x138);
	if (b < 0 || b > 9999 || p < 0 || steps < 1 || steps > 4096) return 0;
	*bar = (int)b + 1, *page = (int)p + 1, *pages = (int)((steps + 15) / 16);
	return 1;
}

// -------------------------------------------------------------------- Q-Link Learn ---
// ControlAssignmentProperties (measured by ticking each box of LEARN's menu on the MPC):
//   +0x38  a bool property: LEARN on/off (value at +0x1b of it)
//   +0x58  CurrentLearnMode: the Add box, 0 ticked, 1 not (value at +0x1c)
//   +0x78  LearnRange: the Range box, a bool property
//   +0x98  LearnBehaviour: Toggle / Trigger, 0 neither, 1 Toggle, 2 Trigger
// The int property setter is hooked: the settings loader calls it for CurrentLearnMode at start,
// which gives the object. Bools are set with a bool property setter (every copy notifies listeners
// the same way), ints with theirs; all on the main thread, so MPC's own LEARN button follows.
#define LM_SET 0x1e28320ul  // Property<int-like>::set, CurrentLearnMode's
#define LM_LOAD 0x1e27c40ul // the settings loader
#define LM_LOAD_END 0x1e27d40ul
#define LB_SET 0x14e2700ul  // a Property<bool>::set
#define MO_SET 0x1e28480ul  // LearnBehaviour's setter
static const unsigned LM_SET_INS[4] = {0xd503233f, 0xd10183ff, 0xa9027bfd, 0x910083fd};
static const unsigned LB_SET_INS[4] = {0xd503233f, 0xd10183ff, 0xa9027bfd, 0x910083fd};
static const unsigned MO_SET_INS[4] = {0xd503233f, 0xd10183ff, 0xa9027bfd, 0x910083fd};
#define ON_OFF (-0x20)   // LEARN's property, from CurrentLearnMode's
#define RANGE_OFF 0x20   // LearnRange's
#define BEHAV_OFF 0x40   // LearnBehaviour's
static volatile long lm_prop;
static void (*lm_set_orig)(long, int), (*lb_set)(long, int), (*mo_set)(long, int);
static volatile int pending[4]; // LEARN_*: value + 1, 0 = none

static void lm_set_hook(long prop, int value) {
	if (!lm_prop) {
		unsigned long lr = (unsigned long)__builtin_return_address(0);
		if (lr >= base + LM_LOAD && lr < base + LM_LOAD_END) lm_prop = prop, say("Q-Link Learn: found it");
	}
	lm_set_orig(prop, value);
}
int learn_ready(void) { return lm_prop && lb_set && st.control; }
int learn_on(void) { return lm_prop && lb_set ? *(volatile u8 *)(lm_prop + ON_OFF + 0x1b) != 0 : -1; }
int learn_add(void) { return lm_prop ? *(volatile int *)(lm_prop + 0x1c) == 0 : -1; }
int learn_range(void) { return lm_prop && lb_set ? *(volatile u8 *)(lm_prop + RANGE_OFF + 0x1b) != 0 : -1; }
int learn_behaviour(void) {
	if (!lm_prop || !mo_set) return -1;
	int v = *(volatile int *)(lm_prop + BEHAV_OFF + 0x1c);
	return v >= 0 && v <= 2 ? v : -1;
}
void learn_request(int what, int value) {
	if (what < 0 || what > 3) return;
	__atomic_store_n(&pending[what], value + 1, __ATOMIC_RELEASE);
	main_wake();
}

// ------------------------------------------------------------ on the main thread ---

void build_run_pending(void) {
	if (!profile) return;
	int v;
	if ((v = __atomic_exchange_n(&pending[LEARN_ON], 0, __ATOMIC_ACQ_REL)) && lm_prop && lb_set) lb_set(lm_prop + ON_OFF, v - 1);
	if ((v = __atomic_exchange_n(&pending[LEARN_ADD], 0, __ATOMIC_ACQ_REL)) && lm_prop) lm_set_orig(lm_prop, v - 1 ? 0 : 1);
	if ((v = __atomic_exchange_n(&pending[LEARN_RANGE], 0, __ATOMIC_ACQ_REL)) && lm_prop && lb_set) lb_set(lm_prop + RANGE_OFF, v - 1);
	if ((v = __atomic_exchange_n(&pending[LEARN_BEHAVIOUR], 0, __ATOMIC_ACQ_REL)) && lm_prop && mo_set) mo_set(lm_prop + BEHAV_OFF, v - 1);
	if ((v = __atomic_exchange_n(&qm_pending, 0, __ATOMIC_ACQ_REL)) && qm_prop) {
		int e = v - 1;
		qm_set_mode(qm_prop - QM_PROP_OFF, &e);
	}
}

// --------------------------------------------------------------------- install ---

static void install(void) {
	if (code_matches(base + QM_PROP_SET, QM_PROP_SET_INS) && code_matches(base + QM_SET_MODE, QM_SET_MODE_INS)) {
		void *t = patch(base + QM_PROP_SET, 2, base + ADRP_PAGE, (void *)qm_prop_set_hook);
		if (t) qm_prop_set_orig = (void (*)(long, int))t, qm_set_mode = (void (*)(long, const int *))(base + QM_SET_MODE);
		say(t ? "Q-Link mode: hooked" : "Q-Link mode: couldn't patch");
	} else say("Q-Link mode: the code isn't as expected; not hooked");
	if (code_matches(base + SS_NOTICE, SS_NOTICE_INS)) {
		void *t = patch(base + SS_NOTICE, 3, base + ADRP_PAGE, (void *)ss_notice_hook);
		if (t) ss_notice_orig = (void (*)(long, long))t;
		say(t ? "step sequencer: hooked" : "step sequencer: couldn't patch");
	} else say("step sequencer: the code isn't as expected; not hooked");
	if (code_matches(base + LM_SET, LM_SET_INS)) {
		void *t = patch(base + LM_SET, -1, 0, (void *)lm_set_hook);
		if (t) {
			lm_set_orig = (void (*)(long, int))t;
			if (code_matches(base + LB_SET, LB_SET_INS)) lb_set = (void (*)(long, int))(base + LB_SET);
			if (code_matches(base + MO_SET, MO_SET_INS)) mo_set = (void (*)(long, int))(base + MO_SET);
		}
		say(t ? "Q-Link Learn: hooked" : "Q-Link Learn: couldn't patch");
	} else say("Q-Link Learn: the code isn't as expected; not hooked");
}

static const struct profile PROFILES[] = {
    {"20261129170449", "3.11", install},
};

void profiles_select(void) {
	for (usize i = 0; i < sizeof PROFILES / sizeof *PROFILES; i++)
		if (same(st.fw, PROFILES[i].build)) profile = &PROFILES[i];
	if (!profile) {
		say("MPC OS build %s has no profile: no direct functions", st.fw[0] ? st.fw : "(unknown)");
		return;
	}
#ifdef __aarch64__
	base = image_base();
	if (!base) {
		say("the MPC binary's header isn't where expected; no direct functions");
		return;
	}
	profile->install();
#endif
}
