#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 ImL1s
"""What happens when the window closes and opens again: the real runner and the real launcher with a stand-in for QEMU (fake-qemu.c).
No virtual machine, no Google file. The test plays the app: it holds the connection to run.sock. GBOS_MAC_DIR: another mac/ (mutate.py)."""
import json, os, re, signal, socket, subprocess, sys, tempfile, time
from pathlib import Path

HERE = Path(__file__).resolve().parent
MAC = Path(os.environ.get("GBOS_MAC_DIR", HERE.parents[1] / "mac"))
results = []


def check(name, ok, *said):
    results.append(bool(ok)); print("PASS" if ok else "FAIL", name, *(said if not ok else ()))


def until(what, seconds=15):
    end = time.time() + seconds
    while not (r := what()) and time.time() < end:
        time.sleep(.02)
    return r


class VM:
    every = []

    def __init__(self, name, **env):
        VM.every.append(self)
        self.out = W / "logs" / name
        self.p = subprocess.Popen([W / "host/gbos-run", W, name, "--no-audio", "--no-bluetooth"], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True,
                                  env={"PATH": os.environ["PATH"], "HOME": str(T), "GB_HVF_PRESSURE_SYSCTL": "hw.optional.arm64", **env})   # a counter that is always 1

    def guest(self):
        f = self.out / "guest.log"; return f.read_text().splitlines()[1:] if f.exists() else []

    def open(self):
        """The app opens: True once the runner took the connection."""
        self.link = socket.socket(socket.AF_UNIX); self.link.settimeout(10); self.words = ""
        def there():
            try:
                self.link.connect(str(self.out / "run.sock")); return True
            except OSError:
                return False
        ok = until(there); self.link.sendall(b"open\n"); return ok and self.hears("running")

    def hears(self, word):
        while word not in self.words.split("\n"):
            try:
                got = self.link.recv(99).decode()
            except OSError:
                got = ""
            if not got:
                return False
            self.words += got
        return True

    def close(self):
        self.link.close()

    def ended(self, seconds=20):
        try:
            self.p.wait(seconds); return (self.out / "result.json").exists() and json.loads((self.out / "result.json").read_text())["exit_code"] == 0
        except subprocess.TimeoutExpired:
            return False

    def refused(self, word):
        """It ends by itself, soon, and says why."""
        try:
            return self.p.wait(10) != 0 and word in self.p.stderr.read()
        except subprocess.TimeoutExpired:
            return False

    def off(self):
        try:
            self.link.sendall(b"off\n")
        except OSError:
            pass
        if not self.ended():
            self.p.terminate(); self.ended()


def listeners(*pids):
    """The TCP ports on which these processes and what they started wait for somebody, as macOS sees them."""
    pids = [str(p) for p in pids]
    for p in pids:
        pids += subprocess.run(["pgrep", "-P", p], capture_output=True, text=True).stdout.split()
    said = subprocess.run(["/usr/sbin/lsof", "-nP", "-a", "-p", ",".join(pids), "-iTCP", "-sTCP:LISTEN", "-Fcn"], capture_output=True, text=True).stdout
    return len(pids), [line[1:] for line in said.splitlines() if line[0] == "n"]


def alive(pid):
    try:
        os.kill(pid, 0); return True
    except OSError:
        return False


