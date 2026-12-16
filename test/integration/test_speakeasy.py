"""Integration tests (Linux): speakeasy.so preloaded into a fake MPC (fake_mpc.c), driven over its socket.

    python3 test/integration/test_speakeasy.py build/host    # mise run test:integration

Each case starts a fresh fake MPC with a fake /etc/version and product code, and checks what the
"app" read from its panel, what Speakeasy reports, and the events it sends.
"""
import json, os, socket, subprocess, sys, tempfile, time

BUILD = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "build/host")
SO, EXE = os.path.join(BUILD, "speakeasy.so"), os.path.join(BUILD, "MPC")
MPC311 = "20261129170449"
failures, checks = [], 0


def check(ok, what):
    global checks
    checks += 1
    print(("  ok    " if ok else "  FAIL  ") + what)
    if not ok:
        failures.append(what)
    return ok


class Fake:
    """A fake MPC with Speakeasy preloaded, in a temp folder of its own."""

    def __init__(self, build=MPC311, device="ACVG", conf=""):
        self.dir = tempfile.mkdtemp(prefix="speakeasy-")
        for path, text in (("etc/version", build + "\n"), ("proc/device-tree/inmusic,product-code", device)):
            os.makedirs(os.path.join(self.dir, os.path.dirname(path)), exist_ok=True)
            open(os.path.join(self.dir, path), "w").write(text)
        # speakeasy.conf sits next to the library: a copy per case
        self.lib = os.path.join(self.dir, "lib")
        os.makedirs(self.lib)
        subprocess.run(["cp", SO, self.lib], check=True)
        open(os.path.join(self.lib, "speakeasy.conf"), "w").write(conf)
        self.sock, self.log = os.path.join(self.dir, "speakeasy.sock"), os.path.join(self.dir, "fake.log")
        env = dict(os.environ, LD_PRELOAD=os.path.join(self.lib, "speakeasy.so"), SPEAKEASY_ROOT=self.dir,
                   SPEAKEASY_EXE=EXE, SPEAKEASY_PANEL=os.path.join(self.dir, "midiC"), SPEAKEASY_SOCKET=self.sock,
                   FAKE_LOG=self.log)
        self.err = open(os.path.join(self.dir, "stderr.txt"), "w")
        self.proc = subprocess.Popen([EXE], env=env, stderr=self.err)
        for _ in range(100):
            if os.path.exists(self.sock):
                break
            time.sleep(0.05)
        self.c = self.connect()

    def connect(self):
        s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        s.settimeout(5)
        s.connect(self.sock)
        return Conn(s)

    def logged(self):
        return open(self.log).read()

    def stderr(self):
        self.err.flush()
        return open(os.path.join(self.dir, "stderr.txt")).read()

    def press_hw(self, *b):
        """A press on the 'real' panel: bytes written into the FIFO the app reads."""
        fd = os.open(os.path.join(self.dir, "midiC0D0"), os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, bytes(b))
        os.close(fd)

    def stop(self):
        self.proc.terminate()
        self.proc.wait(5)


class Conn:
    def __init__(self, s):
        self.s, self.buf = s, b""

    def line(self, timeout=5):
        self.s.settimeout(timeout)
        while b"\n" not in self.buf:
            d = self.s.recv(4096)
            if not d:
                raise EOFError
            self.buf += d
        l, self.buf = self.buf.split(b"\n", 1)
        return l.decode()

    def cmd(self, line, timeout=10):
        self.s.sendall((line + "\n").encode())
        return self.line(timeout)

    def ok(self, line):
        r = self.cmd(line)
        return r, r.startswith("ok"), json.loads(r[3:]) if r.startswith("ok {") else None


def wait(pred, secs=3):
    end = time.time() + secs
    while time.time() < end:
        if pred():
            return True
        time.sleep(0.05)
    return pred()


def case(name):
    def deco(f):
        CASES.append((name, f))
        return f
    return deco


CASES = []


@case("status on MPC OS 3.11, Live III")
def _(f):
    r, ok, j = f.c.ok("version")
    check(ok and j == {"version": "test"}, "version: %s" % r)
    r, ok, s = f.c.ok("status")
    check(ok, "status replies ok")
    check(s["firmware"] == MPC311 and s["os"] == "3.11" and s["device"] == "ACVG" and s["tested"] is True, "the build and device are recognised")
    check(s["panel"] == {"found": True, "inject": True}, "the panel found, injection on: %s" % s["panel"])
    check(s["bank"] == 1, "the bank from the app's LEDs: %s" % s["bank"])
    check(s["direct"]["qlink_mode"] is False and s["learn"]["on"] is None, "no direct functions off the MPC binary")


@case("buttons")
def _(f):
    r, ok, _ = f.c.ok("press shift")
    check(ok, "press shift: %s" % r)
    check(wait(lambda: "IN 90 31 7f" in f.logged() and "IN 80 31 00" in f.logged()), "the app read Shift down and up")
    r, ok, _ = f.c.ok("hold note:60")
    check(ok and wait(lambda: "IN 90 3c 7f" in f.logged()), "hold note:60")
    r, ok, _ = f.c.ok("release note:60")
    check(ok and wait(lambda: "IN 80 3c 00" in f.logged()), "release note:60")
    r, ok, _ = f.c.ok("press nosuch")
    check(not ok and "unknown button" in r, "an unknown button is refused: %s" % r)
    r, ok, _ = f.c.ok("stepseq next")
    check(ok and wait(lambda: "IN 90 6c 7f" in f.logged()), "stepseq next presses Next")


