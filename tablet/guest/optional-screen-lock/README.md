# Skip button for the lock screen page of the setup

The setup of this system asks for a PIN and has no way past the page. In our guest a PIN cannot be set (README, "Keys and
passwords in the guest"), so without this file **nobody could finish the setup**.

A resource overlay for the system's Settings app. It changes one value,
`bool/config_hide_skip_security_options_in_suw`, from true to false. Settings then shows its own Skip button and its own
question "Skip anyway?".

- The APK is kept as base64 text, sha256 `23936a909cf3777539405f5c449cb3a3d28a65c92f0cef380f42fa4ce79ba236`. It is the file
  of the PC version, unchanged: `builder/setup/optional-screen-lock` of
  [googlebook-anywhere](https://gitlab.com/aa22396584/googlebook-anywhere). How it is made is in the README there.
- `tools/import/release_overlay.py` puts it into the overlay of the release as
  `product/overlay/GooglebookOptionalScreenLockOverlay.apk`.