with tempfile.TemporaryDirectory(prefix="gbos-window.", dir="/tmp") as t:   # /tmp: macOS allows a socket's path only 103 bytes
    T = Path(t).resolve(); W = T / "w"; mark = W / ".resident"
    for d in ("host", "image", "UTM-beta/UTM.app/Contents/Frameworks"):
        (W / d).mkdir(parents=True)
    for f in ("host/virgl_render_server", "image/googlebook.raw", "image/initrd.img", "image/kernel.Image"):
        (W / f).touch()
    for out, *src in (("gbos-run", "-DGB_TEST_POWER", "-framework", "IOKit", MAC / "host/gbos-run.c"), ("qemu-interop", MAC / "host/qemu-launcher.c"), ("qemu-aarch64-softmmu", "-dynamiclib", HERE / "fake-qemu.c")):
        subprocess.run(["xcrun", "clang", "-O1", "-Wno-deprecated-declarations", "-o", W / "host" / out, *src], check=True)

    vm = VM("a"); check("the app finds the machine", vm.open() and until(mark.exists) and mark.read_text() == str(vm.out))
    count, ports = listeners(vm.p.pid); check("neither the runner nor the launcher waits on a TCP port", count >= 2 and not ports, count, ports)
    with socket.create_server(("127.0.0.1", 0)) as port:
        check("(and this test would see one)", listeners(os.getpid())[1] == [f"127.0.0.1:{port.getsockname()[1]}"])
    check("a second machine on the same disk is refused", VM("b").refused("already running"))
    vm.close(); until(lambda: "stop" in vm.guest())
    check("closing the window locks Android, and only then pauses it", vm.guest() == ["VM_LOCK", "locked", "stop"], vm.guest())
    vm.open(); until(lambda: "VM_TIME" in vm.guest())
    check("opening it again lets it run and sets its clock", vm.guest()[3:] == ["cont", "VM_TIME"] and "cover" not in vm.words, vm.guest(), vm.words)
    vm.link.sendall(b"tell VM_DENSITY 160\n"); check("a line for Android arrives whole", until(lambda: "VM_DENSITY 160" in vm.guest()))
    vm.off(); check("Shut Down powers Android off and leaves nothing behind", vm.guest()[-2:] == ["VM_POWEROFF", "clean end"] and not mark.exists() and not (vm.out / "run.sock").exists(), vm.guest())

    vm = VM("power"); vm.open()
    vm.link.sendall(b"wake\nsleep\nsleep\nwake\nwake\n")
    check("a host sleep cycle owns only one pause", until(lambda: "VM_TIME" in vm.guest()) and vm.guest() == ["stop", "cont", "VM_TIME"], vm.guest())
    vm.close(); until(lambda: vm.guest().count("stop") == 2)
    with socket.socket(socket.AF_UNIX) as parked:
        parked.connect(str(vm.out / "run.sock"))
        parked.sendall(b"sleep\nwake\nopen\n")
        check("a host wake leaves a parked VM for the next open", until(lambda: vm.guest().count("VM_TIME") == 2)
              and vm.guest()[3:] == ["VM_LOCK", "locked", "stop", "cont", "VM_TIME"], vm.guest())
        parked.sendall(b"off\n")
        vm.ended()

    # The lid shut right after the window: QEMU is still LOCKING, and must be paused for the sleep all the same.
    vm = VM("lid"); vm.open(); vm.close(); until(lambda: "VM_LOCK" in vm.guest())   # not before: a newer connection takes the window's place
    with socket.socket(socket.AF_UNIX) as host:
        host.connect(str(vm.out / "run.sock")); host.sendall(b"sleep\n")
        check("a sleep while locking pauses at once", until(lambda: "stop" in vm.guest(), 1), vm.guest())
        check("the lock goes on to park it", until(lambda: vm.guest().count("stop") == 2), vm.guest())
        host.sendall(b"wake\n"); time.sleep(.5)
        check("a host wake does not resume a VM that was parked meanwhile", "cont" not in vm.guest(), vm.guest())
        host.sendall(b"open\n")
        check("the next open resumes it and sets its clock", until(lambda: vm.guest()[-2:] == ["cont", "VM_TIME"]), vm.guest())
        host.sendall(b"off\n")
        vm.ended()

    vm = VM("c", FAKE_GUEST="no-pin"); vm.open(); vm.close(); check("without a PIN it pauses at once", until(lambda: "stop" in vm.guest(), 2) and vm.guest() == ["VM_LOCK", "stop"], vm.guest())
    vm.p.send_signal(signal.SIGTERM); check("a logout during the pause still shuts Android down", vm.ended() and vm.guest()[2:] == ["cont", "VM_TIME", "VM_POWEROFF", "clean end"], vm.guest())

    vm = VM("d", FAKE_GUEST="silent"); vm.open(); vm.close(); until(lambda: "stop" in vm.guest())
    check("an Android that does not answer is asked twice, then paused", vm.guest() == ["VM_LOCK", "VM_LOCK", "stop"], vm.guest())
    vm.open(); check("then the window stays covered: nobody sees the open desktop", vm.words.split("\n")[0] == "cover" and "uncover" not in vm.words, vm.words)
    vm.off()

    for name, why, env in (("e", "macOS runs short of memory", {"GB_HVF_PRESSURE_SYSCTL": "hw.ncpu"}), ("f", "it was kept long enough", {"GB_HVF_PARK_MINUTES": "0.02"})):
        vm = VM(name, **env); vm.open(); time.sleep(1); check(f"with a window it goes on although {why}", "VM_POWEROFF" not in vm.guest()); vm.close()
        check(f"a paused machine is shut down cleanly when {why}", vm.ended() and vm.guest()[-2:] == ["VM_POWEROFF", "clean end"] and not mark.exists(), vm.guest())

    vm = VM("g"); vm.open(); qemu = int(re.search(r"\d+", (W / "logs/vm.lock").read_text())[0]); vm.p.kill(); vm.p.wait()
    check("(the runner was killed, its QEMU lives on)", alive(qemu)); vm = VM("h")
    check("the next start ends that QEMU before it opens the disk", vm.open() and not alive(qemu)); vm.off()

    deep = T / ("x" * 70); W.rename(deep); W = deep; check("a folder whose path is too long for macOS is named", VM("i").refused("too long"))
    for vm in VM.every:              # after a failed check something may still run
        if vm.p.poll() is None:
            vm.p.terminate()
            try:
                vm.p.wait(45)
            except subprocess.TimeoutExpired:
                vm.p.kill()
    if alive(qemu):
        os.kill(qemu, signal.SIGKILL)

app = (MAC / "host/viewer.m").read_text()
check("the app opens no port and leaves the clipboard alone", not re.search(r"\b(bind|listen|accept)\s*\(|NSPasteboard|AF_INET", app))
print(f"{sum(results)} passed, {len(results) - sum(results)} failed"); sys.exit(0 if all(results) else 1)
