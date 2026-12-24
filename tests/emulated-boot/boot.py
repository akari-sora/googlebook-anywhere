#!/usr/bin/env python3
"""Boot a finished image without KVM, on the QEMU that build-qemu.sh makes. See README.md.

  boot.py start IMAGE DIR [--qemu BIN] [--smp N] [--port P] [--trace]
        DIR/disk.qcow2 keeps what the guest writes: 'start' again on the same DIR is a restart after a power cut.
        --trace writes every disk command to DIR/io.N.log. Needs an image with an adb key and the serial-debug entry
        (install.sh --adb-pubkey, GBOS_DEFAULT_ENTRY=lapis-debug.conf) and a profile that has a picture in QEMU (generic-x86).
  boot.py wait DIR --key ADBKEY      until Android has started and adb answers; keeps the screen on
  boot.py monitor DIR COMMAND...     QEMU monitor commands ("sendkey ret", "info status", "system_reset")
  boot.py shot DIR FILE.png          the screen
  boot.py io DIR IMAGE PARTITION     disk commands inside a partition of the image (system_b, userdata, ...), from --trace
  boot.py stop DIR
"""
import argparse, importlib.util, os, re, signal, socket, struct, subprocess, sys, time, zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
OVMF = "/usr/share/OVMF/OVMF_%s_4M.fd"


def monitor(sock, *commands):
    out = []
    with socket.socket(socket.AF_UNIX) as s:
        s.settimeout(10)
        s.connect(str(sock))

        def reply():
            data = b""
            while not data.endswith(b"(qemu) "):
                got = s.recv(65536)
                if not got:
                    raise SystemExit("the monitor closed")
                data += got
            return data.decode(errors="replace")
        reply()
        for c in commands:
            s.sendall(c.encode() + b"\n")
            out.append(reply().split("\n", 1)[-1].rsplit("(qemu)", 1)[0].strip())   # without the echoed command line
    return out


def pid_of(d):
    """The pid of this directory's QEMU, or None."""
    try:
        pid = int((d / "pid").read_text())
        return pid if str(d) in Path(f"/proc/{pid}/cmdline").read_text() else None
    except (OSError, ValueError):
        return None


def last(d, name):
    return max(d.glob(f"{name}.*.log"), key=lambda p: int(p.name.split(".")[1]))


def start(a):
    d = a.dir.resolve()
    d.mkdir(parents=True, exist_ok=True)
    if pid_of(d):
        sys.exit("already running")
    qemu = Path(a.qemu).resolve()
    if not (d / "disk.qcow2").exists():
        (d / "vars.fd").write_bytes(Path(OVMF % "VARS").read_bytes())    # first: disk.qcow2 is the sign that both are there
        subprocess.run([qemu.parent / "qemu-img", "create", "-q", "-f", "qcow2", "-b", a.image.resolve(), "-F", "raw",
                        d / "disk.qcow2"], check=True)
    n = len(list(d.glob("serial.*.log"))) + 1
    cmd = [qemu, "-accel", "tcg,thread=multi,tb-size=4096", "-machine", "q35",
           "-global", "ICH9-LPC.disable_s3=1", "-global", "ICH9-LPC.disable_s4=1", "-cpu", "max", "-m", a.mem, "-smp", a.smp,
           "-vga", "none", "-display", "none", "-device", "bochs-display,romfile=,bus=pcie.0,addr=0x5",
           "-drive", f"if=pflash,format=raw,readonly=on,file={OVMF % 'CODE'}", "-drive", f"if=pflash,format=raw,file={d}/vars.fd",
           "-device", "qemu-xhci,id=xhci,bus=pcie.0,addr=0x3", "-device", "usb-kbd,bus=xhci.0",
           "-drive", f"file={d}/disk.qcow2,if=none,id=u,format=qcow2,cache=writeback,discard=unmap",
           "-device", "usb-storage,bus=xhci.0,drive=u,bootindex=1",
           # no way out for the guest: an update of an app would change what is tested
           "-netdev", f"user,id=n0,restrict=on,hostfwd=tcp:127.0.0.1:{a.port}-:5555",
           "-device", "e1000e,netdev=n0,mac=00:16:3e:12:34:56,romfile=", "-serial", f"file:{d}/serial.{n}.log"]
    for name in ("monitor", "keys"):
        cmd += ["-chardev", f"socket,id={name},path={d}/{name},server=on,wait=off", "-mon", f"chardev={name},mode=readline"]
    if a.trace:
        cmd += ["-trace", "enable=scsi_disk_dma_command_READ", "-trace", "enable=scsi_disk_dma_command_WRITE", "-D", d / f"io.{n}.log"]
    with open(d / f"qemu.{n}.out", "wb") as log:
        p = subprocess.Popen([str(x) for x in cmd], stdin=subprocess.DEVNULL, stdout=log, stderr=log, start_new_session=True)
    (d / "pid").write_text(str(p.pid))
    (d / "port").write_text(str(a.port))
    # the guest sleeps after two idle minutes and does not come back in QEMU: press a key that does nothing
    subprocess.Popen([sys.executable, __file__, "awake", d], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                     stderr=subprocess.DEVNULL, start_new_session=True)
    print(f"boot {n}: pid {p.pid}, {d}/serial.{n}.log")


