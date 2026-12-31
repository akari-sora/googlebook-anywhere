#!/system/bin/sh
# Phase C: dieted guest + declared Zygote app slots (:sys_ss + :slot00..39) under STOCK settings.
set -u
# To make an empty file: "true > FILE". ": > FILE" only where a start without that file is not wanted: ":" is a special built-in,
# and when its FILE cannot be opened the shell ends the whole script, "||" and "2>/dev/null" or not (test_may_fail_sh.py).
G=$FILES/guestroot
O=$FILES/slot-out
N=$NATIVE
MODE=${MODE:-angle_kgsl}
WARM=${WARM:-4}
mkdir -p "$O" || exit 2
[ -d "$G" ] || exit 2
cd "$G" || exit 2

# AppleDouble files from a Mac copy break libvintf (legacy round 11): delete them. They can only come with the staged
# root and overlay, never from the running guest, so one pass prunes the guest-written trees (guest /data and the
# data.*/metadata.* copies kept beside it grow every boot: three full passes made the warm-boot preflight grow from
# +14 s to +24 s in s4/s5).
# Wall-clock seconds with a fraction: /proc/uptime reads back unchanged here (s6: every interval came out 0.0).
now_s() { t=$(date +%s.%N); case $t in *N*) date +%s ;; *) echo "$t" ;; esac; }
ad_t0=$(now_s)
# (-delete would imply -depth, which disables -prune: list first, then remove.)
find "$G" \( -path "$G/data" -o -path "$G/data.*" -o -path "$G/metadata" -o -path "$G/metadata.*" \
    -o -path "$G/dev" -o -path "$G/proc" -o -path "$G/sys" -o -path "$G/tmp" \) -prune \
    -o -name '._*' -print 2>/dev/null > "$O/appledouble.list"
