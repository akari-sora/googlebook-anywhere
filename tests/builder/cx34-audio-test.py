#!/usr/bin/env python3
"""Spin 714 DRAS files stay byte-identical; CX34 audio is GBOS_CX34_AUDIO=1.

Lapis 16658739 libhalconfig_rust looks up /vendor/etc/data/hal_configs/hal_config.xml
by SKU (ro.product.name / vendor sku / model). That file is not in the vendor image,
and the library says device probing is not supported in this build, so the HAL
falls back to audio_default.xml. It does not open audio_<card>.xml from the ALSA
card id. One image therefore cannot route both sof-nau8825 and sof-rt5682.
"""
import importlib.util
import os
import re
import shutil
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


def load_hooks():
    spec = importlib.util.spec_from_file_location("kano_hooks", ROOT / "profiles/kano/vendor.py")
    hooks = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(hooks)
    return hooks


def pinned_audio():
    rows = {}
    for line in (ROOT / "profiles/kano/audio-src.list").read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        dst, _src, digest = line.split()
        rows[dst] = digest
    return rows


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


if __name__ == "__main__":
    unittest.main()