@case("Q-Link banks")
def _(f):
    for arg, want in (("3", 3), ("prev", 2), ("1", 1), ("4", 4), ("next", 1), ("2", 2)):
        r, ok, j = f.c.ok("qlink bank " + arg)
        check(ok and j == {"bank": want}, "qlink bank %s -> %d: %s" % (arg, want, r))
    check("BANK 2" in f.logged().splitlines()[-1] or wait(lambda: f.logged().strip().endswith("BANK 2")), "the app agrees: bank 2")
    r, ok, _ = f.c.ok("qlink bank 5")
    check(not ok, "qlink bank 5 is refused: %s" % r)


@case("Q-Link modes without a direct route")
def _(f):
    r, ok, j = f.c.ok("qlink mode screen")
    check(ok and j["route"] == "button", "screen through its mode button: %s" % r)
    check(wait(lambda: "IN 90 3f 7f" in f.logged()), "the app read the Screen mode note")
    r, ok, _ = f.c.ok("qlink mode pan")
    check(not ok and "touchscreen" in r, "pan needs the overlay, and there's no touchscreen: %s" % r)
    r, ok, _ = f.c.ok("qlink mode nosuch")
    check(not ok, "an unknown mode is refused")


@case("knobs")
def _(f):
    r, ok, _ = f.c.ok("knob turn 2 3 5")
    check(ok, "knob turn 2 3 5: %s" % r)
    check(wait(lambda: "IN 90 56 7f" in f.logged() and "IN b0 12 05" in f.logged()), "the app read knob 3 touched and turned +5")
    check(f.c.ok("status")[2]["bank"] == 2, "it switched to bank 2 first")
    check(wait(lambda: "IN 80 56 00" in f.logged(), 2), "the knob is let go after a pause")
    r, ok, _ = f.c.ok("knob turn 1 1 -3")
    check(ok and wait(lambda: "IN b0 10 7d" in f.logged()), "a turn back is sent as 128-3")


@case("events")
def _(f):
    ev = f.connect()
    r = ev.cmd("subscribe bank button knob")
    check(r == 'ok {"topics":["bank","knob","button"]}', "subscribe: %s" % r)

    def until(want, n=20):
        seen = []
        for _ in range(n):
            l = ev.line()
            seen.append(l)
            if l == want:
                return True, seen
        return False, seen

    f.c.ok("qlink bank 3")
    ok, seen = until('event bank {"bank":3}')
    check(ok, "bank events up to bank 3: %s" % seen)
    check('event button {"note":0,"name":"qlink","on":true}' in seen, "the injected Q-Link presses as button events")
    f.press_hw(0x90, 0x31, 0x7F)
    ok, seen = until('event button {"note":49,"name":"shift","on":true}')
    check(ok, "a hardware press as a button event: %s" % seen[-3:])
    f.press_hw(0x90, 0x55, 0x7F)
    ok, seen = until('event knob {"bank":3,"knob":2,"touches":1}')
    check(ok, "a knob touch as a knob event: %s" % seen[-3:])
    r = ev.cmd("subscribe nosuch")
    while r.startswith("event"):
        r = ev.line()
    check(r.startswith("err"), "an unknown topic is refused: %s" % r)


@case("Learn is refused where it isn't found")
def _(f):
    r, ok, _ = f.c.ok("learn on")
    check(not ok and "not available" in r, "learn on: %s" % r)


@case("the protocol's edges")
def _(f):
    r, ok, _ = f.c.ok("frobnicate")
    check(not ok and "unknown command" in r, "an unknown command: %s" % r)
    r = f.c.cmd("x" * 2000)
    check(r == "err line too long", "a line longer than any command: %s" % r)
    r, ok, _ = f.c.ok("hint popup Q-Links")
    check(ok, "hint popup")
    r, ok, _ = f.c.ok("raw 90 01 7f")
    check(not ok and "development only" in r, "raw is off without dev=1: %s" % r)
    conns = [f.connect() for _ in range(15)]
    check(all(c.cmd("version").startswith("ok") for c in conns), "16 clients at once")
    r, ok, _ = f.c.ok("help")
    check(ok and "qlink mode" in r, "help lists the commands")


@case("dev=1 allows raw injection")
def _(f):
    pass


@case("an untested build: observe only")
def _(f):
    pass


@case("control=0: observe only")
def _(f):
    pass


def run():
    special = {
        "dev=1 allows raw injection": dict(conf="dev=1\n"),
        "an untested build: observe only": dict(build="20990101000000"),
        "control=0: observe only": dict(conf="control=0\n"),
    }
    for name, f in CASES:
        print(name)
        fake = Fake(**special.get(name, {}))
        try:
            if name == "dev=1 allows raw injection":
                r, ok, _ = fake.c.ok("raw 90 01 7f")
                check(ok and wait(lambda: "IN 90 01 7f" in fake.logged()), "raw 90 01 7f reaches the app: %s" % r)
            elif name in ("an untested build: observe only", "control=0: observe only"):
                r, ok, s = fake.c.ok("status")
                check(s["panel"]["inject"] is False, "injection off: %s" % s["panel"])
                check(s["bank"] == 1, "the bank is still read")
                r, ok, _ = fake.c.ok("press shift")
                check(not ok and "injection is off" in r, "press is refused: %s" % r)
                if "untested" in name:
                    check(s["os"] is None and s["tested"] is False, "no profile for this build")
            else:
                f(fake)
            check(fake.proc.poll() is None, "the app is still running")
        except Exception as e:  # noqa: BLE001
            check(False, "%s: %r\n%s" % (name, e, fake.stderr()))
        finally:
            fake.stop()
    print("%d checks, %d failed" % (checks, len(failures)))
    for f in failures:
        print("  - " + f)
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    run()