AD=$(wc -l < "$O/appledouble.list")
while IFS= read -r f; do rm -f "$f"; done < "$O/appledouble.list"
echo "appledouble_deleted=$AD seconds=$(awk -v a="$ad_t0" -v b="$(now_s)" 'BEGIN{printf "%.2f", b-a}') (one pass, guest-written trees pruned)" > "$O/appledouble.txt"
# Tab S9: every original Quartz file must match the 5,304-entry manifest before the first guest exec.
[ -f "$FILES/sha-guest.txt" ] || { echo "verify missing manifest: refusing to run" > "$O/sha.result"; cat "$O/sha.result"; exit 65; }
# Before it (tune ro.rh.image_back=1, default off): an original that became a second name. Android backs a program up before an
# update with a hard link; the path layer's stand-in for hard links moved the file into its store and left a link in the image, so
# every later start ended here (tawc.link_copy=1 keeps it from happening). Put back is a copy, and only when the entry is one of the
# store's, the store has the file, and its sum is the one the manifest wants for exactly this path; the copy's sum is read too. The
# store keeps its file, the backup is a name of it. Written under a new name, flushed, renamed: a cut leaves the entry as it was. The
# check below judges all files as always.
image_back() {
    [ "$(grep '^ro\.rh\.image_back=' "$FILES/tune.prop" 2>/dev/null | tail -n 1)" = ro.rh.image_back=1 ] || return 0
    ib_n=0; ib_link=0; ib_back=0
    while read -r h f; do
        ib_n=$((ib_n + 1))
        [ -L "$f" ] || continue
        ib_link=$((ib_link + 1))
        t=$(readlink "$f"); s=${t#tawcroot:link:}
        case $t in tawcroot:link:[0-9]*) ;; *) s= ;; esac
        case $s in ''|*[!0-9-]*) echo "slot-r12 image-back: $f: left, a link that is not the store's: $t"; continue ;; esac
        s=$FILES/tawcroot/link/$s
        if [ -L "$s" ] || [ ! -f "$s" ]; then echo "slot-r12 image-back: $f: left, not in the store: $t"; continue; fi
        [ "$(sha256sum < "$s" | cut -d' ' -f1)" = "$h" ] || { echo "slot-r12 image-back: $f: left, the store's file has other bytes: $t"; continue; }
        rm -f "$f.rhback"
        if cp -p "$s" "$f.rhback" && [ "$(sha256sum < "$f.rhback" | cut -d' ' -f1)" = "$h" ] && { fsync "$f.rhback" 2>/dev/null || sync; } && mv -f "$f.rhback" "$f"; then ib_back=$((ib_back + 1)); echo "slot-r12 image-back: $f: put back from $t"
        else rm -f "$f.rhback"; echo "slot-r12 image-back: $f: left, the copy failed"; fi
    done < "$FILES/sha-guest.txt"
    echo "slot-r12 image-back: looked at $ib_n originals, put back $ib_back, left $((ib_link - ib_back))"
}
# oat away begin
# Before the check (tune ro.rh.oat_away=1|2, default off): Android cleans up after its compiler once a day, while the device charges with a
# dark screen. It looks through every app's data and removes each file oat/ANY/NAME.odex, .vdex or .art that belongs to no program it knows:
# 256 originals of this image, and the check below then ends every later start. It asks for a folder named exactly "oat" and does not
# follow links (art: artd/path_utils.cc, libarttools/tools.cc). So each such folder becomes "oat.rh", and "oat" a link to it. 1: those of the
# manifest, and what the guest compiled for the image's programs; 2: those of installed programs too. Nothing is copied or opened, and the
# check reads through the link: a file that is gone or changed is still found. A link that leads elsewhere is put right when the folder is
# there, and that start checks every sum; without the folder a start with such originals ends. Cut between the two calls, "oat" is missing and
# "oat.rh" there: the next start goes on from that. Off, or with the ART variants of tab_s9_run.py (files/artvar, which look for "oat"): a
# guest that has such links (files/oat-away) gets its folders back.
# What it cannot do: the clean-up makes its list first and removes by name afterwards, so a move while it runs may come too late; what is gone
# stays gone; and an older app does not know "oat.rh", so after a cut it refuses until this one has started once. Only the check says what is there.
oat_away() {
    oa=$(sed -n 's/^ro\.rh\.oat_away=//p' "$FILES/tune.prop" 2>/dev/null | tail -n 1)
    case $oa in 1|2) ;; *) oa=0 ;; esac
    if [ "$oa" != 0 ] && [ -s "$FILES/artvar/home" ]; then oa=0; echo "slot-r12 oat-away: not beside files/artvar"; fi
    if [ ! -f "$FILES/oat-away" ]; then
        [ "$oa" != 0 ] || return 0
        true > "$FILES/oat-away" || { echo "slot-r12 oat-away: files/oat-away cannot be written, nothing is moved"; return 0; }
    fi
    set -- system*/framework product/framework vendor/framework system*/app/* product/app/* vendor/app/* \
        system*/priv-app/* product/priv-app/* vendor/priv-app/* apex/*/javalib apex/*/app/* apex/*/priv-app/*
    [ "$oa" = 1 ] || set -- "$@" data/app/*/*
    { sed -n 's|^.\{66\}\./\(.*\)/oat/.*|\1|p' "$FILES/sha-guest.txt"; printf '%s\n' "$@"; } | sort -u > "$O/oat-away.list" ||
        { echo "slot-r12 oat-away: no list of the folders, nothing is done"; return 0; }
    set --; oa_now=0; oa_left=0; oa_look=0
    while IFS= read -r d; do
        f=$d/oat; r=$f.rh
        if [ "$oa" = 0 ]; then
            if [ -L "$f" ] && [ -d "$r" ] && [ ! -L "$r" ]; then
                [ "$(readlink "$f")" = oat.rh ] || rm -f "$FILES/sha-guest.stat"
                rm -f "$f"
            fi
            if [ ! -L "$f" ] && [ ! -e "$f" ] && [ -d "$r" ] && [ ! -L "$r" ]; then mv "$r" "$f" && oa_now=$((oa_now + 1)); fi
            if [ -L "$r" ] || [ -e "$r" ]; then oa_left=$((oa_left + 1)); echo "slot-r12 oat-away: ./$r: left"; fi
            continue
        fi
        if [ ! -L "$f" ] && [ -d "$f" ] && [ ! -L "$r" ] && [ ! -e "$r" ]; then mv "$f" "$r" || true; fi
        if [ ! -L "$f" ] && [ ! -e "$f" ] && [ ! -L "$r" ] && [ -d "$r" ]; then
            if ln -s oat.rh "$f"; then oa_now=$((oa_now + 1)); else mv "$r" "$f" || true; fi
        fi
        if [ -L "$f" ]; then
            set -- "$@" "$f"
            if [ -L "$r" ] || [ ! -d "$r" ]; then oa_look=1; fi
        elif [ -e "$f" ] || [ -L "$r" ] || [ -e "$r" ]; then
            oa_left=$((oa_left + 1)); echo "slot-r12 oat-away: ./$f: left as it is"
        fi
    done < "$O/oat-away.list"
    if [ "$oa" = 0 ]; then
        [ $oa_left != 0 ] || rm -f "$FILES/oat-away"
        echo "slot-r12 oat-away: off, $oa_now folders back, $oa_left left"
        return 0
    fi
    # One readlink for all of them; one by one only when an answer is another one, or the folder of one is not there.
    if [ $# != 0 ] && { [ $oa_look = 1 ] || [ "$(readlink "$@" | grep -cx 'oat\.rh')" != $# ]; }; then
        for f; do
            oa_to=$(readlink "$f")
            if [ -d "$f.rh" ] && [ ! -L "$f.rh" ]; then
                [ "$oa_to" != oat.rh ] || continue
                rm -f "$FILES/sha-guest.stat"      # the next check reads every sum, also when this is cut here
                if rm -f "$f" && ln -s oat.rh "$f"; then echo "slot-r12 oat-away: ./$f led to $oa_to: put right, full check"; continue; fi
            fi
            oa_left=$((oa_left + 1)); echo "slot-r12 oat-away: ./$f leads to $oa_to, without a folder oat.rh of its own"
            if cut -c67- "$FILES/sha-guest.txt" | grep -qF "./$f/"; then
                echo "verify ./$f leads to $oa_to, without a folder oat.rh of its own: refusing to run" > "$O/sha.result"; cat "$O/sha.result"; exit 65
            fi
        done
    fi
    echo "slot-r12 oat-away: on, $# folders away, $oa_now of them now, $oa_left left"
}
oat_away
# oat away end
# Full SHA-256 of all 5,304 files (~13 s) after a restage, a manifest change, a size/mtime change or on request
# (files/sha-force-full); otherwise a fast pass that compares size and mtime of every entry with the listing taken
# right after the last full pass that succeeded. sha.result says which mode ran.
if [ -f "$FILES/sha-guest.txt" ]; then
    sha_t0=$(now_s)
    man_sha=$(sha256sum "$FILES/sha-guest.txt" | cut -d' ' -f1)
    stat_list() { cut -c67- "$FILES/sha-guest.txt" | tr '\n' '\0' | xargs -0 stat -c '%s %Y %n' 2>&1; }
    sha_mode=full
    if [ -f "$FILES/sha-guest.stat" ] && [ ! -f "$FILES/sha-force-full" ] &&
        [ "$(head -1 "$FILES/sha-guest.stat")" = "manifest $man_sha" ]; then
        stat_list > "$O/sha-now.stat"
        if tail -n +2 "$FILES/sha-guest.stat" | cmp -s - "$O/sha-now.stat"; then
            sha_mode=fast
            n=$(wc -l < "$FILES/sha-guest.txt" | tr -d ' ')
            echo "verify rc=0 ok=$n bad=0 entries=$n seconds=$(awk -v a="$sha_t0" -v b="$(now_s)" 'BEGIN{printf "%.1f", b-a}') mode=fast(size+mtime vs the last full pass)" > "$O/sha.result"
        else
            echo "fast check: size/mtime differ from the last full pass, running the full check" > "$O/sha-fast-miss.txt"
        fi
    fi
    if [ "$sha_mode" = full ]; then
        rm -f "$FILES/sha-guest.stat"
        image_back
        sha256sum -c "$FILES/sha-guest.txt" > "$O/sha.log" 2> "$O/sha.err"      # not into one file at once: the two run into each other's lines
        sha_rc=$?
        cat "$O/sha.err" >> "$O/sha.log"
        echo "verify rc=$sha_rc ok=$(grep -c ': OK$' "$O/sha.log") bad=$(grep -vc ': OK$' "$O/sha.log") entries=$(wc -l < "$FILES/sha-guest.txt") seconds=$(awk -v a="$sha_t0" -v b="$(now_s)" 'BEGIN{printf "%.1f", b-a}') mode=full" > "$O/sha.result"
        if grep -q '^verify rc=0 ok=5304 bad=0 entries=5304 ' "$O/sha.result"; then
            sync && { echo "manifest $man_sha"; stat_list; } > "$FILES/sha-guest.stat.tmp" && mv "$FILES/sha-guest.stat.tmp" "$FILES/sha-guest.stat"
            rm -f "$FILES/sha-force-full"
        fi
    fi
    cat "$O/sha.result"
    # originals begin
    # The app tells the person which it is (GuestExit.originals). "changed" makes a person delete everything, so it is said only of a file that
    # was read again to its end, twice, with the same wrong sum; "missing" only when the folder it stood in, or the nearest one that is there,
    # can be listed. Every other one that the check did not call OK is "unclear": not to be read at the moment, right when it is read again, or a
    # link of our own store that image_back could not put back. With those alone the app starts again as before. sha256sum -c calls all of them
    # FAILED, and its reading takes an error in the middle for the end, so cat reads the file first.
    grep -q '^verify rc=0 ok=5304 bad=0 entries=5304 ' "$O/sha.result" || {
        or_gone=0; or_new=0; or_not=0; or_dir=
        sed -n 's/: OK$//p' "$O/sha.log" > "$O/sha.ok"
        awk 'FILENAME == ARGV[1] { ok[$0]; next } !(substr($0, 67) in ok)' "$O/sha.ok" "$FILES/sha-guest.txt" > "$O/sha.notok"
        or_sum() { cat "$f" > /dev/null 2>&1 || return 1; s=$(sha256sum < "$f" 2> /dev/null) || return 1; s=${s%% *}; [ ${#s} = 64 ]; }
        while IFS= read -r l; do
            w=${l%% *}; f=${l#*  }
            if [ -e "$f" ] || [ -L "$f" ]; then
                if [ -f "$f" ] && or_sum && [ "$s" != "$w" ] && s1=$s && or_sum && [ "$s" = "$s1" ]; then or_new=$((or_new + 1)); else or_not=$((or_not + 1)); fi
                continue
            fi
            d=${f%/*}
            while [ ! -e "$d" ] && [ ! -L "$d" ] && [ "$d" != . ]; do d=${d%/*}; done
            if [ "$d" = "$or_dir" ] || { [ -x "$d" ] && ls "$d" > /dev/null 2>&1; }; then or_dir=$d; or_gone=$((or_gone + 1)); else or_not=$((or_not + 1)); fi
        done < "$O/sha.notok"
        echo "slot-r12 originals: missing $or_gone, changed $or_new, unclear $or_not" | tee -a "$O/sha.result"
        echo "ORIGINAL BYTES CHANGED: refusing to run" >> "$O/sha.result"; exit 65
    }
    # originals end
fi
cp "$N/librhinit.so" "$G/system/bin/rhinit" && chmod 755 "$G/system/bin/rhinit" || exit 2
cp "$N/librhslot_guest.so" "$G/system/lib64/librhslot_guest.so" && chmod 755 "$G/system/lib64/librhslot_guest.so" || exit 2
mkdir -p "$G/vendor/lib64" || exit 2
for vlib in librhearly.so librhshim.so librhshim_binder.so; do
    cp "$N/$vlib" "$G/vendor/lib64/$vlib" && chmod 755 "$G/vendor/lib64/$vlib" || exit 2
done
if [ -f "$FILES/rhapexd.jar" ]; then
    cp "$FILES/rhapexd.jar" "$G/vendor/framework/rhapexd.jar" || exit 2
fi
# Guest power HAL with the opt-in ADPF bridge (rhpower.cpp; inert unless ro.rh.hint_forward=1 via tune.prop).
if [ -f "$FILES/rh-power" ]; then
    cp "$FILES/rh-power" "$G/vendor/bin/hw/rh-power" && chmod 755 "$G/vendor/bin/hw/rh-power" || exit 2
fi
# Guest health HAL: with ro.rh.battery=1 it shows the battery of this device (rhbattery.h); without it the same values as ever.
if [ -f "$FILES/rh-health" ]; then
    cp "$FILES/rh-health" "$G/vendor/bin/hw/rh-health" && chmod 755 "$G/vendor/bin/hw/rh-health" || exit 2
fi
if [ -f "$FILES/rh-ss.rc" ]; then
    cp "$FILES/rh-ss.rc" "$G/vendor/etc/init/rh-ss.rc" || exit 2
fi
if [ -f "$FILES/rh-standins.rc" ]; then
    cp "$FILES/rh-standins.rc" "$G/vendor/etc/init/rh-standins.rc" || exit 2
fi
if [ -f "$FILES/rh-diet.rc" ]; then
    cp "$FILES/rh-diet.rc" "$G/vendor/etc/init/rh-diet.rc" || exit 2
fi
if [ -f "$FILES/gb-diet.sh" ]; then
    cp "$FILES/gb-diet.sh" "$G/vendor/etc/gb-diet.sh" && chmod 755 "$G/vendor/etc/gb-diet.sh" || exit 2
fi
# gone begin
# Files of the last guest that this script deletes have owners in the syscall layer's table, and the layer cannot see them go. So
# they go through `gone PATH...`: with tawc.owners_gone=1 (default off) it first writes down the inode numbers, of folders and of
# files with one name; a file that has another name lives on and keeps its owner. The layer's first session with a table drops those
# entries and then the list (third_party/tawcroot/include/owners_table.h). Without its last line "end" the list counts for nothing. One
# of an earlier start may name numbers that living files have by now: it goes first, with the switch off too.
OWNERS_GONE="$FILES/tawcroot/owners.gone"
rm -f "$OWNERS_GONE" "$OWNERS_GONE.new" || exit 2
GONE=off
if grep -qx 'tawc.owners_gone=1' "$FILES/tune.prop" 2>/dev/null && [ -f "$FILES/tawcroot/owners" ]; then GONE=on; fi
gone() {
    local p rc
    for p; do shift; if [ -e "$p" ] || [ -L "$p" ]; then set -- "$@" "$p"; fi; done
    [ $# != 0 ] || return 0
    if [ "$GONE" = on ]; then find "$@" \( -type d -o -links 1 \) -printf '%i\n' >> "$OWNERS_GONE.new" || GONE=failed; fi
    rm -rf "$@"; rc=$?
    [ $rc = 0 ] || [ "$GONE" = off ] || GONE=failed
    return $rc
}
gone_end() {    # after the last of them, before any session with a table
    if [ "$GONE" = on ] && echo end >> "$OWNERS_GONE.new" && mv "$OWNERS_GONE.new" "$OWNERS_GONE"; then
        echo "slot-r12 owners-gone: $(($(wc -l < "$OWNERS_GONE") - 1)) files and folders listed"
    else
        rm -f "$OWNERS_GONE.new" "$OWNERS_GONE" || exit 2
        [ "$GONE" = off ] || echo "slot-r12 owners-gone: NO LIST, their entries stay in the table"
    fi
    GONE=off
}
# gone end

# switch ro.rh.diet=1|2 (gb-diet.sh pkgs): the service and its allow line exist only while tune.prop
# turns the diet on or its ledger still lists changes to undo, so a boot with the switch off and no ledger is unchanged.
DIET_RC="$G/vendor/etc/init/rh-diet-pkgs.rc"
DIET_ON=
gone "$G/data/rh/diet.ran"
if grep -qE '^ro\.rh\.diet=[12]$' "$FILES/tune.prop" 2>/dev/null || [ -s "$G/data/rh/diet.ledger" ]; then
    DIET_ON=1
    # rhdiet_revert: the round's diet_revert gate starts it (setprop ctl.start) to undo the diet as root before stop
    # rhdiet_defer: the desktop loop starts it when the ledger has defer lines (ro.rh.diet_defer=1, gb-diet.sh)
    printf '%s\n' 'service rhdiet_pkgs /system/bin/sh /vendor/etc/gb-diet.sh pkgs' '    user root' '    group root shell' \
        '    seclabel u:r:shell:s0' '    disabled' '    oneshot' '' 'on zygote-start' '    start rhdiet_pkgs' '' \
        'on property:sys.boot_completed=1' '    start rhdiet_pkgs' '' \
        'service rhdiet_revert /system/bin/sh /vendor/etc/gb-diet.sh pkgs-revert' '    user root' '    group root shell' \
        '    seclabel u:r:shell:s0' '    disabled' '    oneshot' '' \
        'service rhdiet_defer /system/bin/sh /vendor/etc/gb-diet.sh defer-end' '    user root' '    group root shell' \
        '    seclabel u:r:shell:s0' '    disabled' '    oneshot' > "$DIET_RC" || exit 2
    echo "slot-r12 diet: rhdiet_pkgs on ($(grep -E '^ro\.rh\.diet' "$FILES/tune.prop" 2>/dev/null | tr '\n' ' ')ledger_lines=$(cat "$G/data/rh/diet.ledger" 2>/dev/null | wc -l | tr -d ' ')" \
        "starts=$(grep ' diet start level=' "$G/data/rh/log/diet.log" 2>/dev/null | grep -vc ' late=1 '))"   # those in the log before this one: diet_verdict.py
else
    rm -f "$DIET_RC"
fi
# switch ro.rh.hide_dead=1: four launcher entries that cannot work here are off for every user (the list and the reasons: hide-dead.xml).
# The package manager reads the file at each start, so without the switch they are back. The list comes with the app: a guest that an
# older version made has none. Without it the start goes on, and its log says so.
HIDE="$G/vendor/etc/sysconfig/rh-hide-dead.xml"
if ! grep -qx 'ro.rh.hide_dead=1' "$FILES/tune.prop" 2>/dev/null; then
    rm -f "$HIDE"
elif cp "$FILES/hide-dead.xml" "$HIDE.new" 2>/dev/null && mv -f "$HIDE.new" "$HIDE"; then
    echo "slot-r12 hide-dead: on"
else
    rm -f "$HIDE.new" "$HIDE"
    echo "slot-r12 hide-dead: NO LIST ($([ -f "$FILES/hide-dead.xml" ] && echo "copy failed" || echo "not in the app")), the four entries stay visible"
fi
# switch ro.rh.artvar=<name> (tab_s9_run.py artvar): the guest-written ART files (odex/vdex/art next
# to the APKs, */oat/arm64/*, not the image's own: files/artvar/image.list) come from one store files/artvar/<name>/,
# put in as hard links (no copy; no per-syscall bind lookups in tawcroot), so the ART cache can be A/B'd within one
# session although artd's output is permanent in the root: none (no guest-written ART file), sp (t12 speed-profile
# pass), fa (full AOT). Without the key the root goes back to files/artvar/home. Nothing happens before
# `artvar capture` made a store, and a boot whose variant is already in place does no file work.
AV="$FILES/artvar"
if [ -s "$AV/home" ]; then
    av_want=$(sed -n 's/^ro\.rh\.artvar=//p' "$FILES/tune.prop" 2>/dev/null | tail -1)
    [ -n "$av_want" ] || av_want=$(cat "$AV/home")
    av_cur=$(cat "$AV/current" 2>/dev/null)
    av_note="in place"
    if [ "$av_want" != "$av_cur" ]; then
        if [ "$av_want" = none ] || [ -f "$AV/$av_want.list" ]; then
            ( cd "$G" && find system system_ext product apex -path '*/oat/arm64/*' -type f 2>/dev/null |
                  grep -vxF -f "$AV/image.list" | xargs rm -f ) || exit 2
            if [ "$av_want" != none ]; then cp -al "$AV/$av_want/." "$G/" || exit 2; fi
            echo "$av_want" > "$AV/current"
            av_note="swapped, $(cd "$G" && find system system_ext product apex -path '*/oat/arm64/*' -type f \
                2>/dev/null | grep -cvxF -f "$AV/image.list") guest-written ART files now"
        else
            av_note="no store '$av_want', left ${av_cur:-unset} in place"; av_want=$av_cur
        fi
    fi
    echo "slot-r12 artvar: ${av_want:-unset} (was ${av_cur:-unset}) $av_note"
fi
if [ -f "$FILES/rh-graphics" ]; then
    cp "$FILES/rh-graphics" "$G/vendor/bin/hw/rh-graphics" && chmod 755 "$G/vendor/bin/hw/rh-graphics" || exit 2
fi
# Turnip A/B (tab_s9_run.py turnip): files/vulkan.kgsl.so replaces the staged Turnip for this boot; the
# staged copy is saved once as files/vulkan.kgsl.so.staged and restored on every boot without an override. Turnip is
# not in sha-guest.txt (overlay, not an original file), so this does not touch the integrity check.
K="$G/vendor/lib64/hw/vulkan.kgsl.so"
if [ -f "$FILES/vulkan.kgsl.so" ]; then
    [ -f "$FILES/vulkan.kgsl.so.staged" ] || cp "$K" "$FILES/vulkan.kgsl.so.staged" || exit 2
    cp "$FILES/vulkan.kgsl.so" "$K" && chmod 644 "$K" || exit 2
elif [ -f "$FILES/vulkan.kgsl.so.staged" ] && ! cmp -s "$FILES/vulkan.kgsl.so.staged" "$K"; then
    cp "$FILES/vulkan.kgsl.so.staged" "$K" && chmod 644 "$K" || exit 2
fi
echo "slot-r12 turnip: $(sha256sum "$K" | cut -c1-8)"

# Fresh volatile state per boot on a retained root (as tools/boot/run-boot.sh does; a real device gets new
# tmpfs mounts): sockets, property area (property_info stays), binderfs nodes, linkerconfig and tmp. /data persists.
# Without this the second boot's linkerconfig aborted on its existing output (exit 66).
set --
for f in "$G"/dev/__properties__/*; do [ "${f##*/}" = property_info ] || set -- "$@" "$f"; done
gone "$G/dev/socket" "$G/dev/binderfs" "$G/linkerconfig" "$G/tmp" "$@"
set --
# This boot's guest logcat starts empty (the bootanimation guard below reads it).
if [ -f "$G/data/rh/log/guest-logcat.txt" ]; then
    gone "$G/data/rh/log/guest-logcat.prev.txt"
    mv "$G/data/rh/log/guest-logcat.txt" "$G/data/rh/log/guest-logcat.prev.txt"
fi
# Its size (tune ro.rh.log_mb=N, default off): logcat begins a new file after N MB and keeps two older ones, so a start has at most 3 N MB and
# of the start before the last two files stay. Without it a guest that runs all day writes some hundred MB and more: nothing ends the file.
# A round that reads a whole start lays files/log-whole there before it: no limit, for that one start, whoever makes it. Who reads while the guest
# runs has to look into guest-logcat.txt.1 and .2 as well.
LOG="$G/data/rh/log/guest-logcat"; LOG_RC="$G/vendor/etc/init/rh-r11log.rc"
gone "$LOG.prev.1.txt" "$LOG.txt.2"
[ ! -f "$LOG.txt.1" ] || mv "$LOG.txt.1" "$LOG.prev.1.txt"
LOG_MB=$(sed -n 's/^ro\.rh\.log_mb=\([1-9][0-9]\{0,2\}\)$/\1/p' "$FILES/tune.prop" 2>/dev/null | tail -n 1)
[ ! -f "$FILES/log-whole" ] || { LOG_MB=; rm -f "$FILES/log-whole"; }
if [ -f "$LOG_RC" ]; then
    sed "s|^\(service logdump .*guest-logcat\.txt\).*|\1${LOG_MB:+ -r $((LOG_MB * 1024)) -n 2}|" "$LOG_RC" > "$O/rh-r11log.rc.tmp" && [ -s "$O/rh-r11log.rc.tmp" ] && chmod 644 "$O/rh-r11log.rc.tmp" &&
        { cmp -s "$O/rh-r11log.rc.tmp" "$LOG_RC" || mv "$O/rh-r11log.rc.tmp" "$LOG_RC"; } || echo "slot-r12 log: its limit could not be written, it stays as it was"
    echo "slot-r12 log: $(grep -o 'guest-logcat.txt.*' "$LOG_RC")"
fi

# P1 (tune ro.rh.standins_one=1, default off; needs ro.rh.slot_exit=1): fewer child processes for Android's limit of 32.
# The eight Java stand-ins and the touch, key and IME helpers are threads of one guest process in the declared
# :sys_standins slot (service rhone); the setup after boot is a one-shot guest service (gb-diet.sh setup); rhinit watches
# the boot animation; and this script becomes rhinit at its end, so no shell, timeout or rhbroker_ctl stays behind.
# The setup's state lives in the guest (data/rh/setup) for such a boot and is copied back at the start of the next one.
ONE=0
HWREADY="$FILES/hwkbd-ready"
SETUP="$G/data/rh/setup"
if [ -f "$SETUP/conf" ]; then
    for f in rhime.installed rhime-prev hwkbd-hide-dialogs; do
        if [ -f "$SETUP/$f" ]; then cp "$SETUP/$f" "$FILES/$f" || exit 2; else rm -f "$FILES/$f"; fi
    done
    for f in conf rhime.installed rhime-prev hwkbd-hide-dialogs hwkbd-ready rhime.apk rhime.want; do gone "$SETUP/$f"; done
fi
if grep -qx 'ro.rh.standins_one=1' "$FILES/tune.prop" 2>/dev/null; then
    grep -qx 'ro.rh.slot_exit=1' "$FILES/tune.prop" || { echo "slot-r12 standins-one: needs ro.rh.slot_exit=1: refusing to run"; exit 64; }
    ONE=1
    HWREADY="$SETUP/hwkbd-ready"
    mkdir -p "$SETUP" || exit 2
    echo "slot-r12 standins-one: on"
fi

# P2 (tune ro.rh.slot_daemons=1, default off; needs ro.rh.standins_one=1, because rh-graphics cannot spawn its touch
# injector from a slot): nine long-lived daemons run in the app's declared :sys_* service processes instead of as child
# processes. The slots are listed in SlotMain.DAEMON_SLOTS too: the app binds them while this script still prepares.
# keystore2, keymint and gatekeeperd (keys, PIN) are not in the list.
SLOTD=""
if grep -qx 'ro.rh.slot_daemons=1' "$FILES/tune.prop" 2>/dev/null; then
    [ "$ONE" = 1 ] || { echo "slot-r12 slot-daemons: needs ro.rh.standins_one=1: refusing to run"; exit 64; }
    SLOTD="servicemanager:sys_sm logd:sys_logd system_suspend:sys_suspend vendor.graphics-rh:sys_gfx surfaceflinger:sys_sf
        installd:sys_installd vendor.health-rh:sys_health vendor.power-rh:sys_power gpu:sys_gpu"
    echo "slot-r12 slot-daemons: on"
fi

# Sound (tune ro.rh.sound=1, default off): Google's audioserver in place of the audio stand-in, with our playback-only
# audio HAL (guest/hal/audio) inside rh-power; the host app plays its samples (rhsound_host.cpp). Off: all of it is
# removed again. The HAL must be declared in VINTF (the server asks only for declared ones), and its domain is rh-power's.
# Media starts at 8 of 15 in the guest (-21 dB; its own default, 5, is -32 dB), never at full volume; what the user sets is kept.
SOUND=0
SND_RC="$G/vendor/etc/init/rh-sound.rc"; SND_VINTF="$G/vendor/etc/vintf/manifest/rh-sound.xml"
if grep -qx 'ro.rh.sound=1' "$FILES/tune.prop" 2>/dev/null; then
    [ -f "$FILES/librhsoundhal.so" ] || { echo "slot-r12 sound: no librhsoundhal.so: refusing to run"; exit 2; }
    SOUND=1
    cp "$FILES/librhsoundhal.so" "$G/vendor/lib64/librhsoundhal.so" && chmod 755 "$G/vendor/lib64/librhsoundhal.so" || exit 2
    printf '%s\n' 'service rhaudioserver /system/bin/audioserver' '    class main' '    user audioserver' \
        '    group audio camera drmrpc media mediadrm net_bt net_bt_admin net_bw_acct wakelock' \
        '    seclabel u:r:audioserver:s0' \
        'on early-init' '    setprop ro.config.media_vol_default 8' > "$SND_RC" || exit 2
    mkdir -p "$G/vendor/etc/vintf/manifest" || exit 2
    printf '%s\n' '<manifest version="8.0" type="device">' \
        '    <hal format="aidl">' '        <name>android.hardware.audio.core</name>' '        <version>4</version>' \
        '        <fqname>IModule/default</fqname>' '        <fqname>IConfig/default</fqname>' '    </hal>' \
        '    <hal format="aidl">' '        <name>android.hardware.audio.effect</name>' '        <version>4</version>' \
        '        <fqname>IFactory/default</fqname>' '    </hal>' '</manifest>' > "$SND_VINTF" || exit 2
    echo "slot-r12 sound: on"
else
    rm -f "$G/vendor/lib64/librhsoundhal.so" "$SND_RC" "$SND_VINTF"
fi

# Lid (tune ro.rh.lid_open=1, default off; sound brings it): the guest has no lid switch, InputManager answers "unknown",
# and Google's desktop code takes that for a closed lid: it disables every wake lock, mutes the audio server and sends a
# media pause. State 2 is OPEN.
LID=$SOUND
! grep -qx 'ro.rh.lid_open=1' "$FILES/tune.prop" 2>/dev/null || LID=1
LID_RC="$G/vendor/etc/init/rh-lid.rc"
if [ "$LID" = 1 ]; then
    printf '%s\n' 'service rhlid /system/bin/cmd device_state base-state 2' '    user shell' '    group shell' '    disabled' \
        '    oneshot' '    seclabel u:r:shell:s0' 'on property:sys.boot_completed=1' '    start rhlid' > "$LID_RC" || exit 2
    echo "slot-r12 lid: open"
else
    rm -f "$LID_RC"
fi

# Bluetooth that is there but off (tune ro.rh.bt_off=1, default off; needs standins_one): the guest has no Bluetooth, and opening
# the Sound page of its Settings then crashes Settings again and again, about five times a second, without end (LocalMediaManager
# stays half made without an adapter). One more stand-in answers "off" (call 3, getState: 10); only programs
# of the domain system_app (Settings and a few more) may look it up.
BT_OFF=0
if [ "$ONE" = 1 ] && grep -qx 'ro.rh.bt_off=1' "$FILES/tune.prop" 2>/dev/null; then BT_OFF=1; fi

# USB without a device (tune ro.rh.usb_none=1, default off; needs standins_one): Android starts its USB service only where the
# device declares USB, and the Battery page of Google's Settings asks for the list of USB devices without looking whether there is a
# service: it crashed each time it was opened. One more stand-in answers zeros: no device, no port, no listener taken. Only
# programs with the system's own number may look it up (Settings is one); for every other one there is no USB service, as before.
USB_NONE=0
if [ "$ONE" = 1 ] && grep -qx 'ro.rh.usb_none=1' "$FILES/tune.prop" 2>/dev/null; then USB_NONE=1; fi

# No camera (tune ro.rh.camera_none=1, default off; needs standins_one): we do not start Android's camera service, and every program
# that once asked for a camera then looks for it again each second, as long as it lives; one that uses the old camera class waits for it without end. One more
# stand-in answers what the real service says on a device without cameras: none in the list, nobody to call back, no maker's extras (11, 12). Whoever
# asks for one by its number all the same gets error 4, "disconnected": the CameraAccessException that a program has to catch, the one it gets today.
# The image's rules for the camera service hold for it as they are (guest/policy/rehost.table, cameraserver). The numbers are the calls of
# ICameraService in the guest's own framework.jar: 2 getCameraInfo, 3 connect, 4 connectDevice, 10 getCameraCharacteristics, 11 getCameraVendorTagDescriptor,
# 12 getCameraVendorTagCache, 13 getLegacyParameters, 16 to 18 the torch, 23 createDefaultRequest, 24 and 25 a session's settings.
CAMERA_NONE=0
if [ "$ONE" = 1 ] && grep -qx 'ro.rh.camera_none=1' "$FILES/tune.prop" 2>/dev/null; then CAMERA_NONE=1; fi

# Guest hardware keyboard (rehost-term, switch ro.rh.term_hwkbd=1, default off): a placeholder /dev/input/event9 that
# tawcroot (src/rhkbd.c) opens as a stream from the host app's key server (sf_present_r12.cpp kbd), so the guest
# EventHub sees an external (USB) alphabetic keyboard and host keys arrive as evdev events: Configuration.keyboard QWERTY,
# Gboard does not raise itself on the first key and the window does not move. Off: no node, the injector path.
# The node appears only after boot_completed (key injector block below), after hide_error_dialogs=1: a keyboard in
# the configuration turns on ActivityTaskManager's error dialogs (mShowDialogs needs keys, touch or nav; the guest
# has none today), and at systemReady that showed the "internal problem" build-fingerprint dialog, rendered by
# system_server itself (AVD: mapper abort, boot loop). EventHub sees the node through its /dev/input watch.
# ro.rh.term_hwkbd=2 (K-mirror): the node follows the host's physical keyboard. After boot_completed this writes
# files/hwkbd-ready = mirror and the host app (SlotMain KbdMirror: InputManager list + listener) creates the node
# while a host alphabetic keyboard is attached and removes it when it goes; no host keyboard = the old path.
rm -f "$G/dev/input/event9" "$FILES/hwkbd-ready"
HWKBD=0
if grep -qx 'ro.rh.term_hwkbd=[12]' "$FILES/tune.prop" 2>/dev/null; then
    HWKBD=$(sed -n 's/^ro\.rh\.term_hwkbd=\([12]\)$/\1/p' "$FILES/tune.prop" | tail -n 1)
    mkdir -p "$G/dev/input" || exit 2
    # Early attach: before system_server, so the configuration has the keyboard from the start and nothing
    # relayouts at login (t16 K2: the node came 0.2 s after boot_completed, at the login tap; the taskbar never came).
    # Needs hide_error_dialogs=1 already in the guest settings (marker: an earlier switch-on boot set it), or the
    # keyboard would turn on systemReady's build-fingerprint dialog; the first switch-on boot still attaches late.
    HWKBD_EARLY=0
    if [ -f "$FILES/hwkbd-hide-dialogs" ]; then
        HWKBD_EARLY=1
        if [ "$HWKBD" = 1 ]; then : > "$G/dev/input/event9" || exit 2; else echo mirror > "$HWREADY" || exit 2; fi
    fi
    if [ "$HWKBD" = 2 ]; then echo "slot-r12 hwkbd: mirror (host keyboard decides; early=$HWKBD_EARLY)"
    else echo "slot-r12 hwkbd: on (early=$HWKBD_EARLY)"; fi
else
    rmdir "$G/dev/input" 2>/dev/null   # left by an earlier switch-on boot: off is exactly the old tree
    echo "slot-r12 hwkbd: off"
fi

# Pass-through guest IME (rehost-term, switch ro.rh.ime=rh, default off): after boot_completed (key injector block)
# files/rhime.apk (guest/ime, from the APK assets) is installed in the guest if changed, and dev.iml1s.rehost.ime
# becomes user 10's input method (enabled list + default); the previous values are kept in files/rhime-prev and put
# back by the next boot without the switch. Gboard stays installed.
RHIME=0
if grep -qx 'ro.rh.ime=rh' "$FILES/tune.prop" 2>/dev/null; then
    RHIME=1
    echo "slot-r12 ime: rh (selected after boot_completed)"
else
    echo "slot-r12 ime: stock"
fi

# Chrome's renderer path (chrome-path, switch ro.rh.chrome_javaless=0|1; default unset: nothing written). 0 puts
# --javaless-renderers=disabled into the guest's Chrome command-line file (renderers run in our slot processes, not as
# host child processes), 1 =enabled; other content is kept. Here, before the boot, so before any Chrome process. A later
# boot without the property removes only what an earlier one added (marker files/chrome-javaless).
# Written beside it and renamed, and only when something changes: if that fails, the older whole file stays, the start goes
# on, and one line says WARN (tools/avd/full-run/start_log.py names it, so a full run with it is red).
CL="$G/data/local/chrome-command-line"
CJ=$(sed -n 's/^ro\.rh\.chrome_javaless=\([01]\)$/\1/p' "$FILES/tune.prop" 2>/dev/null | tail -n 1)
# ro.rh.chrome_javaless_ask=1 (default off), beside chrome_javaless=0: the switch keeps Chrome's pages out of Android's 32 child
# processes. Where the owner has switched that limit off ("Disable child process restrictions", developer options, Android 14 and
# later) it is not needed. Read anew at every start, in Android's own order (FeatureFlagUtils.isEnabled): a global setting, if there is
# one (SlotMain.java reads it: RH_CHILD_SETTING, "none" or its value), else the property that the developer options write. Only a plain
# "false" counts as off. Not set, not readable (an empty answer), an older Android, any other word: our switch stays in Chrome's file.
if [ "$CJ" = 0 ] && [ "$(sed -n 's/^ro\.rh\.chrome_javaless_ask=\([01]\)$/\1/p' "$FILES/tune.prop" 2>/dev/null | tail -n 1)" = 1 ]; then
    cl_set=${RH_CHILD_SETTING:-unread}
    cl_prop=$(getprop persist.sys.fflag.override.settings_enable_monitor_phantom_procs 2>/dev/null) || cl_prop=unread
    cl_read="setting $(printf %s "$cl_set" | tr -cd 'A-Za-z0-9_' | cut -c1-16), property $(printf %s "${cl_prop:-none}" | tr -cd 'A-Za-z0-9_' | cut -c1-16), Android API $(printf %s "${HOST_SDK:-unknown}" | tr -cd 'A-Za-z0-9_' | cut -c1-16)"
    case $cl_set:$cl_prop in false:*|none:false) cl_off=1 ;; *) cl_off=0 ;; esac
    if [ $cl_off = 1 ] && [ "${HOST_SDK:-0}" -ge 34 ] 2>/dev/null; then
        CJ=
        echo "slot-r12 chrome-javaless-ask: off ($cl_read): Android does not end child processes, Chrome's file goes without our switch"
    else
        echo "slot-r12 chrome-javaless-ask: not off ($cl_read): our switch stays in Chrome's file"
    fi
fi
cl_write() {
    cl_was=
    if [ -e "$CL" ]; then cl_was=$(cat "$CL") || return 1; fi     # not to be read, or a folder: hands off
    cl_new=$(printf '%s\n' "$cl_was" | sed 's/[[:blank:]]*--javaless-renderers=[^[:space:]]*//g') || return 1
    if [ -n "$CJ" ]; then
        cl_new=$(printf '%s\n' "${cl_new:-_}" | sed "1s/\$/ --javaless-renderers=$CJV/") || return 1
        # the mark first: a file with our switch and no mark would keep the switch for ever
        [ -f "$FILES/chrome-javaless" ] || true > "$FILES/chrome-javaless" || return 1
    elif [ "$(printf %s "$cl_new" | tr -d '[:space:]')" = _ ]; then
        rm -f "$CL"; return         # nothing but the program name left: the file was ours
    fi
    [ "$cl_new" != "$cl_was" ] || return 0
    rm -f "$CL.tmp"
    mkdir -p "$G/data/local" && printf '%s\n' "$cl_new" > "$CL.tmp" && [ "$(cat "$CL.tmp")" = "$cl_new" ] && mv -f "$CL.tmp" "$CL"
}
if [ -n "$CJ" ] || [ -f "$FILES/chrome-javaless" ]; then
    case $CJ in 0) CJV=disabled ;; 1) CJV=enabled ;; *) CJV=unset ;; esac
    if ! cl_write; then
        rm -f "$CL.tmp"
        echo "slot-r12 chrome-javaless: WARN not written, wanted $CJV, the file stays: $(head -n 1 "$CL" 2>/dev/null | cut -c1-120)"
    elif [ -n "$CJ" ]; then
        echo "slot-r12 chrome-javaless: $CJV"
    else
        rm -f "$FILES/chrome-javaless"
        echo "slot-r12 chrome-javaless: unset (ours removed)"
    fi
