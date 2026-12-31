#!/usr/bin/env python3
"""What an app's own list of switches may have on when the app is signed for a tablet: only the lines of the tablet's list below, name and value.

    tablet_list.py check APP.apk|LIST [--session NAME]   exit 1 and one line for each line that is refused (build-release.sh sign asks this, but for a copy for an emulator)
    tablet_list.py off LIST                              writes LIST as the tablet's: what is on and not in the tablet's list becomes a comment

An app has one list, probe-r12/tune.default, for the emulator and the tablet. What was seen on an emulator only is on there, and a new switch is
refused here without a word from anybody: it is not in the tablet's list. A line comes into TABLET in the commit that says why it may run on a tablet.
--session NAME is for an app that is on a tablet for one session and never stays there: the lines of SESSIONS are let through, and the output says so."""
import re, sys, zipfile
from pathlib import Path

# why a switch that is on for the emulator is off on a tablet; every other name that is not in the tablet's list is refused as well
OFF = {
    "ro.rh.svc_restart_ms": "what it costs was measured without a decision, on an emulator only",
    "ro.rh.kbd_soon": "the keyboard's return without a wait: not seen on a tablet",
    "ro.rh.zb.spare_visible": "the pool's choice of pages: seen on an emulator only",
    "ro.rh.term_keep": "a session of the Terminal lives on in the dark and uses the battery: seen on an emulator only",
    "ro.rh.storage": "shared storage: for an emulator only",
    "ro.rh.storage_mount": "shared storage: for an emulator only",
    "ro.rh.media_play": "the alarm's tone: heard on an emulator only",
}


# the tablet's list, every line that is on in it. The pool's five lines (keeper_busy, confirm_ms, confirm_starts, pages_last_ms, young_goes_ms: never one without
# the others) and chrome_javaless_ask ran in two sessions on the tablet on 31 December 2026. hide_dead, no_new_users and log_mb ran on NO tablet: they were kept off
# because an older app does not take back what they leave in the guest, and there is no older app before the first public version
TABLET = dict(x.split("=", 1) for x in """
ro.rh.anim_flush=1 ro.rh.appzygote=1 ro.rh.battery=1 ro.rh.big_nocache=1 ro.rh.bootimg=1 ro.rh.bt_off=1
ro.rh.chrome_javaless=0 ro.rh.codec_hole=1 ro.rh.desk_links=1 ro.rh.dexopt.force=0 ro.rh.diet=1
ro.rh.diet_skip=googlequicksearchbox,photos,wellbeing,docs,messaging,recorder,calendar,contacts,deskclock,tips,feedback
ro.rh.frame_step=1 ro.rh.hash_nowait=1 ro.rh.image_back=1 ro.rh.key_hold=1 ro.rh.low4g=2 ro.rh.mouse=1 ro.rh.oat_away=1
ro.rh.places_first=60 ro.rh.plain_windows=1 ro.rh.ram_sample=1 ro.rh.slot_daemons=1 ro.rh.slot_exit=1 ro.rh.sound=1
ro.rh.standins_one=1 ro.rh.suw_repair=1 ro.rh.term_hwkbd=2 ro.rh.term_imefix=1 ro.rh.term_person=1 ro.rh.term_proc=1
ro.rh.usb_none=1 ro.rh.zb.async=1 ro.rh.zb.boot_conc=3 ro.rh.zb.burst_conc=6 ro.rh.zb.keeper=3 ro.rh.zb.places=48
ro.rh.zb.post_conc=3 ro.rh.zb.quiet=1 ro.rh.zb.slot_fonts=0 ro.rh.zb.spare_noticed=1 ro.rh.zb.spare_young_below=250
ro.rh.zb.spare_young_ms=2000 ro.rh.zb.stuck_ms=2000 ro.rh.zb.top_follow=10 ro.rh.zb.top_reserve=1 ro.rh.zero_small=1
tawc.apps_ro=1 tawc.fastpath=1 tawc.fp_min=1 tawc.ioctl_gate=1 tawc.link_copy=1 tawc.madv_gate=1 tawc.prctl_gate=1
tawc.sendto_gate=1 tawc.slot_gate=1
ro.rh.zb.keeper_busy=1 ro.rh.zb.confirm_ms=150 ro.rh.zb.confirm_starts=1 ro.rh.zb.pages_last_ms=500 ro.rh.zb.young_goes_ms=1000
ro.rh.chrome_javaless_ask=1 ro.rh.hide_dead=1 ro.rh.no_new_users=1 ro.rh.log_mb=16
""".split())
# has to be there with this value. Off, or without the line, Chrome's pages become child processes, and Android ends some of the guest above 32 of them
NEEDED = {"ro.rh.chrome_javaless": "0"}
SESSIONS = {"F": {"ro.rh.chrome_prep_first": "1", "ro.rh.zb.spare_ready_s": "180", "ro.rh.chrome_javaless": None}}      # a session of the opening times; None = may be missing


def lines(text):
    """[(name, value)] of every line that is no comment"""
    return [(m[1], m[2]) for m in (re.fullmatch(r"\s*([A-Za-z_][\w.]*)\s*=\s*(\S*).*", l) for l in text.splitlines()) if m]


def refused(text, session=None):
    """why this list is not one for a tablet, a line for each reason. 0 is off for a switch that is not in the tablet's list; one that is in it with another value is another line"""
    also, has, no = SESSIONS[session] if session else {}, lines(text), []
    for name, value in has:
        if value in (TABLET.get(name), also.get(name)) or value == "0" and name not in TABLET:
            continue
        no.append(f"on: {name}={value} (" + (f"the tablet's list has it with {TABLET[name]}" if name in TABLET else OFF.get(name, "it is not in the tablet's list")) + ")")
    for name, value in NEEDED.items():
        if name not in also and value not in [v for n, v in has if n == name]:
            no.append(f"missing: {name}={value}")
    names = [n for n, _ in has]
    return no + [f"twice: {n}" for n in sorted({n for n in names if names.count(n) > 1})] + (["there is no line in it"] if not has else [])


def text_of(path):
    if not zipfile.is_zipfile(path):
        return Path(path).read_text()
    with zipfile.ZipFile(path) as z:
        return z.read("assets/rt/tune.default").decode()


def off(text):
    """the list as the tablet's: nothing but comment signs is added. A line of it with another value, or one that is missing, is no work for a program"""
    out = [l if not (x := lines(l)) or x[0][0] in TABLET or x[0][1] == "0" else "#" + l.lstrip() for l in text.splitlines()]
    out = "\n".join(out) + "\n" * text.endswith("\n")
    if no := refused(out):
        raise SystemExit("tablet_list: " + "; ".join(no))
    return out


if __name__ == "__main__":
    a = sys.argv[1:]
    session = a.pop() if len(a) == 4 and a[2] == "--session" and a[3] in SESSIONS else None
    a = a[:2] if session else a
    if len(a) != 2 or a[0] not in ("check", "off") or session and a[0] == "off":
        raise SystemExit(__doc__)
    if a[0] == "off":
        Path(a[1]).write_text(off(Path(a[1]).read_text()))
    else:
        no = refused(text_of(a[1]), session)
        if session:
            print(f"SESSION {session}: this app is for one session on a tablet and never stays there; let through: "
                  + ", ".join(f"{n}={v}" if v is not None else f"no {n}={NEEDED[n]}" for n, v in SESSIONS[session].items()))
        print("".join(x + "\n" for x in no), end="")
        sys.exit(bool(no))
