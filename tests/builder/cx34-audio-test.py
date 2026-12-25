#!/usr/bin/env python3
"""Spin 714 DRAS files stay byte-identical; CX34 audio is GBOS_CX34_AUDIO=1.

Lapis 16658739 libhalconfig_rust looks up /vendor/etc/data/hal_configs/hal_config.xml
by SKU (ro.product.name / vendor sku / model). That file is not in the vendor image,
and the library says device probing is not supported in this build, so the HAL
falls back to audio_default.xml. It does not open audio_<card>.xml from the ALSA
card id. One image therefore cannot route both sof-nau8825 and sof-rt5682.
"""
import ast
import hashlib
import importlib.util
import os
import re
import shutil
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "builder/lib"))
import devprofile  # noqa: E402

FIX = Path(__file__).resolve().parent / "fixtures"
REF = "sof-soundwire_cs42l43_cs35l56"
KANO_DIR = "sof-nau8825_kano"
CX34_DIR = "sof-rt5682_mithrax"
DMIC_TOKEN = "snd_sof_intel_hda_generic.dmic_num=4"
# builder/lib/devprofile.py: COMMAND_LINE_SIZE 2048 includes the NUL; the bootloader
# string may use 2048 - 1 - len(CONFIG_CMDLINE) - 1, then image.py keeps 64 bytes free.
CMDLINE_LIMIT = 1909


def load_hooks():
    spec = importlib.util.spec_from_file_location("kano_hooks", ROOT / "profiles/kano/vendor.py")
    hooks = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hooks)
    return hooks


def real_vendor_cmdline():
    tree = ast.parse((ROOT / "tests/builder/profile-test.py").read_text(encoding="utf-8"))
    for node in tree.body:
        if isinstance(node, ast.Assign) and any(
                isinstance(t, ast.Name) and t.id == "REAL_VCMD" for t in node.targets):
            return ast.literal_eval(node.value)
    raise AssertionError("REAL_VCMD not found")


def image_ec_namespace():
    """The entry rewriter image.py runs after make_entries (typec is the KANO default)."""
    tree = ast.parse((ROOT / "builder/image.py").read_text(encoding="utf-8"))
    keep_fn = {"ec_released", "ec_blacklist", "ec_variant_entries"}
    keep_asg = {"EC_CORE", "EC_RELEASE", "EC_EXTRA_BLOCK", "EC_NEVER", "EC_DRAIN", "DRAIN_DEBUG_DROP"}
    nodes = []
    for node in tree.body:
        if isinstance(node, ast.FunctionDef) and node.name in keep_fn:
            nodes.append(node)
        elif isinstance(node, ast.Assign):
            ids = [t.id for t in node.targets if isinstance(t, ast.Name)]
            if any(i in keep_asg for i in ids):
                nodes.append(node)
    missing = keep_fn - {n.name for n in nodes if isinstance(n, ast.FunctionDef)}
    if missing:
        raise AssertionError(f"image.py EC helpers missing: {sorted(missing)}")
    ns = {"re": re}
    exec(compile(ast.Module(nodes, []), "image.py", "exec"), ns)
    return ns


def kano_entries(features):
    """Same tokens image.py writes: stock vendor cmdline, profile, safety tail, then the EC variant."""
    prof = devprofile.load(ROOT / "profiles/kano")
    base = devprofile.make_entries(prof, real_vendor_cmdline())
    normal, debug, quiet = image_ec_namespace()["ec_variant_entries"](
        base["normal"], base["debug"], base["quiet"], features)
    return prof, normal, debug, quiet


def bootloader_options(opts):
    """The options= line image.py writes into the systemd-boot entry."""
    return " ".join(opts)


def entries_aligned(prof, debug, quiet):
    """image.py's quiet-vs-debug token check, copied so a CX34 line that breaks it fails here."""
    debug_nobl = [o for o in debug if not o.startswith("module_blacklist=")]
    quiet_nobl = [o for o in quiet if not o.startswith("module_blacklist=")]
    expected = sorted(
        set(o for o in debug_nobl if o.startswith(devprofile.SERIAL))
        | {"keep_bootcon", "printk.devkmsg=on", "loglevel=4"}
        | (set(debug_nobl) & {"ignore_loglevel", "loglevel=8"})
        | set(prof["cmdline"].get("quiet_drop", ())))
    return sorted(set(debug_nobl) ^ set(quiet_nobl)) == expected