fi

# tawcroot switches (third_party/tawcroot/include/tune.h): the tawc.* lines of tune.prop and every
# key=value line of $FILES/tawc-tune go to $FILES/tawcroot-tune (prefix dropped), read at every tawcroot entry; the
# guest never sees them. stats=1 runs the stats-built runtimes (measurement only), which count every trap into
# $FILES/tawcroot-stats (static) and tawcroot-stats-slot (slots).
TWLIB=libtawcroot.so
LAYER_LIST=$({ grep '^tawc\.' "$FILES/tune.prop" 2>/dev/null; grep '=' "$FILES/tawc-tune" 2>/dev/null; } | sed 's/^tawc\.//')
# Removing a guest user is one set of three switches: ro.rh.gk_remove (the user's keys and settings rows), ro.rh.user_folders (the
# folders and our crash notes) and tawc.user_dirs (then nobody but root makes a folder of a user, so none comes back). They run together
# and with standins_one, which can ask Android whether the user is going, or not at all: a part alone leaves what the others take away.
# ON = the last word of the lists is exactly 1 for each of the three. A mix is all three off, one line says so, and the start goes on.
# What was checked is what runs: every mention of the three goes out of both outputs, and the result, on or off, is written here and at
# "rh-tune end" below: a ro. property that has a value keeps it for the whole start. The layer reads a list by words and only its first 511 bytes, so its line stands first.
# With the set comes the layer's switch fd_delete (tune.h), whatever the lists say of it: our part asks an open folder whose it is and
# deletes in it, and without that switch the layer would delete by the folder's name of a moment ago. Nobody has to list it.
# ro.rh.removal_parts=1 is for our tests alone and in no default: what is listed runs as it is listed, all three without fd_delete too.
tune_last() { awk -v k="$1" '{ p = index($0, "="); if (!p) next; n = substr($0, 1, p - 1); v = substr($0, p + 1)
    gsub(/^[ \t\r]+|[ \t\r]+$/, "", n); gsub(/^[ \t\r]+|[ \t\r]+$/, "", v) } n == k { last = v } END { print last }' "$FILES/tune.prop" 2>/dev/null; }
