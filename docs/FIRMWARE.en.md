# Step 1: Switch the KANO to UEFI firmware

[繁體中文](FIRMWARE.md) | **English**

This is a translation of [FIRMWARE.md](FIRMWARE.md). If the two differ, the Chinese text is the reference.

The stock ChromeOS firmware boots only signed ChromeOS, so Googlebook needs **MrChromebox's UEFI Full ROM**. This step rewrites the firmware chip on the
mainboard and **carries a risk of bricking the machine**. This project deliberately does not provide a flashing tool: flashing is always left to MrChromebox's official script, and this document only gathers the steps KANO needs
in one place, with links to the official instructions (compared on 2026-10-13). If you run into a problem, or the two say different things, the official documentation is the authority.

- Official supported-devices table (KANO: both RW_LEGACY and UEFI Full ROM are supported; the method for disabling write protection is `CR50 (SuzyQ)`):
  <https://docs.mrchromebox.tech/docs/supported-devices.html>
- Disabling write protection: <https://docs.mrchromebox.tech/docs/firmware/wp/disabling.html>
- Firmware utility script: <https://docs.mrchromebox.tech/docs/fwscript.html>

## What you need

- An Acer Chromebook Spin 714, model CP714-1WN or CP714-2WN (they share the mainboard codenamed KANO; the 13th-gen CP714-2WN is also called Zydron), production version.
- A **SuzyQ** (CCD debug) cable: KANO's write protection is on the Cr50 security chip, and the method for KANO in the official supported-devices table is SuzyQ. The official CR50 instructions
  also mention other methods such as disconnecting the battery, but the KANO row of the supported-devices table lists only SuzyQ, and this document does not cover other methods.
- The machine must **not** be enrolled or managed by a school or company: the official documentation says CCD is locked on such devices, and neither the `gsctool` method nor the SuzyQ method can be used.
- A USB stick: for backing up the stock firmware (it is what you rely on if you want to go back to ChromeOS later).
- Keep the charger plugged in the whole time, with the battery at 50% or more.

## 1. Developer mode

Enter developer mode following Google's instructions (`Esc` + `Refresh` + power → `Ctrl+D`). **This erases all local data on ChromeOS.**
All the commands that follow are run after pressing `Ctrl+Alt+F2` (VT2) at the sign-in screen and logging in as `chronos`.

## 2. Run the read-only check first

Run in VT2:

```sh
curl -LO https://gitlab.com/aa22396584/googlebook-anywhere/-/raw/main/install/kano-check.sh && bash kano-check.sh
```

`kano-check.sh` only reads data and writes nothing. It checks:

- whether the model is KANO;
- whether the CPU is a production stepping;
- whether the HWID contains `TEST`;
- the current firmware, developer mode, write protection, battery level and charger.

If the result is `RESULT: STOP`, do not continue; if there are WARNs, find out the cause before continuing. `RESULT: UNKNOWN` means the CPU stepping/model or the firmware
was not recognized (for example the Raptor Lake CPU `family 6 model 186` of the 13th-gen CP714-2WN); this check cannot be used as a basis, so compare against MrChromebox's official documentation yourself. `RESULT: GO` (which appears only for 12th-gen Alder Lake-P stepping 3 or 4) only means
that this check **found no known blockers**; it does not guarantee that flashing will succeed: for flashing, MrChromebox's official script and documentation remain the authority.

The most important item is the **engineering sample** (CPU stepping lower than 3, or an HWID containing TEST). This is what this project observed on its development machine, not an official statement:
the machine this project was developed on is an engineering sample; the public firmware has no microcode for it, and flashing it gets stuck at memory initialization; its firmware had the microcode added by hand separately.

## 3. Disable write protection with SuzyQ

Follow the steps in the official "CR50" section (this is a summary; for the commands and their order, the official page is the authority):

1. **Open CCD**: run `sudo gsctool -a -o` in VT2 and, as prompted, press the power button several times within up to about five minutes (physical confirmation). On success it shows
   `PP Done!` and the machine reboots into **normal mode (developer mode is turned off)**; the official instructions say this is normal.
2. **Enter developer mode again** (same as step 1; local data is erased once more), then return to VT2 and log in as `chronos`.
3. Plug the USB-C end of the SuzyQ into the USB-C port on KANO's left side (toward the top) (only one port is the CCD port), and the USB-A end into one of KANO's own USB ports (the official default loopback connection).
   `ls /dev/ttyUSB*` should show three: `ttyUSB0`, `ttyUSB1` and `ttyUSB2`. If not, first flip the USB-C connector over and switch to the other port;
   if it still does not work, the official method is to plug the USB-A end into another computer and send the commands below from that computer.
4. Disable hardware write protection (including the at-boot setting, which also persists after Cr50 restarts):
   ```sh
   echo "wp disable" > /dev/ttyUSB0
   echo "wp disable atboot" > /dev/ttyUSB0
   ```
5. **Reset the CCD capabilities** (official step):
   ```sh
   echo "ccd reset factory" > /dev/ttyUSB0
   ```
   The official instructions say this sets the CCD capabilities (including `AllowUnverifiedRo`, `OverrideWP`, `FlashAP` and `OpenFromUSB`) to Always, **which is what lets you
   unbrick with SuzyQ later**. The cost: from then on, anyone who gets hold of this machine and a SuzyQ cable can disable write protection and reflash the firmware without physical confirmation.
6. Verify (VT2): `sudo gsctool -a -w` should show `Flash WP: forced disabled`, and `at boot:` should also be `forced disabled`;
   the CCD capabilities in `sudo gsctool -a -I` should be `Y`/`Always`; `crossystem wpsw_cur` should be `0`. Reboot once everything matches.

## 4. Run the MrChromebox script

The official instructions require running it as a normal user: **do not `sudo su` first**; run it directly as `chronos` in VT2:

```sh
cd; curl -LOf https://mrchromebox.tech/firmware-util.sh && sudo bash firmware-util.sh
```

1. Choose **Install/Update UEFI (Full ROM) Firmware**.
2. The script first asks whether to back up the stock firmware: **always back it up**, save it to the USB stick, and copy it to another computer as well.
3. When it finishes, shut down; on the next power-on you will see the UEFI firmware screen (official note: from then on the machine boots directly in UEFI mode and ChromeOS can no longer boot).

## 5. Afterwards

- Continue with step 2 of the [PC manual](PC.en.md#installation) (build the image) and step 3 (write the USB stick and boot).
- Googlebook itself does not update firmware: the firmware updaters have been removed from the image, and the related drivers are blocked as well (see SAFETY.en.md).
- When a production machine needs a UEFI firmware update, use only MrChromebox's official script and follow the official documentation; this project has not tested firmware updates.
- **On an engineering sample (CPU stepping lower than 3, or an HWID containing TEST), do not run any firmware update, and do not run MrChromebox's script either**: the public firmware has no microcode for it.
- To go back to ChromeOS: use the "Restore Stock Firmware" option of the MrChromebox script and point it at the backup saved in step 4.