def pinned_audio():
    rows = {}
    for line in (ROOT / "profiles/kano/audio-src.list").read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        dst, _src, digest = line.split()
        rows[dst] = digest
    return rows


class SofFetchTest(unittest.TestCase):
    def test_verified_firmware_needs_no_download(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            profile = root / "kano"
            shutil.copytree(ROOT / "profiles/kano", profile)
            src = root / "dsp.ri"
            src.write_bytes(b"fixture")
            archive = root / "sof.tgz"
            subprocess.run(["tar", "-czf", archive, "-C", root, src.name], check=True)
            text = (profile / "profile.toml").read_text()
            text = text.split("[[firmware]]", 1)[0] + "[audio]" + text.split("[audio]", 1)[1]
            text = text.replace('sources = "audio-src.list"', 'sources = ""')
            archive_sha = hashlib.sha256(archive.read_bytes()).hexdigest()
            member_sha = hashlib.sha256(src.read_bytes()).hexdigest()
            text = re.sub(r'(?m)^sof_bin_sha256 = .*$', f'sof_bin_sha256 = "{archive_sha}"', text)
            # ADL and RPL share a tar member, with different destinations.
            for name in ("adl", "rpl"):
                text += (f'\n[[firmware]]\npath = "intel/{name}.ri"\nfrom = "sof-bin"\n'
                         f'src = "dsp.ri"\nsha256 = "{member_sha}"\n')
            (profile / "profile.toml").write_text(text)
            curl = root / "curl"
            curl.write_text('#!/bin/sh\necho fetch >> "$FIX/calls"\nwhile [ "$#" -gt 1 ]; do\n'
                            '  if [ "$1" = -o ]; then exec cp "$FIX/sof.tgz" "$2"; fi\n  shift\ndone\nexit 1\n')
            curl.chmod(0o755)
            env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ["PATH"], FIX=td)

            def fetch():
                return subprocess.run(["bash", ROOT / "builder/fetch-inputs.sh", root / "out", profile],
                                      env=env, capture_output=True, text=True, timeout=30)

            fw = root / "out/firmware/intel"
            for step, count in (("cold", 1), ("warm", 1), ("repair", 2)):
                if step == "repair":
                    (fw / "rpl.ri").write_bytes(b"damaged")
                result = fetch()
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual((root / "calls").read_text().count("fetch"), count)
                for name in ("adl", "rpl"):
                    self.assertEqual((fw / f"{name}.ri").read_bytes(), src.read_bytes())
            archive.write_bytes(b"damaged archive")
            (fw / "adl.ri").unlink()
            result = fetch()
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("sha256 mismatch", result.stdout)
            self.assertFalse((fw / "adl.ri").exists())