RM_GK=$(tune_last ro.rh.gk_remove)
RM_FOLDERS=$(tune_last ro.rh.user_folders)
RM_DIRS=$(printf '%s\n' "$LAYER_LIST" | tr ' ,\t\r' '\n\n\n\n' | sed 's/^tawc\.//' | awk -F= '$1 == "user_dirs" { last = index($0, "=") ? substr($0, 11) : "a bare word" } END { print last }')
RM_PARTS=$(tune_last ro.rh.removal_parts) RM_ASKED="" RM_WORDS=user_dirs
for kv in "ro.rh.gk_remove=$RM_GK" "ro.rh.user_folders=$RM_FOLDERS" "tawc.user_dirs=$RM_DIRS"; do
    case "${kv#*=}" in ''|0) ;; *) RM_ASKED="$RM_ASKED${RM_ASKED:+, }$kv" ;; esac
done
if [ "$ONE,$RM_GK,$RM_FOLDERS,$RM_DIRS" = 1,1,1,1 ] && [ "$RM_PARTS" != 1 ]; then
    RM_WORDS="user_dirs|fd_delete"
    echo "slot-r12 removal: on"
elif [ -z "$RM_ASKED" ]; then
    RM_GK=0 RM_FOLDERS=0 RM_DIRS=0
    echo "slot-r12 removal: off"
elif [ "$ONE,$RM_PARTS" = 1,1 ]; then
    echo "slot-r12 removal: parts, for a test: $RM_ASKED"
else
    RM_GK=0 RM_FOLDERS=0 RM_DIRS=0
    echo "slot-r12 removal: OFF, the list has only $RM_ASKED; the three go together and need ro.rh.standins_one=1"
fi
# Shared storage (below) deletes the folders of apps that are gone in the same way: fd_delete comes with it too.
if grep -qx 'ro.rh.storage=1' "$FILES/tune.prop" 2>/dev/null; then RM_WORDS="user_dirs|fd_delete"; fi
[ "$RM_GK" = 1 ] || RM_GK=0
[ "$RM_FOLDERS" = 1 ] || RM_FOLDERS=0
[ "$RM_DIRS" = 1 ] || RM_DIRS=0
{ echo "user_dirs=$RM_DIRS"
  [ "$RM_WORDS" = user_dirs ] || echo "fd_delete=1"
  printf '%s\n' "$LAYER_LIST" | awk -v w="$RM_WORDS" '$0 !~ w { if ($0 != "") print; next }
    { gsub(/[,\t\r]/, " "); l = ""; for (i = 1; i <= NF; i++) if ($i !~ ("^(tawc[.])?(" w ")(=|$)")) l = l (l == "" ? "" : " ") $i; if (l != "") print l }'
} > "$FILES/tawcroot-tune.new" && mv "$FILES/tawcroot-tune.new" "$FILES/tawcroot-tune" || exit 2
# Android 17 QPR hosts take only the 44-byte fwmarkd commands (third_party/tawcroot/include/fwmark_guest.h; seen on API
# 37.2): ask netd once and turn the translation on. Hosts below API 37 (the Tab) never run the probe.
if [ "${HOST_SDK:-0}" -ge 37 ]; then
    # An answer that is none of the three (the probe itself ended) is asked for once more.
    for _ in 1 2; do
        fw=$("$N/libtawcroot.so" --probe-fwmark 2>&1 | tail -n 1)
        case $fw in fwmark=none|fwmark=v1|fwmark=v2) break ;; esac
    done
    if [ "$fw" = fwmark=v2 ]; then echo fwmark_v2=1 >> "$FILES/tawcroot-tune"; fi
    echo "slot-r12 fwmark: host API $HOST_SDK ${fw:-no answer}"
    case $fw in fwmark=v1|fwmark=v2) ;; *) echo "slot-r12 fwmark: no usable answer from the host's netd: the guest will have no network" ;; esac
