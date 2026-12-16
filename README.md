# MPC Speakeasy

**Speak easy to your MPC.**

Speakeasy is the back room of the MPC: one shared runtime that does what Akai's controller API
doesn't allow yet. It presses the front panel's buttons, taps the touchscreen, and calls the MPC
app's own functions by address. Behind one door, with a doorman, house rules and nobody fighting
in the street.

> Pre-alpha. Today this is a plan and a catalog. The code still lives in
> [MPC Sidekick](https://github.com/jhirn/mpc-sidekick)'s `addin/panel.c`, and moves here next.

## Why

Add-ins that want more than the controller API all end up doing the same thing: an LD_PRELOAD
library inside the MPC process, hooking the front panel and the touchscreen, and lately patching
the MPC binary at addresses that change with every firmware. Sidekick does it. MPC Remote does
it. OXI 16 wants to. Each copy:

- hooks the same calls on the same devices inside one process, so two add-ins can fight over the
  same events;
- keeps its own button maps, tile positions and function addresses;
- has to be re-verified on every MPC OS update.

Speakeasy is one place for all of that. Add-ins become its clients: they ask for a verb ("set the
Q-Link mode to Pan", "press Shift", "turn LEARN on") and never touch the hack underneath.

## House rules

1. **One owner of the hooks.** Only Speakeasy wraps the panel, touchscreen and MPC functions.
   Clients talk to it over a socket, in any language.
2. **Verbs, not hacks.** Clients ask for what they want, never how. When Akai ships a real API
   for something, Speakeasy swaps its insides and no client changes.
3. **The doorman checks every build.** Each firmware build gets a profile: its button map, its
   tile positions, its function addresses, and the instructions expected at each address.
   Nothing is patched or injected on a build without a profile, or where the code isn't what the
   profile expects. Unknown firmware is turned away at the door, and clients get "not available"
   instead of a crash.
4. **MPC's own functions, on MPC's own thread.** Calls into the app run at the top of its main
   loop, where its own code runs, never from a hook in the middle of something else.
5. **Hack only what the API can't do.** Q-Link values, popups, screen changes and track mutes
   have official routes; use them. Speakeasy is for the rest.
6. **Event-driven.** Clients subscribe to what they care about (button, LED, touch, Q-Link mode,
   learn state, the step sequencer's bar) instead of polling.
7. **Tested on the device.** Every verb has a regression test that runs against a real MPC
   (Sidekick's `mpc:test` is the start), and a release lists the builds it was tested on.

## Shape

```
  MPC app process
  ┌──────────────────────────────────────────────┐
  │  speakeasy.so (LD_PRELOAD, an Open MPC add-in) │
  │   panel hooks · touch hooks · function hooks   │
  │   per-build profiles · main-thread dispatcher  │
  └───────────────┬──────────────────────────────┘
                  │ /run/speakeasy.sock  (commands in, events out)
     ┌────────────┼──────────────┬─────────────────┐
  Sidekick     OXI 16       MPC Remote        your add-in
  (relay)                   (buttons, taps)
```

- **Installed as an add-in** through Open MPC; clients declare it in `depends`
  (`speakeasy>=1.0.0`) and the installers bring it along.
- **Local only.** The socket stays on the MPC. Anything that faces the network (a web page, a
  remote) goes through its own add-in, behind [MPC Gateway](https://github.com/jacob-sabella/mpc-addin-gateway).

## What it can do

[CATALOG.md](CATALOG.md): every capability, how it's done today, on which builds, and what we
plan to take over from other add-ons.

## Firmware

| Device | MPC OS | Build | Status |
|---|---|---|---|
| MPC Live III (ACVG) | 3.11 | 20261129170449 | All of the catalog's "today" column (in Sidekick) |

## Roadmap

1. **Extract** Sidekick's `panel.c` into `speakeasy.so`: hooks, the main-thread dispatcher, the
   3.11 profile. Sidekick becomes the first client.
2. **The socket API:** commands and events, a small client library in C and Go, and a CLI for
   poking at it (`speakeasy press shift`).
3. **Profiles as data,** not code: one file per build, with addresses, expected instructions and
   button maps, so a new firmware is a new profile and a test run.
4. **Bring in the others:** OXI 16's Q-Link mode switching, MPC Remote's buttons and taps, and
   their button maps merged into one per model.
5. **Ask Akai** for the real thing: Q-Link mode and bank with change events, Learn, and the
   step sequencer's bar. Every verb Akai ships is one less hack here.

## Disclaimer

Speakeasy patches a running MPC app in memory. It's tested, gated per firmware build and refuses
anything it doesn't recognise, but it is still unsanctioned. Use it at your own risk, back up your
projects, and don't ask Akai for support with it installed. Not affiliated with Akai Professional
or inMusic.