class Cx34AudioTest(unittest.TestCase):
    def setUp(self):
        self.hooks = load_hooks()
        self.prof = devprofile.load(ROOT / "profiles/kano")
        self._saved = os.environ.get("GBOS_CX34_AUDIO")
        os.environ.pop("GBOS_CX34_AUDIO", None)

    def tearDown(self):
        if self._saved is None:
            os.environ.pop("GBOS_CX34_AUDIO", None)
        else:
            os.environ["GBOS_CX34_AUDIO"] = self._saved

    def _tree(self, card_settings):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name)
        ref = root / "etc/audio" / REF
        ref.mkdir(parents=True)
        shutil.copy(FIX / "kano-audio/input/audio_config.xml", ref / "audio_config.xml")
        shutil.copy(FIX / "kano-audio/input/volume_curves.xml", ref / "volume_curves.xml")
        hal = root / "etc/data/hal_configs"
        hal.mkdir(parents=True)
        shutil.copy(FIX / "kano-audio/input/audio_default.xml", hal / "audio_default.xml")
        src = root / "audio-src"
        src.mkdir()
        for name in card_settings:
            shutil.copy(FIX / name, src / Path(name).name)
        vmap = {
            f"etc/audio/{REF}": {"mode": 0o755, "selinux": "u:object_r:vendor_configs_file:s0"},
            f"etc/audio/{REF}/audio_config.xml": {"mode": 0o644, "selinux": "u:object_r:vendor_configs_file:s0"},
        }
        ctx = types.SimpleNamespace(tree=root, vmap=vmap, prof=self.prof, audio_src=src)
        return root, ctx

    def test_pinned_mithrax_sources_match_the_board_overlays_files(self):
        pins = pinned_audio()
        self.assertEqual(pins["HiFi.conf"],
                         "a955b4a953c634c687dd6ec0eace7bfb0c8206e6bf3cffce1b95a70a0602677c")
        self.assertEqual(pins["sof-nau8825.card_settings"],
                         "f4be86efd2b1f2425cc8084b8be0f485441e938a6f0e6007907a37e218ff0aa9")
        text = (ROOT / "profiles/kano/audio-src.list").read_text()
        self.assertIn("BSD-Google", text)
        import hashlib
        for pin_name, fixture, digest in (
            ("sof-rt5682.HiFi.conf", "HiFi.conf",
             "0fa88994396fba09b02f99e43173dfaa157e62f7964bf69c0d15558cde1405af"),
            ("sof-rt5682.card_settings", "sof-rt5682.card_settings",
             "382bc692b3d901b7cc8566161f54503a8331bd2b36709281d5059657c1aa15b0"),
        ):
            blob = (FIX / "mithrax-audio" / fixture).read_bytes()
            self.assertEqual(hashlib.sha256(blob).hexdigest(), digest)
            self.assertEqual(pins[pin_name], digest)

    def test_default_kano_audio_files_are_byte_identical(self):
        root, ctx = self._tree(("kano-audio/input/sof-nau8825.card_settings",))
        self.hooks.audio(ctx)
        adir = root / "etc/audio" / KANO_DIR
        for name in ("audio_config.xml", "mixer_paths.xml", "volume_curves.xml"):
            self.assertEqual((adir / name).read_bytes(),
                             (FIX / "kano-audio/golden" / name).read_bytes(), name)
        self.assertEqual((root / "etc/data/hal_configs/audio_default.xml").read_bytes(),
                         (FIX / "kano-audio/golden/audio_default.xml").read_bytes())
        self.assertFalse((root / "etc/audio" / CX34_DIR).exists())
        new, changed = self.hooks.expected(self.prof)
        self.assertIn(f"etc/audio/{KANO_DIR}/audio_config.xml", new)
        self.assertNotIn(f"etc/audio/{CX34_DIR}", new)
        self.assertIn("etc/data/hal_configs/audio_default.xml", changed)

    def test_cx34_option_writes_rt5682_and_leaves_spin714_files_out(self):
        os.environ["GBOS_CX34_AUDIO"] = "1"
        root, ctx = self._tree((
            "kano-audio/input/sof-nau8825.card_settings",
            "mithrax-audio/sof-rt5682.card_settings",
        ))
        self.hooks.audio(ctx)
        self.assertFalse((root / "etc/audio" / KANO_DIR).exists())
        adir = root / "etc/audio" / CX34_DIR
        cfg = (adir / "audio_config.xml").read_text()
        mix = (adir / "mixer_paths.xml").read_text()
        curves = (adir / "volume_curves.xml").read_text()
        hal = (root / "etc/data/hal_configs/audio_default.xml").read_text()
        self.assertIn("<soundcard>sof-rt5682</soundcard>", hal)
        self.assertIn("<audio-config-dir>sof-rt5682_mithrax</audio-config-dir>", hal)
        self.assertNotIn("sof-nau8825", hal)
        self.assertIn("<SoundCardName>hw:sofrt5682</SoundCardName>", cfg)
        self.assertIn("<PlaybackPCM>hw:sofrt5682,0</PlaybackPCM>", cfg)
        self.assertIn("<PlaybackPCM>hw:sofrt5682,1</PlaybackPCM>", cfg)
        self.assertIn("<CapturePCM>hw:sofrt5682,1</CapturePCM>", cfg)
        self.assertIn("<CapturePCM>hw:sofrt5682,99</CapturePCM>", cfg)
        self.assertIn("<FL>2</FL>", cfg)
        self.assertIn("<FR>3</FR>", cfg)
        self.assertNotIn("<FL>0</FL>", cfg)
        self.assertNotIn("<CaptureChannelMap>-1 -1 0 1", cfg)
        self.assertNotIn("<CaptureChannelMap>2 3 -1", cfg)
        self.assertNotIn("<CaptureChannelMap>0 1 -1", cfg)
        # DRAS ignores the CRAS text form. The default guard is the Spin 714 pair (FL=0, FR=1).
        with self.assertRaises(SystemExit):
            self.hooks.check_channel_maps(adir / "audio_config.xml")
        self.hooks.check_channel_maps(adir / "audio_config.xml", {"FL": 2, "FR": 3})
        vendor = (ROOT / "profiles/kano/vendor.py").read_text()
        self.assertIn('check_channel_maps(adir / "audio_config.xml", {"FL": 2, "FR": 3})', vendor)
        self.assertIn('check_channel_maps(adir / "audio_config.xml")\n', vendor)
        for i, pcm in ((1, 2), (2, 3), (3, 4), (4, 5)):
            self.assertIn(f"<PlaybackPCM>hw:sofrt5682,{pcm}</PlaybackPCM>", cfg)
            self.assertIn(f"<JackDev>sof-rt5682 HDMI/DP,pcm={pcm}</JackDev>", cfg)
        self.assertNotIn("SCOLine", cfg)
        self.assertNotIn("sofnau8825", cfg)
        hifi = (FIX / "mithrax-audio/HiFi.conf").read_text()
        self.assertIn('CaptureChannelMap "2 3 -1 -1 -1 -1 -1 -1 -1 -1 -1"', hifi)
        names = re.findall(r"cset \"name='([^']+)'", hifi)
        self.assertGreaterEqual(len(names), 8)
        for name in names:
            self.assertIn(f'name="{name}"', mix, name)
        self.assertIn('<ctl name="RECMIX1L CBJ Switch" value="1" />', mix)
        self.assertNotIn('value="on"', mix)
        self.assertNotIn('value="off"', mix)
        for match in re.finditer(r'<ctl name="([^"]*Switch[^"]*)" value="([^"]+)" />', mix):
            self.assertIn(match.group(2), ("0", "1"), match.group(0))
        self.assertNotIn("EQIIR1.0", mix)
        self.assertNotIn("eq_iir_bandsplit", mix)
        # Official CRAS curve, no Spin 714 DSM headroom (that subtraction is 475).
        speaker = curves.split('<reference name="Speaker">', 1)[1].split("</reference>", 1)[0]
        self.assertIn("<point>15,0</point>", speaker)
        self.assertNotIn("<point>15,-475</point>", speaker)
        headphone = curves.split('<reference name="Headphone">', 1)[1].split("</reference>", 1)[0]
        self.assertIn("<point>100,-750</point>", headphone)
        new, changed = self.hooks.expected(self.prof)
        self.assertIn(f"etc/audio/{CX34_DIR}/mixer_paths.xml", new)
        self.assertNotIn(f"etc/audio/{KANO_DIR}", new)
        self.assertIn("etc/data/hal_configs/audio_default.xml", changed)

    def test_cx34_option_rejects_other_values(self):
        for bad in ("yes", "2", "01", "true"):
            os.environ["GBOS_CX34_AUDIO"] = bad
            with self.assertRaises(SystemExit):
                self.hooks.cx34_audio_enabled()

    def test_cx34_topologies_are_runtime_pins_from_sof_bin(self):
        by_path = {f["path"]: f for f in self.prof["firmware"]}
        want = {
            "intel/sof-tplg/sof-adl-max98360a-rt5682.tplg": (
                "sof-bin-2025.12.2/sof-tplg/sof-adl-max98360a-rt5682.tplg",
                "52fab042fb589cecb009be56c3deda85d6ec2291d49e4b2bd95854b54b88be80",
                "MX98360A",
            ),
            "intel/sof-tplg/sof-adl-max98357a-rt5682.tplg": (
                "sof-bin-2025.12.2/sof-tplg/sof-adl-max98357a-rt5682.tplg",
                "380510a03d71f01c4db0229e2303ec44f77cd797436ff01427f1e419b296c3e3",
                "MX98357A",
            ),
            "intel/sof-tplg/sof-adl-max98360a-rt5682-2way.tplg": (
                "sof-bin-2025.12.2/sof-tplg/sof-adl-max98360a-rt5682-2way.tplg",
                "bbab86d5429e779d53ada965040141fe2deef8ded6ce55665c786904b913027a",
                "AUDIO_AMP-MAX98360_ALC5682VS_I2S_2WAY",
            ),
            "intel/sof-tplg/sof-adl-max98357a-rt5682-2way.tplg": (
                "sof-bin-2025.12.2/sof-tplg/sof-adl-max98357a-rt5682-2way.tplg",
                "4206d4cc53789b533ff26ab7d0466dda9cce05ae8779fde6195db28c162f9210",
                "AUDIO-AUDIO_MAX98357_ALC5682I_I2S_2WAY",
            ),
        }
        nau = by_path["intel/sof-tplg/sof-adl-max98373-nau8825.tplg"]
        self.assertEqual(nau["sha256"], "4beb29400d9beed0c80bcc11b3f4e82aad70a54d6e851638c81eb087a10d4de5")
        for key in ("add", "tail"):
            self.assertFalse(any("tplg_filename" in item for item in self.prof["cmdline"][key]))
        for path, (src, digest, marker) in want.items():
            pin = by_path[path]
            self.assertEqual(pin["from"], "sof-bin")
            self.assertEqual(pin["src"], src)
            self.assertEqual(pin["sha256"], digest)
            self.assertTrue(pin["requested_by"].startswith("runtime: "))
            self.assertIn(marker, pin["requested_by"])
            self.assertEqual(pin["loaded_by"], "")
            if path.endswith("-2way.tplg"):
                self.assertIn("Google_Brya", pin["requested_by"])
                self.assertIn("sof-pci-dev.c", pin["requested_by"])
            else:
                self.assertIn("RTL5682", pin["requested_by"])

    def test_kano_default_cmdline_matches_prechange_golden(self):
        prof, _normal, debug, quiet = kano_entries(["typec"])
        off = devprofile.apply_cx34_audio_cmdline(prof, _normal, debug, quiet, False)
        self.assertEqual(off[1], debug)
        self.assertEqual(off[2], quiet)
        self.assertEqual(bootloader_options(off[1]) + "\n",
                         (FIX / "cx34-cmdline/kano-typec-debug.options").read_text())
        self.assertEqual(bootloader_options(off[2]) + "\n",
                         (FIX / "cx34-cmdline/kano-typec-quiet.options").read_text())
        for opts in off:
            self.assertNotIn("dmic_num", bootloader_options(opts))
        self.assertEqual(devprofile.COMMAND_LINE_SIZE, 2048)
        self.assertEqual(devprofile.X86_BOOT_CMDLINE_MAX, 1973)
        self.assertEqual(devprofile.CMDLINE_HEADROOM, 64)
        self.assertEqual(devprofile.X86_BOOT_CMDLINE_MAX - devprofile.CMDLINE_HEADROOM, CMDLINE_LIMIT)
        self.assertEqual(devprofile.boot_cmdline_len(off[1]), 1892)
        self.assertEqual(devprofile.boot_cmdline_len(off[2]), 1800)
        self.assertTrue(devprofile.cmdline_within_limit(devprofile.boot_cmdline_len(off[1])))
        self.assertTrue(devprofile.cmdline_within_limit(devprofile.boot_cmdline_len(off[2])))
        zero = devprofile.apply_cx34_audio_cmdline(
            prof, _normal, debug, quiet, devprofile.gbos_flag_cx34_audio({"GBOS_CX34_AUDIO": "0"}))
        unset = devprofile.apply_cx34_audio_cmdline(
            prof, _normal, debug, quiet, devprofile.gbos_flag_cx34_audio({}))
        self.assertEqual(zero, off)
        self.assertEqual(unset, off)

    def test_cx34_cmdline_sets_dmic_num_once_and_fits(self):
        prof, normal, debug, quiet = kano_entries(["typec"])
        cx_n, cx_d, cx_q = devprofile.apply_cx34_audio_cmdline(prof, normal, debug, quiet, True)
        for opts in (cx_n, cx_d, cx_q):
            self.assertEqual(opts.count(DMIC_TOKEN), 1)
            self.assertEqual(bootloader_options(opts).count("dmic_num=4"), 1)
        # Quiet only gains the token. Debug is 17 bytes under the limit, and the
        # token is 36 bytes plus a space, so the two verbosity tokens come off.
        self.assertEqual(cx_q, quiet + [DMIC_TOKEN])
        self.assertEqual(cx_d, [o for o in debug if o not in ("ignore_loglevel", "loglevel=8")] + [DMIC_TOKEN])
        self.assertIn("trace_instance=boot_mapped^traceoff@trace", cx_d)
        self.assertIn("earlycon=uart8250,mmio32,0xfe03e000,115200n8", cx_d)
        self.assertIn("keep_bootcon", cx_d)
        self.assertIn("printk.devkmsg=on", cx_d)
        self.assertIn("loglevel=4", cx_q)
        self.assertTrue(entries_aligned(prof, cx_d, cx_q))
        debug_len = devprofile.boot_cmdline_len(cx_d)
        quiet_len = devprofile.boot_cmdline_len(cx_q)
        self.assertEqual(debug_len, 1902)
        self.assertEqual(quiet_len, 1837)
        self.assertLessEqual(debug_len, CMDLINE_LIMIT)
        self.assertLessEqual(quiet_len, CMDLINE_LIMIT)
        self.assertTrue(devprofile.cmdline_within_limit(debug_len))
        self.assertTrue(devprofile.cmdline_within_limit(quiet_len))
        self.assertGreaterEqual(devprofile.X86_BOOT_CMDLINE_MAX - debug_len, devprofile.CMDLINE_HEADROOM)
        image = (ROOT / "builder/image.py").read_text(encoding="utf-8")
        call = image.index("apply_cx34_audio_cmdline")
        self.assertLess(image.index("normal, debug, quiet = ec_variant_entries"), call)
        self.assertLess(call, image.index("assert devprofile.cmdline_within_limit"))
        self.assertLess(call, image.index('(OUT / "lapis-quiet.conf")'))
        self.assertEqual(image.count("apply_cx34_audio_cmdline"), 1)

    def test_cx34_cmdline_still_fits_when_ec_debug_is_already_full(self):
        prof, normal, debug, quiet = kano_entries(["drain"])
        self.assertEqual(devprofile.boot_cmdline_len(debug), 1909)
        cx_n, cx_d, cx_q = devprofile.apply_cx34_audio_cmdline(prof, normal, debug, quiet, True)
        for opts in (cx_n, cx_d, cx_q):
            self.assertEqual(opts.count(DMIC_TOKEN), 1)
        self.assertNotIn("trace_instance=boot_mapped^traceoff@trace", cx_d)
        self.assertNotIn("trace_instance=boot_mapped^traceoff@trace", cx_q)
        self.assertIn("earlycon=uart8250,mmio32,0xfe03e000,115200n8", cx_d)
        self.assertIn("keep_bootcon", cx_d)
        self.assertTrue(entries_aligned(prof, cx_d, cx_q))
        self.assertEqual(devprofile.boot_cmdline_len(cx_d), 1904)
        self.assertEqual(devprofile.boot_cmdline_len(cx_q), 1839)
        self.assertTrue(devprofile.cmdline_within_limit(devprofile.boot_cmdline_len(cx_d)))
        self.assertTrue(devprofile.cmdline_within_limit(devprofile.boot_cmdline_len(cx_q)))

    def test_other_profiles_keep_their_cmdline_and_reject_the_flag(self):
        for name in ("generic-x86", "amd-hx370", "rog-ally"):
            prof = devprofile.load(ROOT / "profiles" / name)
            base = devprofile.make_entries(prof, real_vendor_cmdline())
            off = devprofile.apply_cx34_audio_cmdline(
                prof, base["normal"], base["debug"], base["quiet"], False)
            self.assertEqual(off, (base["normal"], base["debug"], base["quiet"]))
            for opts in off:
                self.assertNotIn("dmic_num", bootloader_options(opts))
            with self.assertRaises(SystemExit) as caught:
                devprofile.apply_cx34_audio_cmdline(
                    prof, base["normal"], base["debug"], base["quiet"], True)
            self.assertIn("KANO-only", str(caught.exception))

    def test_cx34_flag_parser_accepts_only_unset_zero_and_one(self):
        self.assertFalse(devprofile.gbos_flag_cx34_audio({}))
        self.assertFalse(devprofile.gbos_flag_cx34_audio({"GBOS_CX34_AUDIO": "0"}))
        self.assertTrue(devprofile.gbos_flag_cx34_audio({"GBOS_CX34_AUDIO": "1"}))
        for bad in ("yes", "2", "01", "true"):
            with self.assertRaises(SystemExit):
                devprofile.gbos_flag_cx34_audio({"GBOS_CX34_AUDIO": bad})


if __name__ == "__main__":
    unittest.main()