else
    echo "slot-r12 fwmark: host API ${HOST_SDK:-unknown} not probed, no translation"
fi
# tawc.user_dirs=1: the layer writes here which folders of users it refused, and which root made for a user that is gone
# (third_party/tawcroot/include/owners.h). The guest does not see the file; it holds one start, the one before is kept.
if [ -e "$FILES/tawcroot/user-dirs" ]; then
    echo "slot-r12 user-dirs: the last start has $(grep -c ' refused ' "$FILES/tawcroot/user-dirs") refused, $(grep -c ' made-user-gone ' "$FILES/tawcroot/user-dirs") made for a user that is gone, $(grep -c ' made-user-unknown' "$FILES/tawcroot/user-dirs") where that could not be read"
    mv -f "$FILES/tawcroot/user-dirs" "$FILES/tawcroot/user-dirs.last"
fi
rm -f "$FILES/tawcroot-stats" "$FILES/tawcroot-stats-slot"
if grep -qx 'stats=1' "$FILES/tawcroot-tune" && [ -x "$N/libtawcroot_stats.so" ]; then TWLIB=libtawcroot_stats.so; fi
echo "slot-r12 tawcroot: $TWLIB tune: $(tr '\n' ' ' < "$FILES/tawcroot-tune")"
# The guard preflight runs under this boot's switches.
"$N/libtawcroot.so" -r "$G" --check-rehost-guard > "$O/guard.log" 2>&1 &&
    grep -Fxq 'tawcroot: file-backed MADV_DONTNEED guard installed' "$O/guard.log" || exit 88
echo "slot-r12 guard preflight passed (mode=$MODE warm=$WARM)"

mkdir -p dev/socket dev/binderfs dev/__properties__ linkerconfig data/property data/rh/log data/resource-cache \
    data/dalvik-cache/arm64 data/misc/surfaceflinger/egl_shaders data/misc/surfaceflinger/skia_shaders \
    data/misc/bootanim data/cache data/tombstones data/system data/vendor/tombstones/rfs \
    metadata tmp mnt/rh-host-vendor/lib64 mnt/rh-host-odm/lib64 mnt/rh-host-vndk/lib64 || exit 2
chmod 0700 data/misc/surfaceflinger || true
chmod 0771 data/dalvik-cache data/dalvik-cache/arm64 || true
chmod 1777 tmp || true
gone data/rh/log/desktop-opt.done data/rh/log/desktop-opt.log
gone data/rh/log/desktop-input-ready || exit 2
[ -e etc ] || ln -s /system/etc etc || exit 2
[ -e bin ] || ln -s /system/bin bin || exit 2
[ -e cache ] || ln -s /data/cache cache || exit 2
for domain in binder hwbinder vndbinder; do
    : > "dev/binderfs/$domain"
    ln -sf "/dev/binderfs/$domain" "dev/$domain" || exit 2
done
gone data/rh/softreboot
gone_end

printf '0\n' > "$O/pgsize-zero"
BINDS="-b /proc:/proc -b /sys:/sys -b /dev/null:/dev/null -b /dev/zero:/dev/zero -b /dev/random:/dev/random -b /dev/urandom:/dev/urandom"
BINDS="$BINDS -b $O/pgsize-zero:/sys/kernel/mm/pgsize_migration/enabled:ro"
[ ! -f vendor/etc/rh/proc-config.gz ] || BINDS="$BINDS -b $G/vendor/etc/rh/proc-config.gz:/proc/config.gz:ro"
. "$FILES/tab-gpu.sh" || exit 2
tab_gpu_binds
BINDS="$BINDS -b /vendor/lib64:/mnt/rh-host-vendor/lib64:ro"
[ ! -d /odm/lib64 ] || BINDS="$BINDS -b /odm/lib64:/mnt/rh-host-odm/lib64:ro"
[ -z "$TAB_VNDK_SOURCE" ] || BINDS="$BINDS -b $TAB_VNDK_SOURCE:/mnt/rh-host-vndk/lib64:ro"
if [ "$MODE" = "angle_kgsl" ] && [ -e /dev/kgsl-3d0 ]; then
    BINDS="$BINDS -b /dev/kgsl-3d0:/dev/kgsl-3d0"
fi
# The emulator's graphics devices (AVD gate: its buffer mapper runs in the guest); absent on the Tab.
for node in /dev/ion /dev/dma_heap /dev/goldfish_address_space /dev/goldfish_pipe_dprctd /dev/goldfish_sync; do
    [ ! -e "$node" ] || BINDS="$BINDS -b $node:$node"
done
# AVD only (emulator devices present AND the app may not stat the tracefs marker): the AVD policy denies untrusted_app
# getattr on /sys/kernel/tracing/trace_marker, so zygote_next (Chrome's app zygote) failed "Failed to stat file
# descriptor 5: EACCES" on the inherited atrace fd and Chrome's sandboxed renderers timed out (AVD 12-20). /dev/null
# there: fstat works, markers are dropped. The Tab has no goldfish devices: unchanged.
if [ -e /dev/goldfish_pipe_dprctd ] \
        && stat /sys/kernel/tracing/trace_marker 2>&1 >/dev/null | grep -q 'Permission denied'; then
    BINDS="$BINDS -b /dev/null:/sys/kernel/tracing/trace_marker"
    echo "slot-r12 avd: trace_marker not stat-able here: bound to /dev/null"
fi
BINDS="$BINDS -b $N:$N -b $N/librhearly.so:/system/lib64/librhearly.so -b $N/librhshim.so:/system/lib64/librhshim.so -b $N/librhshim_binder.so:/system/lib64/librhshim_binder.so -b $N/librhslot_guest.so:/system/lib64/librhslot_guest.so"

# >>> storage (test_storage.py runs this block)
# Shared storage (tune ro.rh.storage=1, default off). On a phone /storage/emulated is a mount of the media provider over
# /data/media. An app cannot mount: every guest process gets the files themselves at that place, and the stand-in for vold
# tells Android that the volume is there (guest/java EmulatedStorage.java). /mnt/user/N/emulated stays empty on purpose.
# With both names bound, tawcroot gives an app by path only its own folder there (owners.h). /storage/emulated comes first: a
# file opened by either name is called by that one.
# When the media provider ends and starts again, Android first calls `storaged`, which this guest does not start: without a
# stand-in it stops there and the volume is gone until the next start. The one process of standins_one offers it too.
STORAGE=0
if grep -qx 'ro.rh.storage=1' "$FILES/tune.prop" 2>/dev/null; then
    [ "$ONE" = 1 ] || { echo "slot-r12 storage: needs ro.rh.standins_one=1: refusing to run"; exit 64; }
    STORAGE=1
    mkdir -p data/media storage/emulated || exit 2
    BINDS="$BINDS -b $G/data/media:/storage/emulated -b $G/data/media:/data/media"
    echo "slot-r12 storage: on"
elif grep -qx 'ro.rh.storage_mount=1' "$FILES/tune.prop" 2>/dev/null; then
    echo "slot-r12 storage_mount: needs ro.rh.storage=1: refusing to run"; exit 64
fi
# <<< storage

# The guest's network goes and comes with the app's (tune ro.rh.net_renew=1, default off; needs standins_one): the key thread hears it
# from the app and tells the network agent, which is in the same process only there.
if [ "$ONE" != 1 ] && grep -qx 'ro.rh.net_renew=1' "$FILES/tune.prop" 2>/dev/null; then
    echo "slot-r12 net-renew: needs ro.rh.standins_one=1: refusing to run"; exit 64
fi

mkdir -p "$FILES/tawcroot" && printf '0\n' > "$FILES/tawcroot/abstract_ns"

