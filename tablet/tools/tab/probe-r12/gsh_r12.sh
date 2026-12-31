#!/system/bin/sh
# Run a shell command inside the probe-r12 guest slot environment (via run-as).
FILES=/data/user/0/dev.iml1s.googlebook.rehostboot/files
G="$FILES/guestroot"
O="$FILES/slot-out"
BF="$(cat "$O/binder.name" 2>/dev/null)"
N="$(cat "$O/native.dir" 2>/dev/null)"
[ -n "$BF" ] || { echo "gsh_r12: binder.name unavailable" >&2; exit 1; }
[ -d "$N" ] || { echo "gsh_r12: native.dir unavailable" >&2; exit 1; }

mkdir -p "$G/data/local/tmp/dalvik-cache" 2>/dev/null || true
chmod 0777 "$G/data/local/tmp" "$G/data/local/tmp/dalvik-cache" 2>/dev/null || true

BINDS=""
if [ -f "$FILES/slot-tawc.conf" ]; then
    while read -r kind src dst ro; do
        if [ "$kind" = "bind" ] && [ -n "$src" ] && [ -n "$dst" ]; then
            if [ "$ro" = "1" ]; then
                BINDS="$BINDS -b $src:$dst:ro"
            else
                BINDS="$BINDS -b $src:$dst"
            fi
        fi
    done < "$FILES/slot-tawc.conf"
fi

ZENV=""
if [ -f "$FILES/zygote-env.txt" ]; then
    ZENV="$(awk -F= '/^[A-Za-z_][A-Za-z0-9_]*=/{printf "export %s=\"%s\"; ", $1, substr($0, index($0,"=")+1)}' "$FILES/zygote-env.txt")"
fi

cd "$G" || exit 1

# Watchdog: cap command lifetime via /system/bin/timeout (zero post-exit delay; no background `sleep 1`
# child holding adbd's session pipe open for up to 1s after fast commands exit). Full UID sweep
# (`run-as <pkg> kill -9 -1`) additionally runs before every trial reset and package uninstall.
GSH_TIMEOUT=${GSH_TIMEOUT:-900}

exec /system/bin/timeout -s KILL "$GSH_TIMEOUT" env -i PATH=/system/bin:/apex/com.android.runtime/bin \
    LD_PRELOAD="$N/librhearly.so" RHSEC_CPU_ONLY=1 RH_TAWCROOT=1 \
    /system/bin/sh -c 'exec "$@"' sh \
    "$N/librhbroker_ctl.so" run "$BF" 2000 u:r:shell:s0 \
    "$N/librhsec.so" "$N/libtawcroot.so" -r "$G" $BINDS -- \
    /system/bin/sh -c 'export LD_PRELOAD="$1" RH_BINDER="$2" RH_TAWCROOT=1 RH_BROKER=none RH_ART_GC=CMC ANDROID_DATA=/data ANDROID_ROOT=/system USER_ID=2000 PATH=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:/system/bin:/vendor/bin; eval "$3"; if [ -f /data/system/environ/classpath ]; then while read -r op k v; do [ "$op" = export ] && export "$k=$v"; done < /data/system/environ/classpath; fi; shift 3; exec "$@"' sh \
    "$N/librhearly.so:$N/librhshim_binder.so:$N/librhshim.so" "$BF" "$ZENV" "$@"
