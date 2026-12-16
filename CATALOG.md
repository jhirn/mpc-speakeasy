# Catalog

What Speakeasy can do, how, and on which builds. Three lists:

1. **[Working today](#1-working-today):** in `src/`, ported from MPC Sidekick's add-in.
2. **[Being worked out](#2-being-worked-out).**
3. **[From other add-ons](#3-from-other-add-ons):** what we plan to take over from other add-ons,
   so they can become clients.

Plus what's **[out of scope](#4-out-of-scope-official-routes-exist)** because an official route
exists.

Evidence tags: **[dv]** verified on our device (Live III, MPC OS 3.11, in Sidekick's add-in), **[ci]** verified by this
repository's tests, **[xv]** verified by another project (credited), **[p0]** not verified yet.

Addresses are the MPC binary's for build `20261129170449` (MPC OS 3.11): the virtual address in
the running app, with the Ghidra address (+0x100000) in brackets.

---

## 1. Working today

### Front panel (every build with a panel map)

The panel is a MIDI device (`/dev/snd/midiC0D0`) the MPC app opens exclusively. Speakeasy wraps
the app's `read`/`write`/`poll`/`epoll` on it: it reads what the panel sends and what the app
writes back, and injects messages as if the panel sent them.

| Verb | How | Live III map | |
|---|---|---|---|
| **Press / hold / release a button** | Inject note on/off into the app's reads | Q-Link `0x00`, Shift `0x31`, Previous `0x6D`, Next `0x6C`, Bar back `0x47`, Bar forward `0x48` | [dv] |
| **Q-Link mode buttons** | The control-surface notes in Akai's shared table; no current MPC has the buttons, every firmware takes them | Project 1/2 `0x3B` (press twice for 2), Track `0x3C`, Pad Scene `0x3D`, Pad Param `0x3E`, Screen `0x3F` | [dv] |
| **Q-Link bank: next, previous, 1-4** | Press Q-Link (Shift + Q-Link for previous) until the bank LEDs show the bank | | [dv] |
| **Read the Q-Link bank** | The app's LED writes | CC `0x5A`-`0x5D`: non-zero is the active bank | [dv] |
| **Touch and turn a Q-Link knob** | Touch note, then relative CCs, then release after a pause | Touch `0x54`+k, turn CC `0x10`+k (k = 0-3, top to bottom) | [dv] |
| **Button and knob events** | What the app reads from the panel, real and injected | Q-Link button held, the last knob touched (with its bank) | [dv] |
| **Step sequencer: bar back / forward** | Previous / Next | `0x6D` / `0x6C` | [dv] |

### Touchscreen

| Verb | How | | |
|---|---|---|---|
| **Tap at x, y** | Queue evdev events; an eventfd added to libinput's epoll set under the touchscreen's registration wakes it to read them | | [dv] |
| **Touch events** | Wrap `read()` on the touchscreen's evdev fd (found by its ABS_MT axes) | | [dv] |
| **Q-Link mode by overlay** (fallback, any build with tile positions) | Hold Q-Link, tap the mode's tile once the overlay is up, release; at least 2 s between switches | Tiles: x = 303 + 207·col, y = 1782 (top row, 8 tiles) / 1332 (7 tiles) | [dv] |

### MPC's own functions (per build: 3.11 `20261129170449`)

Each is gated: the build must match and the function must start with the expected instructions.
Hooks replace a function's first 16 bytes with a jump (`ldr x16, #8; br x16; .quad hook`); a
trampoline runs the original 4 instructions (an `adrp` rewritten as a literal load) and jumps back.

| Verb | How | Address | |
|---|---|---|---|
| **Q-Link mode: set** (all 15, instantly, no overlay) | Call `QLinkModeController::setMode(this, &mode)` on the main thread | `0x1e63960` [`0x1f63960`] | [dv] |
| **Q-Link mode: read, and every change** | Hook `Property<QLinkMode>::set`; the controller's own calls at project load reveal the property (controller + `0x68`, value at + `0x50`) | `0x1e25880` [`0x1f25880`]; controller code `0x1e639e0`-`0x1e63cd8` | [dv] |
| **Step sequencer: the bar being edited, its page, pages per bar** | Hook MPC's "Editing bar N, page M" notice, which is handed the step sequencer: bar at + `0x160`, page at + `0x10b70`, steps per bar at + `0x138`, bar span at + `0x1b8` | `0x2113890` [`0x2213890`] | [dv] |
| **Q-Link LEARN: on / off, and every change** | A bool property at `ControlAssignmentProperties` + `0x38` (value at + `0x53`); set with MPC's bool property setter, so the LEARN button and its listeners follow | setter `0x14e2700` [`0x15e2700`] | [dv] |
| **LEARN's Add box** | `CurrentLearnMode` at + `0x58`: 0 Add, 1 not | int setter `0x1e28320` [`0x1f28320`], hooked; the settings loader `0x1e27c40` [`0x1f27c40`] reveals the object | [dv] |
| **LEARN's Range box** | `LearnRange`, a bool at + `0x78` | bool setter, as LEARN | [dv] |
| **LEARN's Toggle / Trigger boxes** | `LearnBehaviour` at + `0x98`: 0 neither, 1 Toggle, 2 Trigger | `0x1e28480` [`0x1f28480`] | [dv] |
| **Run on the main thread** | MPC's main thread ("MPC 3 Main", the JUCE message thread, tid = pid) waits in `poll()`; an eventfd in its poll set wakes it, and queued calls run at the top of its loop | | [dv] |

### Plumbing

| Piece | |
|---|---|
| Per-build gate: `/etc/version`, product code (`/proc/device-tree/inmusic,product-code`), and the expected instruction words at each address | [dv] |
| Cache maintenance after patching (`dc cvau` / `ic ivau`; no compiler-rt in the MPC) | [dv] |
| Never `scp` over a loaded library: replace it by rename (overwriting crashes the MPC) | [dv] |
| The local socket: commands in, replies and subscribed events out ([docs/PROTOCOL.md](docs/PROTOCOL.md)). Hooks only append events to a ring; the server thread sends them, so MPC's threads never wait on a client. | [ci] |
| Only the wrapped libc calls are exported (built with hidden visibility), so no internal name stands in for one of MPC's | [ci] |

---

## 2. Being worked out

| Capability | What we know | |
|---|---|---|
| **MOMENTARY** (On release: Go to minimum / Go to previous; both off disables it) | Not in `ControlAssignmentProperties`; probably per Q-Link or per assignment. | [p0] |
| **Q-Link Edit's MODE dropdown following a mode change** | The dropdown writes the same property `setMode` does, but doesn't redraw when it changes from elsewhere. Reopening Q-Link Edit may refresh it. | [p0] |
| **A Q-Link's assignments** (what a macro controls: track, parameter, value; delete one) | Kept per Q-Link in the project-mode assignments; the Q-Link Edit list builds its rows from them. | [p0] |
| **Pad mute state, and setting it** | No Lua API (only the Pad Mute settings). Needs the pad mute property and its setter. | [p0] |
| **Pressing buttons without hooking the panel** | MPC Remote sends button notes on an ALSA port of its own; if the app accepts them there, no panel hook is needed for presses. | [p0] |

---

## 3. From other add-ons

The same capabilities exist in several add-ons, each with its own hooks and maps. The plan is to
take the best of each into Speakeasy, so those add-ons can become thin clients. Nothing here is
taken without asking the author.

| Add-on | What it does that belongs here | What Speakeasy would take | |
|---|---|---|---|
| [MPC Remote](https://github.com/jacob-sabella/mpc-addin-remote) (jacob-sabella) | `surface.c`: panel injection at the libasound level (`snd_rawmidi_*`), only at MIDI message boundaries, with a read-only tap of the hardware stream; finds the port by name | Its boundary check, and libasound-level hooks as an alternative to syscall wrapping | [xv] |
| | `touch.c`: taps by writing to the touchscreen's evdev node | A simpler tap route than the epoll one; compare both | [xv] |
| | `capture.c`: screen capture from the DRM scanout (the framebuffer is blank on the Live III) | A `screen` verb for remotes | [xv] |
| | `buttons.c`: a Live III button map, and teaching new buttons (`buttons.conf`); `/button`, `/turn`, `/tap` | One button map per model, kept here; Remote's endpoints as a client | [xv] |
| | `next_sym()`: finds the next `dlsym` with `dlvsym`, robust when another add-in exports `dlsym` | Adopt it: Speakeasy has the same weakness | [xv] |
| [MPC Commander](https://github.com/jacob-sabella/mpc-addin-commander) (jacob-sabella) | Per-device knob profiles | Merge into the per-model maps | [xv] |
| [OXI E16](https://github.com/JoeKays/mpc-oxi-e16) (JoeKays) | Wants Q-Link mode switching; documents API limits (bound Q-Link functions, the popup guard) | Its mode switching becomes a client of `qlink mode` | [xv] |
| [MPC Gateway](https://github.com/jacob-sabella/mpc-addin-gateway) (jacob-sabella) | One HTTPS address and password for every add-in's page | Nothing: Speakeasy stays local, and Gateway fronts anything that faces the network | [xv] |
| Akai's controller-mode MIDI maps (MIT) | Per-model button and LED maps for every MPC and Force, including the shared table the Q-Link mode notes come from | The source for the per-model maps | [xv] |
| Akai's Remote Screen protocol (TCP 7447) | Official touch input and screen sharing | A tap route that needs no touchscreen hook, where Remote Screen is on | [dv] |
| MIDIMouse, Skipback, MJX Twister, πRemote | Button presses, button events (teach a button), LED mirroring | Clients of `press`, button events and LED events | [p0] |

---

## 4. Out of scope: official routes exist

Speakeasy doesn't do these; the controller API (Lua) does, and clients should use it. If the API
gains something Speakeasy does, Speakeasy drops it.

- Q-Link values and turning them (`Twist`, `SetValue`, or a MIDI port bound to the Q-Links).
- Touching a Q-Link (`qlink.Touch()`).
- Screen changes (`engineMode.RequestModeChange(name)`), and so a "back" button.
- Popups (`ui.popups.ShowInfoPopup`).
- Track mute and solo (`tracks.SetMute` / `GetMute` / `SetSolo`, by track name).
- Transport (`sequencer.Play`, `Stop`, `BarBack`, `BarForward`, ...).