# Our own files in the Terminal's Debian tree. The APK brings them (assets/rt, installed into files/ by SlotMain), so they
# always fit this script: an install or a start from the icon runs no tab-term.sh. Compared by hash at every start and
# replaced only when different: written next to the old one, checked, renamed over it. If that fails the old file stays.
# The tree can be the person's: no link in it is followed, so nothing outside of it is written.
# The same list, paths and modes as terminal/tools/tab-term.sh ensure (test_term_files.py compares the two).
# >>> term_files (test_term_files.py runs this block)
TERM_FILES="rh-vm-init:usr/local/sbin/rh-vm-init:755
rh-provision:usr/local/sbin/rh-provision:755
tcpstates-libbpf:usr/local/lib/rehost/tcpstates-libbpf:755
rh-term-page.html:usr/local/share/rehost/term-page.html:644"
term_files() {  # term_files DIR_WITH_THE_APK'S_COPIES DEBIAN_ROOT
    [ -d "$2/usr" ] || return 0
    tf_src=$1 tf_root=$2 tf_t0=${EPOCHREALTIME:-}
    set --
    for tf in $TERM_FILES; do
        tf_p=${tf#*:} tf_p=${tf_p%:*}
        set -- "$@" "$tf_src/${tf%%:*}"
        # Only a plain file is read: a pipe, or a link to a device, would never come to an end, and the start with it.
        [ ! -f "$tf_root/$tf_p" ] || [ -L "$tf_root/$tf_p" ] || set -- "$@" "$tf_root/$tf_p"
    done
    # one process for all eight files; a missing one just has no line
    tf_sums="
$(sha256sum "$@" 2>/dev/null)
"
    for tf in $TERM_FILES; do
        tf_n=${tf%%:*} tf_p=${tf#*:}; tf_m=${tf_p#*:} tf_p=${tf_p%:*}
        term_sum "$tf_src/$tf_n"; tf_want=$tf_x; term_sum "$tf_root/$tf_p"; tf_have=$tf_x; tf_dst=$tf_root/$tf_p
        if [ -z "$tf_want" ]; then
            echo "slot-r12 term-file: $tf_n NOT CHECKED, the app has no copy; in the tree: ${tf_have:-missing}"
        elif [ "$tf_want" = "$tf_have" ]; then
            echo "slot-r12 term-file: $tf_n current $tf_have"
        elif term_link "$tf_root" "${tf_p%/*}" || ! term_free "$tf_dst"; then
            echo "slot-r12 term-file: $tf_n NOT REFRESHED, a link or a folder stands in its way; stays ${tf_have:-missing}, wanted $tf_want"
        elif { [ -d "${tf_dst%/*}" ] || mkdir -p "${tf_dst%/*}"; } 2>/dev/null &&
            cp "$tf_src/$tf_n" "$tf_dst.rh-new" 2>/dev/null && chmod "$tf_m" "$tf_dst.rh-new" &&
            cmp -s "$tf_src/$tf_n" "$tf_dst.rh-new" && mv -f "$tf_dst.rh-new" "$tf_dst" 2>/dev/null; then
            echo "slot-r12 term-file: $tf_n refreshed ${tf_have:-missing} -> $tf_want"
        else
            rm -f "$tf_dst.rh-new" 2>/dev/null
            echo "slot-r12 term-file: $tf_n NOT REFRESHED, copy failed; stays ${tf_have:-missing}, wanted $tf_want"
        fi
    done
    [ -z "$tf_t0" ] || { tf_t1=$EPOCHREALTIME   # seconds.microseconds; the shell counts in 32 bits
        echo "slot-r12 term-files: checked in $(( (${tf_t1%.*} - ${tf_t0%.*}) * 1000 + (1${tf_t1#*.} - 1${tf_t0#*.}) / 1000 )) ms"; }
}
term_link() {  # term_link ROOT FOLDER: is a part of FOLDER under ROOT a link?
    tf_l=$1 tf_r=$2/
    while [ -n "$tf_r" ]; do tf_l=$tf_l/${tf_r%%/*}; tf_r=${tf_r#*/}; [ ! -L "$tf_l" ] || return 0; done
    return 1
}
term_free() {  # term_free FILE: may FILE be written over FILE.rh-new? A link there goes; a folder stays, then no
    rm -f "$1.rh-new" 2>/dev/null; [ ! -L "$1" ] || rm -f "$1" 2>/dev/null
    [ ! -L "$1" ] && [ ! -d "$1" ] && [ ! -L "$1.rh-new" ] && [ ! -e "$1.rh-new" ]
}
term_sum() {  # tf_x = the first 12 digits of a file's hash in $tf_sums, or empty
    tf_x=
    case $tf_sums in *"  $1
"*) ;; *) return 0 ;; esac
    tf_x=${tf_sums%%"  $1
"*}; tf_x=${tf_x##*"
"}; tf_x=${tf_x%"${tf_x#????????????}"}
}
# <<< term_files

# Original Terminal without a VM (on when files/term/deb holds the Debian tree; files/term/disabled turns it off;
# terminal/README). virtmgr's crosvm becomes the
# stand-in, AF_VSOCK is emulated (this guest is CID 2), and the host-side launcher runs the Terminal's Debian
# natively from files/term/deb. Off: everything this adds is removed again.
TERM_FEATURE="$G/vendor/etc/permissions/android.software.virtualization_framework.xml"
TERM_ON=0
POLICY="$FILES/full-policy.table"
# A person's own installation (ro.rh.term_person=1, default off): there may be no tree yet. The person presses "Install" in
# the app, Google's installer leaves its files in the guest, and the launcher makes the tree out of them at the first start
# of the Terminal (terminal/jni/rhimage.c): files/term/deb for user 10, files/term/deb-uN for any other. "tidy" takes away
# what a reset in the app, a removed user or a cut left. A tree that a tool of ours laid is used as it is.
PERSON=0; ! grep -qx 'ro.rh.term_person=1' "$FILES/tune.prop" 2>/dev/null || PERSON=1
if [ ! -f "$FILES/term/disabled" ] && { [ "$PERSON" = 1 ] || [ -d "$FILES/term/deb/root/usr" ]; } && [ -x "$N/librhcrosvm.so" ]; then
    TERM_ON=1
    rm -f "$FILES/term/person"
    if [ "$PERSON" = 1 ]; then
        mkdir -p "$FILES/term" && true > "$FILES/term/person" &&
            { ! grep -qx 'ro.rh.term_watch=1' "$FILES/tune.prop" || printf watch > "$FILES/term/person" || true; } &&   # rhvmlaunch.c, device_watcher
            "$N/librhimage.so" tidy "$FILES/term" "$G" >> "$FILES/term/launch.log" 2>&1
        echo "slot-r12 term-person: on (tidy $?), trees: $(cd "$FILES/term" && ls -d deb deb-u*[0-9] 2>/dev/null | tr '\n' ' ')"
        for tf_r in "$FILES"/term/deb-u*[0-9]/root; do term_files "$FILES" "$tf_r"; done
    fi
    # The machine's two helpers keep their own sockets (ro.rh.term_helpers=1; default off): rhvmlaunch.c, device_sockets
    rm -f "$FILES/term/term-helpers"
    ! grep -qx 'ro.rh.term_helpers=1' "$FILES/tune.prop" 2>/dev/null || true > "$FILES/term/term-helpers" || true
    term_files "$FILES" "$FILES/term/deb/root"
    printf '2\n' > "$FILES/tawcroot/vsock_cid" || exit 2
    mkdir -p "$G/data/rh" || exit 2
    printf 'ro.boot.hypervisor.vm.supported=1\nro.boot.hypervisor.protected_vm.supported=0\n' > "$G/data/rh/terminal.prop" || exit 2
    printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<permissions>' \
        '    <feature name="android.software.virtualization_framework" />' '</permissions>' > "$TERM_FEATURE" &&
        chmod 644 "$TERM_FEATURE" || exit 2
    # crosvm_vu_fs / crosvm_vu_snd are shims that exec crosvm: bind them too, so virtmgr's vhost-user
    # children start the stand-in directly (one exec less inside the app's slot).
    for b in crosvm crosvm_vu_fs crosvm_vu_snd; do
        BINDS="$BINDS -b $N/librhcrosvm.so:/apex/com.android.virt/bin/$b"
    done
    # terminal/gui switches for this boot from the round's tune.prop (ro.rh.term_gui=1, ro.rh.term_gui_bridge=1;
    # they also land in the guest's properties, so switches_live records them), like the other experiment
    # switches: a switch file made here (marked .tune) goes again on the next boot without the key;
    # files/term/gui and files/term/gui-bridge made by hand (gui-prep-tab.sh on) stay. ro.rh.term_zc_probe=1
    # turns on rhdisplay's zero-copy probe (logs only).
    for s in gui gui-bridge page imefix keep; do
        f=$s; case $s in page|imefix|keep) f=term-$s ;; esac   # ro.rh.term_page=1 -> files/term/term-page
        if grep -qx "ro.rh.term_$(echo $s | tr - _)=1" "$FILES/tune.prop" 2>/dev/null; then
            [ -f "$FILES/term/$f" ] || { true > "$FILES/term/$f" && true > "$FILES/term/$f.tune"; }
        elif [ -f "$FILES/term/$f.tune" ]; then
            rm -f "$FILES/term/$f" "$FILES/term/$f.tune"
        fi
    done
    echo "slot-r12 term-gui: gui $([ -f "$FILES/term/gui" ] && echo on || echo off), gui-bridge $([ -f "$FILES/term/gui-bridge" ] && echo on || echo off)"
    # Our own Terminal page (ro.rh.term_page=1): rh-vm-init reads /etc/rh-term-page in the tree and runs
    # ttyd with -I /usr/local/share/rehost/term-page.html (term_files above); launch.log says which page.
    # In a person's tree the launcher sets or removes this mark and the next two, at every START and for the user who asks.
    if [ "$PERSON" = 1 ]; then
        :
    elif [ -f "$FILES/term/term-page" ]; then
        true > "$FILES/term/deb/root/etc/rh-term-page"
    else
        rm -f "$FILES/term/deb/root/etc/rh-term-page"
    fi
    echo "slot-r12 term-page: $([ -f "$FILES/term/deb/root/etc/rh-term-page" ] && echo ours || echo stock)" \
        "(page file $([ -s "$FILES/term/deb/root/usr/local/share/rehost/term-page.html" ] && echo present || echo MISSING))"
    # A session outlives a dark screen (ro.rh.term_keep=1; default off): rh-vm-init starts ttyd with a long -P.
    if [ "$PERSON" = 1 ]; then
        :
    elif [ -f "$FILES/term/term-keep" ]; then
        true > "$FILES/term/deb/root/etc/rh-term-keep" && echo "slot-r12 term-keep: on"
    else
        rm -f "$FILES/term/deb/root/etc/rh-term-keep"
    fi
    # IME-text fix on the stock page (term-fix, ro.rh.term_imefix=1; default off): rh-vm-init puts a script into
    # ttyd's built-in page that sends each IME edit exactly once (xterm.js's keyCode-229 textarea diff doubles or drops IME
    # text when commits outpace its 0 ms timer). Our own page (term_page) takes precedence.
    if [ "$PERSON" = 1 ]; then
        :
    elif grep -qx 'ro.rh.term_imefix=1' "$FILES/tune.prop" 2>/dev/null; then
        true > "$FILES/term/deb/root/etc/rh-term-imefix" && echo "slot-r12 term-imefix: on"
    else
        rm -f "$FILES/term/deb/root/etc/rh-term-imefix"
    fi
    # The display service (terminal/gui, switch files/term/gui): a dynamic helper the stand-in starts with
    # crosvm's display arguments; the launcher reads the same switch (sound, /mnt/shared, rh_gui on /proc/cmdline).
    [ -f "$FILES/term/gui" ] && [ -x "$N/librhdisplay.so" ] && BINDS="$BINDS -b $N/librhdisplay.so:/apex/com.android.virt/bin/rhdisplay"
    # virtmgr is exec'd by the app and keeps its domain here (no exec transition), so the app's domain also
    # gets the rules of its virtmgr domain (priv_app_all_virtualizationmanager), both directions.
    awk '{ print }
         $1 == "priv_app_all_virtualizationmanager" { $1 = "priv_app"; print }
         $2 == "priv_app_all_virtualizationmanager" { $2 = "priv_app"; print }' \
        "$FILES/full-policy.table" > "$FILES/term/policy.table" || exit 2
    POLICY="$FILES/term/policy.table"
    TERM_PROC=0; ! grep -qx 'ro.rh.term_proc=1' "$FILES/tune.prop" 2>/dev/null || TERM_PROC=1   # P3: as threads there
    if [ -f "$FILES/term-proc" ] || [ "$TERM_PROC" = 1 ]; then
        # Option C (files/term-proc, default off): the launcher is forked by the declared :sys_term process
        # (SlotService.SysTerm), bound below the guest's importance, so the Debian instance and every Terminal job
        # are phantoms of :sys_term rather than of this app's main process; Android trims those first. The bind
        # runs in the background (the launcher is needed only when the Terminal app starts its VM).
        ( PKG="$PKG" "$N/libr12launch.so" ping sys_term > "$O/term-proc.log" 2>&1 ) &
        echo "terminal: stand-in bound, vsock CID 2, launcher $([ "$TERM_PROC" = 1 ] && echo in || echo forked by) :sys_term (term-proc: $(head -n1 "$FILES/term-proc" 2>/dev/null | cut -c1-40))" | tee "$O/terminal.txt"
    else
        "$N/librhvmlaunch.so" "$N/libtawcroot.so" "$FILES/term/deb" "$G" > "$O/vmlaunch.out" 2>&1 &
        echo "terminal: stand-in bound, vsock CID 2, launcher pid $!" | tee "$O/terminal.txt"
    fi
else
    rm -f "$FILES/tawcroot/vsock_cid" "$G/data/rh/terminal.prop" "$TERM_FEATURE"
fi
if [ "$SOUND" = 1 ]; then
    { cat "$POLICY"; printf '%s\n' 'hal_power_default hal_audio_service service_manager add,find' \
        'hal_power_default audioserver binder call,transfer' 'audioserver hal_power_default binder call,transfer'
    } > "$O/sound-policy.table" || exit 2
    POLICY="$O/sound-policy.table"
fi
if [ "$BT_OFF" = 1 ]; then
    awk '$2 != "bluetooth_manager_service" || $1 == "system_app" { print }
        END { print "rh_standins bluetooth_manager_service service_manager add" }' "$POLICY" > "$O/bt-policy.table" || exit 2
    POLICY="$O/bt-policy.table"
fi
if [ "$USB_NONE" = 1 ]; then
    awk '$2 != "usb_service" || $1 == "system_app" { print }
        END { print "rh_standins usb_service service_manager add" }' "$POLICY" > "$O/usb-policy.table" || exit 2
    POLICY="$O/usb-policy.table"
fi

{
    echo "rootfs $G"
    echo "store $FILES/tawcroot"
    set -- $BINDS
    while [ "$#" -gt 0 ]; do
        if [ "$1" = "-b" ]; then
            spec="$2"; shift 2
            src="${spec%%:*}"; rest="${spec#*:}"
            case "$rest" in
                *:ro) dst="${rest%:ro}"; ro=1 ;;
                *)    dst="$rest"; ro=0 ;;
            esac
            echo "bind $src $dst $ro"
        else
            shift
        fi
    done
} > "$FILES/slot-tawc.conf"

awk '$1 == "export" && NF >= 3 { print $2 "=" $3 }' "$G/init.environ.rc" > "$FILES/zygote-env.txt"
echo "PATH=/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin" >> "$FILES/zygote-env.txt"

TW="$N/librhsec.so $N/$TWLIB -r $G $BINDS"
EARLY="$N/librhearly.so"
SHIM="$EARLY:$N/librhshim_binder.so:$N/librhshim.so"
VENDOR_SHIM="/vendor/lib64/librhearly.so:/vendor/lib64/librhshim_binder.so:/vendor/lib64/librhshim.so"

env -i PATH=/system/bin LD_PRELOAD="$EARLY" RHSEC_CPU_ONLY=1 RH_TAWCROOT=1 \
    /system/bin/sh -c 'exec "$@"' sh $TW -- /apex/com.android.runtime/bin/linkerconfig --target /linkerconfig > "$O/linkerconfig.log" 2>&1
linker_status=$?
[ "$linker_status" = 0 ] && [ -s linkerconfig/ld.config.txt ] &&
    grep -Fxq 'tawcroot: file-backed MADV_DONTNEED guard installed' "$O/linkerconfig.log" || exit 66
awk -v vndk_libraries="" -f "$FILES/tab-linkerconfig.awk" linkerconfig/ld.config.txt \
    > linkerconfig/ld.config.r12 && mv linkerconfig/ld.config.r12 linkerconfig/ld.config.txt || exit 68

BF=rhbf-slot-$$
echo "$BF" > "$O/binder.name"
echo "$N" > "$O/native.dir"
PKG="$PKG" "$N/libr12launch.so" broker sys_broker "$BF" "$POLICY" > "$O/broker-slot.log" 2>&1 || exit 71
PKG="$PKG" "$N/libr12launch.so" lmkd sys_broker "$G/dev/socket/lmkd" > "$O/lmkd-slot.log" 2>&1 || exit 72
PKG="$PKG" "$N/libr12launch.so" zygote sys_broker "$BF" "$G" "$G/dev/socket/zygote" "$SHIM" "$WARM" "$FILES/zygote-env.txt" > "$O/zygote-slot.log" 2>&1 || exit 73

# Key hold (rehost-term, ro.rh.key_hold=1 -> cap 1200 ms, or =<cap ms>; default off), see the key injector block below.
KH=$(sed -n 's/^ro\.rh\.key_hold=\([0-9][0-9]*\)$/\1/p' "$FILES/tune.prop" 2>/dev/null | tail -n 1)
[ "$KH" != 1 ] || KH=1200
# standins-one: one service with the arguments of the separate ones (rh-null.rc stays the only list), its touch socket
# (rhinit creates it before the process starts, so rh-graphics can connect early) and the setup service.
ONE_RC="$G/vendor/etc/init/rh-one.rc"
if [ "$ONE" = 1 ]; then
    one_args=$(awk -v sound="$SOUND" 'sound && / media\.audio_flinger=/ { next }
        / dev\.iml1s\.rehost\.NullService / { sub(/.* dev\.iml1s\.rehost\.NullService /, ""); printf "%s ", $0 }' \
        "$G/vendor/etc/init/rh-null.rc")
    [ -n "$one_args" ] || exit 2
    [ "$STORAGE" = 0 ] || one_args="${one_args}storaged=android.os.IStoraged"
    [ "$BT_OFF" != 1 ] || one_args="${one_args} bluetooth_manager=android.bluetooth.IBluetoothManager/3=10"
    [ "$USB_NONE" != 1 ] || one_args="${one_args} usb=android.hardware.usb.IUsbManager"
    [ "$CAMERA_NONE" != 1 ] || one_args="${one_args} media.camera=android.hardware.ICameraService/2!4,3!4,4!4,10!4,11!4,12!4,13!4,16!4,17!4,18!4,23!4,24!4,25!4"
    printf '%s\n' \
        "service rhone /system/bin/app_process64 -cp /vendor/framework/rhapexd.jar /system/bin dev.iml1s.rehost.CombinedStandins --one $one_args" \
        '    class main' '    user root' '    group system audio camera inet net_bt net_bt_admin net_bw_acct drmrpc mediadrm' \
        '    socket rhtouch stream 0600 system system' '    seclabel u:r:rh_standins:s0' '' \
        'service rhsetup /system/bin/sh /vendor/etc/gb-diet.sh setup' '    user root' '    group root shell' \
        '    seclabel u:r:shell:s0' '    disabled' '    oneshot' '' \
        'on property:sys.boot_completed=1' '    start rhsetup' > "$ONE_RC" || exit 2
    for f in rhime.installed rhime-prev hwkbd-hide-dialogs; do
        [ ! -f "$FILES/$f" ] || cp "$FILES/$f" "$SETUP/$f" || exit 2
    done
    if [ "$RHIME" = 1 ] && [ -f "$FILES/rhime.apk" ]; then
        h=$(sha256sum "$FILES/rhime.apk" | cut -d' ' -f1)
        if [ "$(cat "$FILES/rhime.installed" 2>/dev/null)" != "$h" ]; then
            cp "$FILES/rhime.apk" "$SETUP/rhime.apk" && echo "$h" > "$SETUP/rhime.want" || exit 2
        fi
    fi
    [ -f "$FILES/rhime.apk" ] || RHIME=0
    printf '%s\n' "HWKBD=$HWKBD" "HWKBD_EARLY=${HWKBD_EARLY:-0}" "RHIME=$RHIME" > "$SETUP/conf" || exit 2
else
    rm -f "$ONE_RC"
fi

# A setup that was cut short (tune ro.rh.suw_repair=1): gb-diet.sh suw looks once per boot, when the boot animation ends.
SUW=0
SUW_RC="$G/vendor/etc/init/rh-suw.rc"
if grep -qx 'ro.rh.suw_repair=1' "$FILES/tune.prop" 2>/dev/null; then
    SUW=1
    printf '%s\n' 'service rhsuwrepair /system/bin/sh /vendor/etc/gb-diet.sh suw' '    user root' '    group root shell' \
        '    seclabel u:r:shell:s0' '    disabled' '    oneshot' '' \
        'on property:init.svc.bootanim=stopped' '    start rhsuwrepair' > "$SUW_RC" || exit 2
else
    rm -f "$SUW_RC"
fi

# Boot animation (tune ro.rh.anim_flush=1, on in the release profile; standins_one brings it): it leaves the driver when it closes it,
# as with the kernel's (rhshim_binder.shlib.c, RH_BINDER_FLUSH). Without it some boots wait 8 s for the guard below.
FLUSH=$ONE
! grep -qx 'ro.rh.anim_flush=1' "$FILES/tune.prop" 2>/dev/null || FLUSH=1
# Module hash (tune ro.rh.hash_nowait=1, default off): init.rc waits for keystore.module_hash.sent, but keystore2 sends it
# only after apexservice is there, and our apexservice starts after this wait: every boot loses rhinit's 5 s timeout and
# goes on without it. With the switch it goes on at once; the hash is sent later in the boot either way.
HNW=0
! grep -qx 'ro.rh.hash_nowait=1' "$FILES/tune.prop" 2>/dev/null || HNW=1
# Transform services.conf: replace zygote + rhlmkd with rh_system_server in :sys_ss
awk '
    one && ($1 == "allow" || $1 == "env" || $1 == "domain" || $1 == "arginsert") &&
        $2 ~ /^rh(apexd|netd|audio|media|stats|face|vold|wifi)$/ { next }
    sound && $2 == "rhaudio" { next }
    ($1 == "allow" || $1 == "env" || $1 == "arginsert" || $1 == "stdio-null") && ($2 == "zygote" || $2 == "rhlmkd") { next }
    { print }
    END {
        print "emulate zygote"
        print "emulate rhlmkd"
        print "allow rh_system_server"
        print "slot rh_system_server sys_ss"
        print "env rh_system_server RH_ART_GC=CMC RH_CRASH_WORDS=1"
        print "allow rhdiet_desktop"
        if (diet) { print "allow rhdiet_pkgs"; print "allow rhdiet_revert"; print "allow rhdiet_defer" }
        if (sound) print "allow rhaudioserver"
        if (lid) print "allow rhlid"
        print "stdio-null zygote_next zygote_next"
        if (term) print "allow virtualizationservice"
        if (suw) print "allow rhsuwrepair"
        if (one) {
            print "allow rhone"
            print "slot rhone sys_standins"
            print "arginsert rhone 1 -Xgc:CMC"
            print "env rhone RH_ART_GC=CMC RH_KEYHOLD=" (kh ? kh : 0)
            print "env vendor.graphics-rh RH_TOUCH_SOCKET=/dev/socket/rhtouch"
            print "allow rhsetup"
        }
        if (anim) print "env bootanim RH_BINDER_FLUSH=1"
        if (hnw) print "no-wait keystore.module_hash.sent"
        n = split(slotd, d, /[ \n]+/)
        for (i = 1; i <= n; i++) if (split(d[i], p, ":") == 2) print "slot " p[1] " " p[2]
        if (n > 1) print "slot-async on"
    }
' slotd="$(echo $SLOTD)" one="$((ONE))" anim="$FLUSH" hnw="$HNW" kh="$KH" sound="$SOUND" lid="$LID" term="$TERM_ON" diet="$DIET_ON" suw="$SUW" "$G/vendor/etc/rh/services.conf" > "$G/vendor/etc/rh/slot-services.conf"

# It goes into a sed program: WxH@R only (SlotMain checks it too; its extras can come from any installed app).
case "${RH_DISPLAY_OVERRIDE:-}" in *[!0-9x@]*) echo "slot-r12 display override ignored: unexpected form"; RH_DISPLAY_OVERRIDE= ;; esac
if [ -n "${RH_DISPLAY_OVERRIDE:-}" ] && [ -f "$G/vendor/etc/init/rh-graphics.rc" ]; then
    sed "s/setenv RH_DISPLAY .*/setenv RH_DISPLAY $RH_DISPLAY_OVERRIDE/" "$G/vendor/etc/init/rh-graphics.rc" > "$O/rh-graphics.rc.tmp" &&
        mv "$O/rh-graphics.rc.tmp" "$G/vendor/etc/init/rh-graphics.rc" || exit 2
fi
TARGET_DENSITY=
case "${RH_LCD_DENSITY:-}" in
    ""|*[!0-9]*)
        case "${RH_DISPLAY_OVERRIDE:-}" in
            *x*)
                TARGET_DENSITY=$(awk -v spec="$RH_DISPLAY_OVERRIDE" 'BEGIN {
                    sub(/@.*/, "", spec)
                    n = split(spec, p, "x")
                    if (n == 2) {
                        w = p[1] + 0; h = p[2] + 0
                        if (w > h && h > 0) {
                            d = int((h * 160 / 960) / 10) * 10
                            if (d < 160) d = 160
                            if (d > 320) d = 320
                            print d
                        }
                    }
                }')
                ;;
        esac
        ;;
    *) TARGET_DENSITY="$RH_LCD_DENSITY" ;;
