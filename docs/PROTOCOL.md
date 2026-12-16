# The protocol

Speakeasy listens on a Unix-domain socket, `/run/speakeasy.sock`, on the MPC only: it opens no network port. Anything that faces the
network (a web page, a remote) is a client that runs on the MPC and puts its own front on it, ideally behind
[MPC Gateway](https://github.com/jacob-sabella/mpc-addin-gateway).

Text, one line each way:

```
> qlink mode pan
< ok {"mode":9,"name":"pan","route":"direct"}
> qlink bank 7
< err bank: expects 1-4, next or prev
```

- **A command** is one line, at most 511 bytes.
- **A reply** is one line: `ok`, `ok <json>`, or `err <message>`. Commands on one connection run in order, each reply before the next command is read.
- **Several clients** can be connected at once (16), each with its own subscriptions.
- **Blocking commands:** some wait for the MPC to follow, so their reply can take up to about two seconds. These are a bank change, which waits for the bank LED, and a mode change through the overlay.

## Events

`subscribe <topic> ...` (or `subscribe all`) adds topics to the connection; `unsubscribe` drops them all. Events arrive as lines
between replies:

```
event bank {"bank":3}
event mode {"mode":9,"name":"pan","exact":true}
event learn {"on":true,"add":true,"range":false,"behaviour":"none"}
event step_seq {"bar":2,"page":1,"pages":1}
event knob {"bank":3,"knob":2,"touches":14}
event button {"note":49,"name":"shift","on":true}
event cc {"cc":16,"value":1}
event led {"cc":90,"value":127}
event touch {"x":1342,"y":1782,"down":true}
```

A client reads every line and treats `event ...` lines apart from replies. The `knob` event's `touches` counts every touch, so a
second touch of the same knob is seen too. Events are dropped, not queued without end, when a client doesn't read.

## Commands

| Command | Reply payload |
|---|---|
| `version` | `{"version":"0.1.0"}` |
| `status` | the state (below) |
| `help` | the command list, as text |
| `press <button>`, `hold <button>`, `release <button>` | |
| `qlink bank <1-4\|next\|prev>` | `{"bank":3}` |
| `qlink mode <name\|1-15>` | `{"mode":9,"name":"pan","route":"direct\|button\|overlay"}` |
| `knob touch <1-4>`, `knob release` | |
| `knob turn <bank 1-4> <knob 1-4> <steps -127..127>` | |
| `tap <x> <y>`, `touch down <x> <y>`, `touch up` | |
| `stepseq next\|prev` | |
| `learn on\|off` | |
| `learn add on\|off`, `learn range on\|off`, `learn behaviour none\|toggle\|trigger` | |
| `hint popup <name\|none>` | |
| `subscribe <topics\|all>`, `unsubscribe` | `{"topics":["bank",...]}` |
| `raw <hex bytes>` (`dev=1`) | `{"queued":3}` |

Buttons, mode names and where each command works: [CAPABILITIES.md](CAPABILITIES.md).

## Status

```json
{
  "version": "0.1.0", "firmware": "20261129170449", "os": "3.11", "device": "ACVG", "tested": true, "control": true,
  "panel": {"found": true, "inject": true}, "touchscreen": true,
  "direct": {"qlink_mode": true, "learn": true, "step_seq": true},
  "bank": 1, "mode": {"mode": 15, "name": "screen", "exact": true},
  "learn": {"on": false, "add": true, "range": false, "behaviour": "none"},
  "step_seq": {"bar": 1, "page": 1, "pages": 1}, "knob": {"bank": 1, "knob": 2, "touches": 3},
  "counters": {"reads": 1204, "writes": 388, "injected": 42, "delivered": 42}
}
```

- **`os`:** the MPC OS version of a build Speakeasy has a profile for, or `null`.
- **`tested`:** this build and device are the tested ones.
- **`panel.inject`:** the gate is open. Control is on, the build is tested (or `untested_firmware=1`), and the panel has been found.
- **`direct`:** which of MPC's own functions are available right now:
  - `qlink_mode` once a project has loaded;
  - `learn` once MPC's settings have loaded;
  - `step_seq` once its first "Editing bar" notice has appeared.
- **`null`:** a value not known yet.

## Clients

- **Go:** `github.com/jhirn/mpc-speakeasy/client` (`Dial`, `Do`, `Status`, `Subscribe`, `Events`).
- **The `speakeasy` command line**, in the add-in's folder:
  - `speakeasy status`;
  - `speakeasy watch [topics]`;
  - `speakeasy <any command>`.
- **Anything else** that can open a Unix socket: `socat - UNIX-CONNECT:/run/speakeasy.sock`.
