"""Speakeasy's scenarios for open-mpc/mpc-compat-tests: the add-in inside Akai's real MPC firmware, under QEngine.

Copied into the harness's emu/ folder and imported by its run.py (compat/run.sh does both), with the release zip to test in
emu/speakeasy-fixture/. Each scenario installs the zip with its own install.sh, as a user would, and checks the device:

  speakeasy_install_remove   on every Gen2 machine: MPC preloads it, the socket answers, MPC keeps running; removed, nothing is left
  speakeasy_mpc311           on MPC OS 3.11: MPC's own functions are hooked, and the Q-Link mode and Learn are set through them
  speakeasy_other_builds     on a build without a profile: observe only, nothing patched, nothing injected, MPC keeps running

Speakeasy is aarch64 only: on a Gen1 machine each scenario records that and passes.
"""
import glob, json, os, time
from run import scenario
from routes import guest, mpc_pid, preload, tail, wait_mpc

HERE = os.path.dirname(os.path.abspath(__file__))
ADDIN = "/data/mpc-addins/speakeasy"
CLI = ADDIN + "/speakeasy"
SOCKET = "/run/speakeasy.sock"
MPC311 = "20261129170449"


def gen2(t):
    if t.arch != "aarch64":
        t.finding("Speakeasy is aarch64 only: not installed on this %s machine" % t.arch)
        return False
    return True


def install(t):
    """The release zip installed by hand with its install.sh: (folder it was unpacked to) or None."""
    zips = sorted(glob.glob(os.path.join(HERE, "speakeasy-fixture", "MPC-Speakeasy-*-mpc-aarch64.zip")))
    if not t.check(zips, "a Speakeasy release zip in emu/speakeasy-fixture"):
        return None
    t.vm.put(zips[-1], "/tmp/speakeasy.zip")
    t.vm.sh("rm -rf /tmp/speakeasy-unpacked && mkdir -p /tmp/speakeasy-unpacked && cd /tmp/speakeasy-unpacked && unzip -q /tmp/speakeasy.zip")
    d = t.vm.out("ls -d /tmp/speakeasy-unpacked/*/ | head -n 1").strip()
    pid = mpc_pid(t)
    rc, out = guest(t, "cd %s && sh install.sh -y" % d, "speakeasy-install")
    if not t.check(rc == 0 and "Done." in out, "install.sh: exit %d: %s" % (rc, tail(out))):
        return None
    wait_mpc(t, other_than=pid)
    return d


def cli(t, *args):
    """speakeasy <args> on the device: (exit status, output)."""
    return guest(t, "%s %s" % (CLI, " ".join(args)), "speakeasy-" + args[0], timeout=60)


def status(t):
    rc, out = cli(t, "status")
    try:
        return json.loads(out) if rc == 0 else None
    except ValueError:
        return None


def wait_status(t, pred, secs=60):
    end = time.time() + secs
    s = None
    while time.time() < end:
        s = status(t)
        if s and pred(s):
            return s
        time.sleep(2)
    return s


def journal(t):
    return t.vm.out("journalctl -u acvs -o cat --no-pager 2>/dev/null | grep 'speakeasy:' || true")


def still_running(t, pid, what, secs=20):
    time.sleep(secs)
    t.eq(mpc_pid(t), pid, "MPC still running %s (no crash, no restart)" % what)


@scenario
def speakeasy_install_remove(t):
    """Speakeasy installed and removed by hand: MPC preloads it, its socket answers, MPC keeps running; then nothing is left."""
    if not gen2(t):
        return
    before = preload(t)
    if not install(t):
        return
    t.has(preload(t), "speakeasy.so", "MPC's LD_PRELOAD after the install")
    s = wait_status(t, lambda s: s.get("version"))
    if not t.check(s, "speakeasy status answers over %s" % SOCKET):
        t.finding("journal: %s" % tail(journal(t), 20))
        return
    t.eq(s["firmware"], t.vm.out("cat /etc/version").strip(), "the firmware build it read")
    t.check(s["device"] != "", "the product code it read: %r" % s["device"])
    t.has(journal(t), "speakeasy: v", "its start-up line in MPC's log")
    rc, out = cli(t, "frobnicate")
    t.check(rc != 0 and "unknown command" in out, "an unknown command is refused: %s" % tail(out, 2))
    still_running(t, mpc_pid(t), "with Speakeasy loaded")
    pid = mpc_pid(t)
    rc, out = guest(t, "sh %s/uninstall.sh -y" % ADDIN, "speakeasy-uninstall")
    t.check(rc == 0 and "Removed" in out, "uninstall.sh: exit %d: %s" % (rc, tail(out)))
    wait_mpc(t, other_than=pid)
    t.eq(preload(t), before, "MPC's LD_PRELOAD is what it was")
    t.check(not t.vm.exists(ADDIN), "the add-in's folder is gone")
    t.hasnt(t.vm.out("cat /proc/%s/maps" % wait_mpc(t)), "speakeasy.so", "the new MPC process has no Speakeasy mapped")


