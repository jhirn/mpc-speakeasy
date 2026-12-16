# Finding things in the MPC app

How the functions and data behind each [catalog](../CATALOG.md) entry were found, so you can find
the next one. Everything here was used for MPC OS 3.11 on a Live III.

Work only with your own device and firmware. Don't commit or share Akai's binaries or decompiled
code; this repository holds addresses, offsets and our own code only.

## Setup

**The binary.** With root SSH on your MPC, copy the app and note its build:

```sh
ssh root@<mpc> cat /etc/version          # e.g. 20261129170449
scp root@<mpc>:/usr/bin/MPC ./MPC-<build>
```

It's an aarch64 ELF, about 135 MB, with symbols stripped but C++ RTTI and many strings intact.

**Tools.**

- [Ghidra](https://ghidra-sre.org) 12.2 or later, with a JDK 21+ (we use Temurin 25 from
  SDKMAN: `sdk install java 25-tem`). On Apple silicon, build the decompiler once with
  `support/buildNatives`.
- `objdump` (Xcode's command line tools or binutils), for exact instruction words.
- `strings`.

**Import and analyse once per build** (headless, about an hour):

```sh
export GHIDRA=~/opt/ghidra_12.2_PUBLIC GHIDRA_PROJECT=$PWD/ghidra-project
tools/ghidra/gh.sh import ./MPC-<build>
export GHIDRA_PROGRAM=MPC-<build>
strings -n 4 MPC-<build> > mpc.strings
```

**Addresses.** Ghidra loads the binary at `0x100000`; the code here uses addresses relative to
the image (what `objdump` shows). So **address = Ghidra address − `0x100000`**. At run time the
image's base is `getauxval(AT_PHDR) − 64`.

## The process

What has worked, in order. Each step is cheap; the device experiment in step 6 is what makes a
finding trustworthy.

**1. Start from a string.** Something the feature shows or stores: on-screen text
("Editing ", ", page "), a settings key (`ControlAssignmentProperties.CurrentLearnMode`), a
property name, or the controller API's help text. Look at its neighbours in `mpc.strings`: Lua
bindings list members and help text together, and settings keys come in groups that reveal the
object they belong to.

**2. Find who uses it.**

```sh
tools/ghidra/gh.sh refs out.txt "ControlAssignmentProperties.CurrentLearnMode" "Editing "
```

**3. Read those functions.**

```sh
tools/ghidra/gh.sh decomp out.txt 01f27c40 02213890
```

The most useful kinds:

- **Settings loaders and savers** lay out an object: each key is applied to a property at a
  fixed offset (`param_1 + 0x58`), and the saver reads its value (`param_1 + 0x74`). That's how
  `ControlAssignmentProperties` was mapped.
- **Text formatters** read exactly the fields they print. MPC's "Editing bar N, page M" notice
  gave the step sequencer's bar, page and steps per bar.
- **UI constructors** show which property a widget is bound to, and their listener vtables lead
  to the click handlers.

**4. Find the setter.** MPC's properties share a layout: a listener list, then a change counter at
`+0x18`, then the value (an `int` at `+0x1c`, a `bool` at `+0x1b`). A setter compares the
value, stores it, bumps the counter and calls each listener. That's what makes the UI and the
rest of MPC follow, so set values through a setter, never by writing memory. The compiler keeps
separate copies of a setter per property type; any copy with the same shape notifies listeners
the same way.

When the property isn't what you need, look for the controller that owns it. The Q-Link mode
property can be set, but the Q-Links only follow `QLinkModeController::setMode`.

**5. Find the object at run time.** Hook a function that's handed the object, and keep the
pointer. Check the return address, so only the caller you expect counts. The Q-Link mode setter
is shared by many properties; only calls from the controller's own code mark the right one. The
settings loader runs at start-up and hands over `ControlAssignmentProperties`.

**6. Prove it on the device.** Do the thing by hand on the MPC (or through
[MPC Remote](https://github.com/jacob-sabella/mpc-addin-remote)'s `/tap`, `/button` and
`/screen.png`) while the add-in logs memory around the object before and after (a dev-only
peek command), then diff. That's how LEARN's on/off turned out to be a single byte at `+0x53`,
and how a wrong guess was caught: `CurrentLearnMode` looked like LEARN on/off but is the Add box.
Also ask someone at the MPC to try each control while you watch the log.

**7. Call it, and check the screen.** Call the setter or controller function on MPC's main thread,
then look: does the MPC's own UI show it? A screenshot after the call is the test.

**8. Write it down.** Add the address, the expected first four instruction words and the
offsets to the build's profile, a catalog entry with its evidence, and a regression test.

## Hooking rules

- **Check before patching.** Compare the first four instruction words with the profile's; refuse
  on any difference, and on any other build.
- **The patch:** the first 16 bytes become `ldr x16, #8; br x16; .quad hook`. A trampoline runs
  the four original instructions and jumps back to `fn + 16`; an `adrp` among them is rewritten
  as a literal load of the page it computes. (The 3.11 binary has no BTI note, so no landing pads
  are needed.)
- **Flush the caches** after writing code (`dc cvau`, `dsb ish`, `ic ivau`, `dsb ish`, `isb`):
  there's no `__clear_cache` to link against in the MPC.
- **Patch in the library's constructor,** before MPC starts its threads.
- **Call MPC's functions on its main thread** ("MPC 3 Main", the JUCE message thread, whose tid is
  the pid). Called from elsewhere (inside libinput's `read`, say), the UI may not follow, and MPC
  can crash later.

## Device safety

- **Never overwrite a loaded library.** `scp` over `panel.so` while MPC runs crashes it; copy to
  a new name and rename it into place.
- **Crash recovery switches off every beta enhancement.** Turn them back on in Preferences, or
  edit `/data/Settings/MPC/MPC.settings` with the app stopped (`systemctl stop acvs`). MPC writes
  its settings only on a clean exit.
- **`systemctl restart acvs` loses the open project and unsaved settings.** Save first.
- **Logs:** `journalctl -u acvs` (volatile; it's gone after a reboot).

## Worked examples

**Q-Link mode (all 15, instantly).** Strings for the mode names led to `QLinkModeController`. Its
`setMode(this, const int *)` guards Step Sequencer and drives the Q-Links. The property setter is
hooked to read every change; the controller's calls at project load reveal which property is
the mode. Setting the property directly didn't move the Q-Links, which is why it calls the
controller. It also has to run at the top of the main loop, through an eventfd in the main
thread's `poll` set.

**The step sequencer's bar.** The Lua binding `stepSequencerControl` lists an `EditBar` member
but exposes nothing usable. The on-screen notice "Editing bar N, page M" was the way in: its
formatter reads the bar, page and steps per bar from the step sequencer, so hooking it gives the
object, and the fields can be read whenever the page needs them.

**Q-Link LEARN.** The settings key `CurrentLearnMode` and its setter were found first, and
setting it seemed to work, but the LEARN button didn't light. Tapping LEARN on the MPC while
diffing the object showed one byte changing, a `bool` property just before it. Ticking each box
in LEARN's menu mapped the rest: `CurrentLearnMode` is the Add box, `LearnRange` the Range box,
`LearnBehaviour` Toggle or Trigger.