esac
if [ -f "$G/vendor/etc/rh/override.prop" ]; then
    awk -v d="$TARGET_DENSITY" '
        /^ro\.sf\.lcd_density=/ && d != "" { print "ro.sf.lcd_density=" d; seen=1; next }
        /^dalvik\.vm\.dex2oat-threads=/ { print "dalvik.vm.dex2oat-threads=6"; seen_dex=1; next }
        { print }
        END {
            if (d != "" && !seen) print "ro.sf.lcd_density=" d
            if (!seen_dex) print "dalvik.vm.dex2oat-threads=6"
        }
    ' "$G/vendor/etc/rh/override.prop" > "$O/override.prop.tmp" &&
        mv "$O/override.prop.tmp" "$G/vendor/etc/rh/override.prop" || exit 2
    [ -z "$TARGET_DENSITY" ] || echo "slot-r12 override ro.sf.lcd_density=$TARGET_DENSITY (display=${RH_DISPLAY_OVERRIDE:-default})"
fi
# R23: keep SurfaceFlinger at the mode rate. On this guest, 0 holds renderRate
# at 120; it does not mean idle immediately. Three host-120 boots beat the
# control (later-tap medians 50.21 / 50.301 / 49.27 vs 64.054–67.497).
mkdir -p "$G/vendor/etc/rh" || exit 2
printf '%s\n' 'ro.surface_flinger.set_idle_timer_ms=0' 'debug.sf.set_idle_timer_ms=0' >> "$G/vendor/etc/rh/override.prop" || exit 2
echo "slot-r12 idle-timer-ms=0"
# Per-boot experiment properties (tab_s9_run.py tune): drop the previous boot's block, then append $FILES/tune.prop.
OP="$G/vendor/etc/rh/override.prop"
# The two switches of a user's removal are written by the result above and by nothing else.
RM_LINE='^[ \t]*ro[.]rh[.](gk_remove|user_folders)[ \t]*='
awk -v rm="$RM_LINE" '/^# rh-tune begin$/ {skip=1} !skip && $0 !~ rm {print} /^# rh-tune end$/ {skip=0}' "$OP" > "$O/override.prop.tmp" &&
    mv "$O/override.prop.tmp" "$OP" || exit 2
# A renewed set of our files is on trial (OverlayRenew.java): a start that hangs must be noticed, so the boot watchdog
# runs. The line is inside the block, so it goes with the trial.
TRIAL_WD=
if [ -f "$FILES/overlay/trial" ] && ! grep -qE '^ro\.rh\.boot_watchdog_s=[1-9]' "$FILES/tune.prop" 2>/dev/null; then
    TRIAL_WD=ro.rh.boot_watchdog_s=180