@scenario
def speakeasy_mpc311(t):
    """On MPC OS 3.11: MPC's Q-Link mode, Learn and step sequencer functions hooked; the mode and Learn set through them."""
    if not gen2(t):
        return
    build = t.vm.out("cat /etc/version").strip()
    if build != MPC311:
        t.finding("MPC OS build %s, not 3.11's %s: covered by speakeasy_other_builds" % (build, MPC311))
        return
    if not install(t):
        return
    pid = mpc_pid(t)
    j = journal(t)
    for what in ("Q-Link mode: hooked", "Q-Link Learn: hooked", "step sequencer: hooked"):
        t.has(j, what, "MPC's log: %s" % what)
    s = wait_status(t, lambda s: s["direct"]["learn"])
    t.check(s and s["os"] == "3.11" and s["direct"]["learn"], "Learn found at start-up (MPC's settings loader)")
    # The Q-Link mode is found when a project loads; the ready snapshot has one open.
    s = wait_status(t, lambda s: s["direct"]["qlink_mode"], 90)
    if not t.check(s and s["direct"]["qlink_mode"], "the Q-Link mode found (a project load)"):
        t.finding("status: %s" % json.dumps(s))
        return
    for mode in ("pan", "stepseq", "volume", "screen"):
        rc, out = cli(t, "qlink", "mode", mode)
        t.check(rc == 0 and '"route":"direct"' in out, "qlink mode %s, directly: %s" % (mode, tail(out, 2)))
        s = status(t)
        t.check(s and s["mode"] and s["mode"]["name"] == mode and s["mode"]["exact"], "status reads back %s, exact: %s" % (mode, s and s["mode"]))
    for args, key, want in ((("learn", "on"), "on", True), (("learn", "range", "on"), "range", True),
                            (("learn", "range", "off"), "range", False), (("learn", "off"), "on", False)):
        rc, out = cli(t, *args)
        t.check(rc == 0, "%s: %s" % (" ".join(args), tail(out, 2)))
        s = wait_status(t, lambda s: s["learn"][key] is want, 10)
        t.check(s and s["learn"][key] is want, "status: learn %s is %s" % (key, want))
    still_running(t, pid, "after the direct calls")
    rc, out = guest(t, "sh %s/uninstall.sh -y" % ADDIN, "speakeasy-uninstall")
    wait_mpc(t, other_than=pid)


@scenario
def speakeasy_other_builds(t):
    """On a build without a profile: observe only. Nothing patched, nothing injected, MPC keeps running."""
    if not gen2(t):
        return
    build = t.vm.out("cat /etc/version").strip()
    if build == MPC311:
        t.finding("this is MPC OS 3.11: covered by speakeasy_mpc311")
        return
    if not install(t):
        return
    pid = mpc_pid(t)
    s = wait_status(t, lambda s: s.get("version"))
    if not t.check(s, "speakeasy status answers"):
        return
    t.check(s["os"] is None and s["tested"] is False, "no profile for build %s" % build)
    t.check(not any(s["direct"].values()), "no direct functions: %s" % s["direct"])
    t.check(s["panel"]["inject"] is False, "injection off")
    t.check("hooked" not in journal(t), "nothing hooked in MPC's log")
    rc, out = cli(t, "press", "shift")
    t.check(rc != 0 and "injection is off" in out, "press is refused: %s" % tail(out, 2))
    rc, out = cli(t, "learn", "on")
    t.check(rc != 0 and "not available" in out, "learn is refused: %s" % tail(out, 2))
    still_running(t, pid, "with Speakeasy observing")
    rc, out = guest(t, "sh %s/uninstall.sh -y" % ADDIN, "speakeasy-uninstall")
    wait_mpc(t, other_than=pid)
