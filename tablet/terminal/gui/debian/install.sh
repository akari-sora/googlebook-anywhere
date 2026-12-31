#!/bin/sh
# Install the display pieces into the Terminal's Debian tree (run as root inside it, from this directory's copy):
#   install.sh [PREBUILT_RH_DISPLAY]
# rh-display: copied from PREBUILT (inputs row terminal-gui-rh-display) or built here (build.sh, apt).
# The systemctl stand-in (rh-vm-init writes one when missing) is replaced by one that starts rh-gui-start for
# `systemctl --user start weston`; everything else still goes to the real systemctl.
set -e
S=$(cd "$(dirname "$0")" && pwd)
if [ -n "${1:-}" ]; then install -m 755 "$1" /usr/local/bin/rh-display
elif [ ! -x /usr/local/bin/rh-display ]; then sh "$S/build.sh" /usr/local/bin; fi
install -m 755 "$S/rh-gui-start" /usr/local/bin/rh-gui-start
install -m 755 "$S/rh-xwayland" /usr/local/bin/rh-xwayland
install -m 644 "$S/zz-rh-gpu.sh" /etc/profile.d/zz-rh-gpu.sh
install -m 644 "$S/rh-gpu.env" /etc/rh-gpu.env
install -m 644 "$S/rh-audio.pa" /etc/pulse/rh-audio.pa
cat > /usr/local/bin/systemctl <<'SH'
#!/bin/sh
# rehost stand-in (rh-vm-init, terminal/gui): no systemd user manager here. The image's enable_display starts weston
# with `systemctl --user start weston`: that starts the native display stack (rh-gui-start) instead.
case " $* " in
    *" --user start weston "*|*" --user start weston.service "*)
        [ -x /usr/local/bin/rh-gui-start ] && exec /usr/local/bin/rh-gui-start
        exit 0 ;;
esac
exec /usr/bin/systemctl "$@"
SH
chmod 755 /usr/local/bin/systemctl
mkdir -p /tmp/.X11-unix && chmod 1777 /tmp/.X11-unix
echo "terminal/gui installed: $(ls /usr/local/bin/rh-display /usr/local/bin/rh-gui-start | tr '\n' ' ')"
