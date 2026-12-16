<p align="center"><img src="docs/speakeasy.png" alt="A smoky back-room bar at night: a bartender pours from the private reserve for an MPC, a Midi Fighter Twister and an OXI E16 at the bar, under posters for free Q-Links and wanted private functions"></p>

# MPC Speakeasy

A shared runtime for MPC add-ins that need more than Akai's controller API offers: pressing
front-panel buttons, tapping the touchscreen, and calling the MPC app's own functions directly.
One add-in owns those hooks; other add-ins use it instead of carrying their own.

> Pre-alpha. The code still lives in [MPC Sidekick](https://github.com/jhirn/mpc-sidekick)'s
> `addin/panel.c` and moves here next.

## What it does today

Working on an MPC Live III with MPC OS 3.11 (build `20261129170449`), in Sidekick:

- **Q-Link mode, set directly.** All 15 modes switch instantly by calling MPC's own
  `QLinkModeController::setMode` on its main thread: no overlay, no held Q-Link button. Every
  mode change, from anywhere, is reported.
- **Q-Link Learn.** LEARN on and off, and its Add, Range, Toggle and Trigger options, set
  directly. The MPC's own LEARN button follows, and changes made on the MPC are reported.
- **The step sequencer's bar.** The bar being edited, its page and pages per bar, read from MPC.
- **Front-panel buttons.** Press, hold and release any button the panel map knows (Q-Link,
  Shift, the Q-Link mode buttons, step sequencer Previous and Next, ...), touch and turn Q-Link
  knobs, and read the Q-Link bank from its LEDs.
- **Touchscreen taps.** Inject taps and watch touches; used to pick a Q-Link mode from the
  overlay on builds without a direct route.

Details, addresses and evidence for each: [CATALOG.md](CATALOG.md).

## Why

Add-ins that go beyond the controller API all end up doing the same thing: an LD_PRELOAD library
inside the MPC process that hooks the front panel and touchscreen, and increasingly patches the
MPC binary at addresses that change with every firmware. Sidekick does it, MPC Remote does it,
OXI 16 wants to. Each copy hooks the same calls on the same devices in one process, keeps its own
button maps and addresses, and has to be re-verified on every MPC OS update. Two of them
installed together can conflict.

Speakeasy is one implementation of all of that, shared. Add-ins ask it for an action ("set the
Q-Link mode to Pan", "press Shift", "turn LEARN on") and never touch the mechanism.

## Principles

1. **One owner of the hooks.** Only Speakeasy wraps the panel, the touchscreen and MPC's
   functions. Clients talk to it over a local socket, in any language.
2. **Actions, not mechanisms.** Clients ask for what they want, not how it's done, so the
   implementation can change underneath them.
3. **Gated per build.** Each firmware build has a profile: button map, tile positions, function
   addresses, and the instructions expected at each address. Nothing is injected or patched
   without a matching profile; an unknown build gets "not available", never a guess.
4. **MPC's functions on MPC's thread.** Calls into the app run at the top of its main loop.
5. **Nothing that Lua already does.** Q-Link values, popups, screen changes, track mutes and
   transport have official controller-script routes. Speakeasy doesn't reimplement them.
6. **Events, not polling.** Clients subscribe to button, LED, touch, Q-Link mode and learn
   changes.
7. **Tested on hardware.** Every action has a regression test against a real MPC, and each
   release lists the builds it was tested on.

## Shape

```
  MPC app process
  ┌────────────────────────────────────────────┐
  │  speakeasy.so  (LD_PRELOAD, Open MPC add-in) │
  │  panel, touch and function hooks             │
  │  per-build profiles, main-thread dispatcher  │
  └──────────────────┬─────────────────────────┘
                     │  /run/speakeasy.sock (commands in, events out)
        ┌────────────┼──────────────┬──────────────┐
     Sidekick      OXI 16       MPC Remote      your add-in
```

- Installed as an Open MPC add-in; clients declare it in `depends` (`speakeasy>=1.0.0`) and
  installers bring it along.
- The socket is local to the MPC. Anything network-facing goes through its own add-in, behind
  [MPC Gateway](https://github.com/jacob-sabella/mpc-addin-gateway).

## Roadmap

- **Extract** Sidekick's `panel.c` into `speakeasy.so`, with the socket API, a small C and Go
  client library, and a CLI. Sidekick becomes the first client.
- **Comprehensive regression tests:** every action and event, run against a real MPC per build,
  plus unit tests for profile parsing and the socket protocol that run anywhere.
- **CI builds with attestation,** meeting the Open MPC trust chain proposal: reproducible builds
  in GitHub Actions, build provenance attested for every release artifact, and checksums the
  catalog verifies before install.
- **Profiles as data,** one file per firmware build, so a new firmware means a new profile and a
  test run rather than code changes.
- **Better implementations, transparently.** When a better route is found (an official API from
  Akai, a less intrusive hook, someone else's technique), Speakeasy switches to it behind the same
  action. Clients don't change.
- **Only what Lua can't do.** If the controller API gains something Speakeasy does, Speakeasy
  stops doing it and points clients to the API.
- **Other add-ins as clients:** OXI 16's Q-Link mode switching, MPC Remote's buttons and taps,
  and one button map per model instead of one per add-in.

## Contributing

Finding the functions and data structures behind a feature is most of the work. The process
that has worked so far, with the scripts: [docs/REVERSE-ENGINEERING.md](docs/REVERSE-ENGINEERING.md).

## Disclaimer

Speakeasy patches a running MPC app in memory. It's tested and gated per firmware build, but it is
unsanctioned. Use it at your own risk and back up your projects. Not affiliated with Akai
Professional or inMusic.