fi
# Sound: the server would wait for good for a vendor extension of the audio HAL that we do not have.
{ echo "# rh-tune begin"; grep -v '^tawc\.' "$FILES/tune.prop" 2>/dev/null | awk -v rm="$RM_LINE" '$0 !~ rm'
  [ -z "$TRIAL_WD" ] || echo "$TRIAL_WD"
  [ "$SOUND" = 0 ] || echo "ro.audio.ihaladaptervendorextension_enabled=false"
  # The other half of the frame step (FrameStep.java): Android's own switch, read by every app of the guest at its start.
  ! grep -qx 'ro.rh.frame_step=1' "$FILES/tune.prop" 2>/dev/null || echo debug.choreographer.use_buffer_stuffing_recovery=false
  # Windows without round corners and shadow: Android's own two switches, read by its window manager at its start. Our screen shows neither,
  # but with them Android asks for its own drawing of every window in every frame, is told no, and writes a line about each no.
  ! grep -qx 'ro.rh.plain_windows=1' "$FILES/tune.prop" 2>/dev/null ||
      printf 'persist.wm.debug.desktop_use_%s=false\n' rounded_corners window_shadows
  echo "ro.rh.gk_remove=$RM_GK"
  echo "ro.rh.user_folders=$RM_FOLDERS"
  echo "# rh-tune end"; } >> "$OP" || exit 2
if [ -s "$FILES/tune.prop" ] || [ -n "$TRIAL_WD" ]; then
    echo "slot-r12 tune: $(cat "$FILES/tune.prop" 2>/dev/null | tr '\n' ' ')"
else
    echo "slot-r12 tune: none"
fi
# Bootanimation guard (Tab S9, s3 boot 1): after drawing its last frame ("BootAnimationShownTiming End") the
# original bootanimation hung in exit, every thread in futex_wait for 309 s. WindowManager waits for
# init.svc.bootanim to stop before enabling the screen, so sys.boot_completed never came; killing the process by
# hand gave boot_completed 0.16 s later. Give it 8 s to exit by itself, then SIGTERM it and log that.
# Before the SIGTERM: per-thread state + wchan, and signal 63 (librhshim thread snapshot: every thread writes
# pc/lr/sp/fp and a frame-pointer backtrace with maps matches to guest /data/rh/log/snap-<pid>-<tid>.txt).
# standins-one: rhinit does this itself (anim_guard, RHI_ANIM_GUARD), and rhsetup and rhone do the block after it.
if [ "$ONE" = 0 ]; then
(
    L="$G/data/rh/log/guest-logcat.txt"
    i=0
    while [ "$i" -lt 600 ]; do
        if grep -q 'BootAnimationShownTiming End' "$L" 2>/dev/null; then
            sleep 8
            for p in $(ps -A -o PID,ARGS | awk '$2 ~ /^(\/system\/bin\/)?bootanimation$/ {print $1}'); do
                echo "bootanim-guard: pid $p still running 8 s after its last frame: snapshot, then SIGTERM" >> "$O/bootanim-guard.log"
                for t in /proc/$p/task/*; do
                    echo "bootanim-guard: tid ${t##*/} $(cat $t/comm 2>/dev/null) state=$(awk '{print $3}' $t/stat 2>/dev/null) wchan=$(cat $t/wchan 2>/dev/null)" >> "$O/bootanim-guard.log"
                done
                kill -63 "$p" 2>> "$O/bootanim-guard.log"
                sleep 2
                ls "$G"/data/rh/log/snap-"$p"-*.txt 2>/dev/null | wc -l | sed 's/^/bootanim-guard: snapshot files /' >> "$O/bootanim-guard.log"
                kill "$p"
            done
            echo "bootanim-guard: done" >> "$O/bootanim-guard.log"
            exit 0
        fi
        i=$((i + 1))
        sleep 1
    done
) &
# Keyboard: the guest-side key injector for SlotMain.dispatchKeyEvent (the key server in sf_present_r12.cpp). It
# runs as the guest shell (INJECT_EVENTS) once the guest has booted; the uid sweep at stop ends it.
(
    i=0
    while [ "$i" -lt 600 ]; do
        grep -Eq 'sys\.boot_completed *= *1' "$O/rhinit.log" 2>/dev/null && break
        i=$((i + 1))
        sleep 1
    done
    # Untethered: the guest's own display sleeps after ~2 min (s1); keep it on while the app is in front. The host's
    # screen timeout stays the owner's.
    true > "$O/wake.log"
    if [ "$HWKBD" = 1 ] || [ "$HWKBD" = 2 ]; then
        # First, so a late attach (first switch-on boot) comes as early as it can. hide_error_dialogs stays set when
        # the switch goes off: it is inert there (ActivityTaskManager shows error dialogs only with keys, touch or
        # nav in the configuration, and without the keyboard the guest has none) and it lets the next switch-on
        # boot attach early. The value found is logged: if something reset it, an early attach may have shown the dialog.
        was=$(GSH_TIMEOUT=30 sh "$FILES/gsh_r12.sh" cmd settings get global hide_error_dialogs 2>/dev/null |
            grep -v -E '^(rhsec|tawcroot):' | tail -n 1)
        GSH_TIMEOUT=30 sh "$FILES/gsh_r12.sh" cmd settings put global hide_error_dialogs 1 >> "$O/wake.log" 2>&1
        true > "$FILES/hwkbd-hide-dialogs"
        echo "hwkbd: hide_error_dialogs was $was, early=$HWKBD_EARLY $(date +%s)" >> "$O/wake.log"
        if [ "$HWKBD_EARLY" = 0 ] && [ "$HWKBD" = 1 ]; then
            true > "$G/dev/input/event9" && echo "hwkbd: node created (late) $(date +%s)" >> "$O/wake.log"
        elif [ "$HWKBD_EARLY" = 0 ]; then
            echo mirror > "$FILES/hwkbd-ready"
            echo "hwkbd: mirror ready (late) $(date +%s)" >> "$O/wake.log"
        fi
    fi
    GSH_TIMEOUT=30 sh "$FILES/gsh_r12.sh" cmd settings put global stay_on_while_plugged_in 7 >> "$O/wake.log" 2>&1
    GSH_TIMEOUT=30 sh "$FILES/gsh_r12.sh" cmd settings put system screen_off_timeout 1800000 >> "$O/wake.log" 2>&1
    gget() { GSH_TIMEOUT=30 sh "$FILES/gsh_r12.sh" cmd settings get secure --user 10 "$1" 2>/dev/null |
        grep -v -E '^(rhsec|tawcroot):' | tail -n 1; }
    gput() { GSH_TIMEOUT=30 sh "$FILES/gsh_r12.sh" cmd settings put secure --user 10 "$1" "$2" >> "$O/wake.log" 2>&1; }
    RHID=dev.iml1s.rehost.ime/.RhIme
    if [ "$RHIME" = 1 ] && [ -f "$FILES/rhime.apk" ]; then
        h=$(sha256sum "$FILES/rhime.apk" | cut -d' ' -f1)
        if [ "$(cat "$FILES/rhime.installed" 2>/dev/null)" != "$h" ]; then
            # Streamed on stdin: the guest's system_server may not open a file under the app's data label.
            rhinst() { GSH_TIMEOUT=90 sh "$FILES/gsh_r12.sh" cmd package install -r -S "$(wc -c < "$FILES/rhime.apk" | tr -d ' ')" \
                < "$FILES/rhime.apk" 2>&1 | tee -a "$O/wake.log" | grep -q '^Success'; }
            # A build signed with another key (the key lives outside git, per builder) cannot update: remove, retry.
            if rhinst || { GSH_TIMEOUT=60 sh "$FILES/gsh_r12.sh" cmd package uninstall dev.iml1s.rehost.ime >> "$O/wake.log" 2>&1; rhinst; }; then
                echo "$h" > "$FILES/rhime.installed"
            fi
        fi
        [ -f "$FILES/rhime-prev" ] || { gget default_input_method; gget enabled_input_methods; } > "$FILES/rhime-prev"
        en=$(sed -n 2p "$FILES/rhime-prev")
        case "$en" in *"$RHID"*) ;; null|"") en=$RHID ;; *) en="$en:$RHID" ;; esac
        gput enabled_input_methods "$en"
        gput default_input_method "$RHID"
        echo "rhime: user 10 input method $(gget default_input_method) $(date +%s)" >> "$O/wake.log"
    elif [ -f "$FILES/rhime-prev" ]; then
        d=$(sed -n 1p "$FILES/rhime-prev"); en=$(sed -n 2p "$FILES/rhime-prev")
        # Never "restore" to ourselves (a previous value recorded while rh was already selected): Gboard then.
        case "$d" in ""|null|"$RHID") d=com.google.android.inputmethod.latin/com.android.inputmethod.latin.LatinIME ;; esac
        en=$(printf '%s' "$en" | sed -e "s#:$RHID##g" -e "s#^$RHID:##" -e "s#^$RHID\$##")
        [ -n "$en" ] && [ "$en" != null ] && gput enabled_input_methods "$en"
        gput default_input_method "$d"
        rm -f "$FILES/rhime-prev"
        echo "rhime: user 10 input method restored to $d $(date +%s)" >> "$O/wake.log"
    fi
    # Key hold (rehost-term, ro.rh.key_hold=1 -> cap 1200 ms, or =<cap ms>; default off): the guest IME watcher tells
    # the host key server (sf_present_r12.cpp hold) to hold host keys while an IME show is in flight. Respawned.
    if [ -n "$KH" ] && [ "$KH" != 0 ]; then
        echo "keyhold: watcher on, cap $KH ms $(date +%s)" >> "$O/wake.log"
        KHL="$O/keyhold.log"; true >> "$KHL" || KHL=/dev/null       # a log that cannot be opened would keep the helper from starting
        (
            n=0
            while [ "$n" -lt 500 ]; do
                GSH_TIMEOUT=2000000 sh "$FILES/gsh_r12.sh" app_process64 -cp /vendor/framework/rhapexd.jar /system/bin \
                    dev.iml1s.rehost.MotionInjector --imewatch dev.iml1s.googlebook.rehostboot.keyhold "$KH" \
                    >> "$KHL" 2>&1
                n=$((n + 1))
                sleep 2
            done
        ) &
    fi
    # Re-armed: if the injector exits (a guest system_server restart can take it down), start it again after 2 s,
    # so host keys keep reaching the guest (rehost-term). The uid sweep at stop ends the loop with the slot.
    KIL="$O/key-injector.log"; true > "$KIL" || KIL=/dev/null
    n=0
    while [ "$n" -lt 500 ]; do
        GSH_TIMEOUT=2000000 sh "$FILES/gsh_r12.sh" app_process64 -cp /vendor/framework/rhapexd.jar /system/bin \
            dev.iml1s.rehost.MotionInjector --keys dev.iml1s.googlebook.rehostboot.keys >> "$KIL" 2>&1
        rc=$?
        n=$((n + 1))
        echo "key-injector: exit rc=$rc start=$n $(date +%s)" >> "$KIL"
        sleep 2
    done
) &
fi
ANIM_GUARD=
[ "$ONE" = 0 ] || ANIM_GUARD=RHI_ANIM_GUARD=1
set -- env -i PATH=/system/bin:/apex/com.android.runtime/bin RH_BINDER="$BF" RH_SLOT_PKG="$PKG" $ANIM_GUARD \
    LD_PRELOAD="$EARLY" RHSEC_CPU_ONLY=1 RHI_SHIM="$SHIM" RHI_GROOT="$G" RHI_SOFTREBOOT=1 RHI_TAWCROOT=1 \
    RHI_TAB_SESSION=1 RH_TAWCROOT=1 RHI_SHIM_VENDOR="$VENDOR_SHIM" \
    /system/bin/sh -c 'exec "$@"' sh
if [ "$ONE" = 1 ]; then
    # This shell becomes rhinit: register its own pid (what `rhbroker_ctl run` does for its child), then exec. rhinit ends
    # with the app process now (tawcroot's parent-death signal). SlotMain logs "guest script exit=" with rhinit's code.
    echo "key-injector: a thread of :sys_standins (standins-one); see RhMotion in the guest log" > "$O/key-injector.log"
    "$N/librhbroker_ctl.so" register "$BF" $$ 0 u:r:init:s0 || { echo "init's binder identity was not registered"; exit 74; }
    echo "slot-r12 standins-one: pid $$ becomes rhinit"
    exec "$@" $TW --init --all-caps --cgroup --owners -- \
        /system/bin/rhinit /vendor/etc/rh/slot-services.conf > "$O/rhinit.log" 2>&1
fi
"$@" "$N/librhbroker_ctl.so" run "$BF" 0 u:r:init:s0 $TW --init --all-caps --cgroup --owners -- \
    /system/bin/rhinit /vendor/etc/rh/slot-services.conf > "$O/rhinit.log" 2>&1
rc=$?
echo "Quartz slot boot exit=$rc"
exit $rc
