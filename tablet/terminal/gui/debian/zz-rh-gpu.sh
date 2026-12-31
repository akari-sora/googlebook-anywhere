# terminal/gui: GPU environment for the Terminal's login shells (see /etc/rh-gpu.env). Sourced after
# activate_display.sh, which sets the VM's software defaults.
if [ "$USER" = droid ] && [ -n "$PS1" ] && [ -r /etc/rh-gpu.env ]; then
    . /etc/rh-gpu.env
fi