def awake(a):
    time.sleep(60)                      # not in the boot menu, where a key stops the countdown
    while pid_of(a.dir):
        try:
            monitor(a.dir / "keys", "sendkey shift")
        except OSError:
            pass
        time.sleep(12)


def wait(a):
    d, pid = a.dir.resolve(), pid_of(a.dir.resolve())
    if not pid:
        sys.exit("not running")
    t0 = os.stat(d / "pid").st_mtime
    serial = last(d, "serial")
    env = dict(os.environ, ADB_VENDOR_KEYS=str(a.key))
    dev = f"127.0.0.1:{(d / 'port').read_text()}"

    def adb(*args):
        try:
            return subprocess.run(["adb", *args], env=env, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=30).stdout.strip()
        except subprocess.TimeoutExpired:
            return ""
    started = False
    while time.time() - t0 < a.limit:
        if not pid_of(d):
            sys.exit("QEMU stopped")
        if not started and b"processing action (sys.boot_completed=1)" in serial.read_bytes():
            started = True
            print(f"boot_completed after {time.time() - t0:.0f} s", flush=True)
        # one connection at a time and with patience: adbd takes a minute to answer, a new connection starts over
        if started:
            adb("connect", dev)
            for _ in range(12):
                if adb("-s", dev, "shell", "getprop sys.boot_completed") == "1":
                    adb("-s", dev, "shell", "svc power stayon true")
                    print(f"adb answers after {time.time() - t0:.0f} s: adb -s {dev}")
                    return
                time.sleep(5)
            adb("disconnect", dev)
        time.sleep(3)
    sys.exit(f"no answer after {a.limit} s")


def shot(a):
    ppm = a.dir.resolve() / "shot.ppm"
    monitor(a.dir / "monitor", f"screendump {ppm}")
    _, size, _, px = ppm.read_bytes().split(b"\n", 3)
    w, h = map(int, size.split())

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    a.file.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                       + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def ranges(image, name):
    """[(first sector, sectors)] of a GPT partition, or of a logical partition in super."""
    spec = importlib.util.spec_from_file_location("u", HERE.parents[1] / "install/gbos-update.py")
    u = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(u)
    disk = u.Disk(str(image))
    gpt = u.gpt_read(disk)
    if name in gpt:
        return [(gpt[name]["start"] // 512, gpt[name]["len"] // 512)]
    sup = gpt["super"]
    part = u.LP.read(lambda off, n: disk.pread(sup["start"] + off, n), sup["len"]).part(name)
    if not part or not part["extents"]:
        sys.exit(f"no partition {name}")
    return [(sup["start"] // 512 + at, n) for at, n in part["extents"]]


def io(a):
    where = ranges(a.image, a.partition)
    for log in sorted(a.dir.glob("io.*.log")):
        total = {"READ": [0, 0], "WRITE": [0, 0]}
        inside = {"READ": [0, 0], "WRITE": [0, 0]}
        for kind, at, n in re.findall(r"dma_command_(READ|WRITE) .*sector (\d+), count (\d+)", log.read_text(errors="replace")):
            at, n = int(at), int(n)
            for count, hit in ((total, True), (inside, any(at < s + c and at + n > s for s, c in where))):
                if hit:
                    count[kind][0] += 1
                    count[kind][1] += n
        if not total["READ"][0]:
            sys.exit(f"{log.name}: no disk command recorded")
        for kind in total:
            print(f"{log.name} {kind}: {total[kind][0]} commands, {total[kind][1] // 2048} MiB; in {a.partition}: "
                  f"{inside[kind][0]} commands, {inside[kind][1] // 2048} MiB")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("start")
    s.add_argument("image", type=Path)
    s.add_argument("dir", type=Path)
    s.add_argument("--qemu", default=str(Path.home() / "qemu-emulated-boot/current/qemu-system-x86_64"))
    s.add_argument("--smp", default="8")
    s.add_argument("--mem", default="8192")
    s.add_argument("--port", default="15555", help="outside 5555-5585, which adb scans by itself")
    s.add_argument("--trace", action="store_true")
    for name in ("awake", "wait", "monitor", "shot", "io", "stop"):
        s = sub.add_parser(name)
        s.add_argument("dir", type=Path)
        if name == "wait":
            s.add_argument("--key", type=Path, required=True)
            s.add_argument("--limit", type=int, default=1800)
        if name == "monitor":
            s.add_argument("command", nargs="+")
        if name == "shot":
            s.add_argument("file", type=Path)
        if name == "io":
            s.add_argument("image", type=Path)
            s.add_argument("partition")
    a = p.parse_args()
    if a.cmd == "monitor":
        print("\n".join(monitor(a.dir / "monitor", *a.command)))
    elif a.cmd == "stop":
        d, end = a.dir.resolve(), time.monotonic() + 60
        pid = pid_of(d)
        if pid:
            os.kill(pid, signal.SIGTERM)
        while pid_of(d):                    # until it has written disk.qcow2 and gone: 'start' may follow at once
            if time.monotonic() > end:
                sys.exit(f"QEMU (pid {pid}) is still there after a minute")
            time.sleep(0.1)
    else:
        dict(start=start, awake=awake, wait=wait, shot=shot, io=io)[a.cmd](a)


if __name__ == "__main__":
    main()
