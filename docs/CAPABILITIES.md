# What Speakeasy gives you

Everything an add-in, script or person on the MPC can use once Speakeasy is installed. Each row is a command or event on the local
socket (`/run/speakeasy.sock`, [PROTOCOL.md](PROTOCOL.md)); the `speakeasy` command line in the add-in's folder sends the same
commands (`/data/mpc-addins/speakeasy/speakeasy qlink mode pan`).

**Where it works:**
- **3.11 Live III:** an MPC Live III on MPC OS 3.11 (build 20261129170449), the tested combination.
- **Other builds:** any other firmware or device. These observe only unless `untested_firmware=1` is set in `speakeasy.conf`, and MPC's own functions are never called there.

How each one works, with addresses and evidence: [../CATALOG.md](../CATALOG.md).

## Reading the MPC

| What | Command / event | 3.11 Live III | Other builds | How |
|---|---|---|---|---|
| Runtime state: build, device, what's available | `status` | ✓ | ✓ | |
| The Q-Link bank (1-4) | `status`, event `bank` | ✓ | ✓ | the app's bank LED writes |
| The Q-Link mode, exact, on every change | `status`, event `mode` | ✓ | from overlay taps only (`exact: false`) | MPC's own mode setter, hooked |
| Q-Link LEARN and its boxes (Add, Range, Toggle/Trigger) | `status`, event `learn` | ✓ | | MPC's learn properties |
| The step sequencer's edited bar, its page, pages per bar | `status`, event `step_seq` | ✓ | | MPC's "Editing bar" notice, hooked |
| The last Q-Link knob touched (bank, knob) | `status`, event `knob` | ✓ | ✓ | knob touch notes |
| Front-panel buttons, as pressed (real or injected) | event `button` | ✓ | ✓ | the panel's input |
| Front-panel controller messages | event `cc` | ✓ | ✓ | the panel's input |
| LED updates the app sends the panel | event `led` | ✓ | ✓ | the panel's output |
| Touches on the screen | event `touch` | ✓ | ✓ | the touchscreen's input |

## Doing things

| What | Command | 3.11 Live III | Other builds (`untested_firmware=1`) | How |
|---|---|---|---|---|
| Press, hold or release a panel button | `press` / `hold` / `release <button>` | ✓ | ✓ | MIDI injected into the app's panel reads |
| Select a Q-Link bank: 1-4, next, previous | `qlink bank <1-4\|next\|prev>` | ✓ | ✓ | Q-Link (Shift + Q-Link) presses until the bank LED follows |
| Select a Q-Link mode: all 15, at once, no overlay | `qlink mode <name\|1-15>` | ✓ | | MPC's `QLinkModeController::setMode`, on its main thread |
| Select a Q-Link mode through its mode button | `qlink mode project1\|project2\|track\|padscene\|padparam\|screen` | (direct instead) | ✓ | the shared-table mode notes |
| Select any other mode through the overlay | `qlink mode <name>` | (direct instead) | ✓ with the touchscreen; best with a `hint popup` | hold Q-Link, tap the tile, release |
| Touch, turn and let go of a Q-Link knob | `knob touch`, `knob turn <bank> <knob> <steps>`, `knob release` | ✓ | ✓ | knob touch notes and relative CCs; the bank is selected first |
| Tap, or touch and hold, the screen | `tap <x> <y>`, `touch down <x> <y>`, `touch up` | ✓ | ✓ | input events through libinput's own epoll set |
| Step sequencer: the bar before or after | `stepseq prev\|next` | ✓ | ✓ | the Previous and Next buttons |
| Q-Link LEARN on and off; MPC's LEARN button follows | `learn on\|off` | ✓ | | MPC's LEARN property, set with its own setter |
| LEARN's boxes: Add, Range, Toggle or Trigger | `learn add\|range on\|off`, `learn behaviour none\|toggle\|trigger` | ✓ | | MPC's learn properties |
| Tell Speakeasy which popup is open | `hint popup <name\|none>` | ✓ | ✓ | from a client that knows (a controller script) |
| Raw MIDI into the panel (development) | `raw <hex>` with `dev=1` | ✓ | ✓ | |

Panel button names (Live III): `qlink`, `shift`, `step_prev`, `step_next`, `bar_back`, `bar_forward`, `mode_project`, `mode_track`,
`mode_padscene`, `mode_padparam`, `mode_screen`, `knob1`-`knob4`, or any note as `note:<0-127>`.

Q-Link mode names: `volume`, `send1`, `send3`, `project1`, `track`, `padscene`, `midi`, `stepseq`, `pan`, `send2`, `send4`,
`project2`, `trackfx`, `padparam`, `screen` (1-15 in that order: the overlay's tiles).

## Not here: use the controller API

Speakeasy doesn't do what Akai's controller scripts (Lua) already can: Q-Link values (`Twist`, `SetValue`), touching a Q-Link
(`Touch`), changing screens (`engineMode.RequestModeChange`), popups (`ShowInfoPopup`), track mute and solo (`tracks.SetMute`),
transport (`sequencer.Play`, `Stop`, ...). If the controller API gains something Speakeasy does, Speakeasy drops it and points here.

## Settings

`/data/mpc-addins/speakeasy/speakeasy.conf`, read when the MPC app starts:

| Setting | Default | What it does |
|---|---|---|
| `control` | `1` | `0`: observe only. Status and events work; nothing is pressed, tapped or set. |
| `untested_firmware` | `0` | `1`: press and tap on firmware or devices Speakeasy wasn't tested on. MPC's functions are still never called there. |
| `dev` | `0` | `1`: development commands (`raw`, timing). |
