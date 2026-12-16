<p align="center"><img src="docs/speakeasy.png" alt="A smoky back-room bar at night: a bartender pours from the private reserve for an MPC, a Midi Fighter Twister and an OXI E16 at the bar, under posters for free Q-Links and wanted private functions"></p>

# MPC Speakeasy

A shared runtime for MPC add-ins that need more than Akai's controller API offers: pressing
front-panel buttons, tapping the touchscreen, and calling the MPC app's own functions directly.
One add-in owns those hooks; other add-ins use it instead of carrying their own.

> 0.1.0, not released yet. Ported from [MPC Sidekick](https://github.com/jhirn/mpc-sidekick)'s
> add-in, where it ran on a Live III; this standalone build is tested in CI (a fake MPC on Linux) and
> has its emulator scenarios written, but hasn't run on a device yet.

## What it does today

On an MPC Live III with MPC OS 3.11 (build `20261129170449`):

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

Every command and event, and where each works: [docs/CAPABILITIES.md](docs/CAPABILITIES.md).
How each is done, with addresses and evidence: [CATALOG.md](CATALOG.md).

## Using it

Install the release zip like any Open MPC add-in (its `install.sh`, or the Plugin Manager). Then, on the MPC:

```sh
/data/mpc-addins/speakeasy/speakeasy status            # what it found: build, device, what's available
/data/mpc-addins/speakeasy/speakeasy qlink mode pan    # any command
/data/mpc-addins/speakeasy/speakeasy watch mode learn  # events as they happen
```

An add-in talks to the socket, `/run/speakeasy.sock`, in any language: one line per command, one per reply, events for the topics
it subscribes to ([docs/PROTOCOL.md](docs/PROTOCOL.md)). Go has a client package: `github.com/jhirn/mpc-speakeasy/client`.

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

- **Done:** Sidekick's `panel.c` extracted into `speakeasy.so`, with the socket API, a Go client
  and a CLI. Next, Sidekick becomes its first client.
- **The emulator tests running:** `compat/` holds Speakeasy's scenarios for
  [open-mpc/mpc-compat-tests](https://github.com/open-mpc/mpc-compat-tests) (install, MPC OS 3.11's
  direct functions, observe-only elsewhere, removal). They need the harness's firmware access to run.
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

```sh
mise run build              # speakeasy.so and the speakeasy client for the MPC, into dist/
mise run test               # unit and Go tests here; the integration tests too on Linux
mise run release            # the Open MPC add-in zip, checked as the catalog checks it
COMPAT=../mpc-compat-tests compat/run.sh -i mpc-g2-3110   # the emulator scenarios
```

The code: `src/panel.c` (the panel and touchscreen hooks), `src/patch.c` (code patching and the main thread), `src/mpc311.c`
(MPC OS 3.11's functions), `src/actions.c` (the commands), `src/server.c` (the socket), `src/logic.c` (the pure parts, unit-tested).

Finding the functions and data structures behind a feature is most of the work. The process
that has worked so far, with the scripts: [docs/REVERSE-ENGINEERING.md](docs/REVERSE-ENGINEERING.md).

## Disclaimer

Speakeasy patches a running MPC app in memory. It's tested and gated per firmware build, but it is
unsanctioned. Use it at your own risk and back up your projects. Not affiliated with Akai
Professional or inMusic.
