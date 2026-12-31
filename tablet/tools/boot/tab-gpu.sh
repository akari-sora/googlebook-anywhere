#!/system/bin/sh
# Source in the host app shell before entering the guest.
tab_gpu_binds() {
    TAB_GPU_BINDS="-b /vendor/lib64:/mnt/rh-host-vendor/lib64:ro -b /vendor/lib64/egl:/vendor/lib64/egl:ro"
    TAB_VNDK_SOURCE=
    TAB_HW_BINDER_SOURCE=
    if [ -d /odm/lib64 ]; then
        TAB_GPU_BINDS="$TAB_GPU_BINDS -b /odm/lib64:/mnt/rh-host-odm/lib64:ro"
    fi
    # Qualcomm's EGL subdriver uses libhardware's canonical HAL paths.
    for hal in /vendor/lib64/hw/gralloc.default.so \
               /vendor/lib64/hw/android.hardware.graphics.mapper@4.0-impl-qti-display.so; do
        if [ -r "$hal" ]; then
            TAB_GPU_BINDS="$TAB_GPU_BINDS -b $hal:$hal:ro"
        fi
    done
    tab_vndk=$(getprop ro.vndk.version)
    case "$tab_vndk" in
        ''|*[!0-9]*) ;;
        *) for dir in "/apex/com.android.vndk.v$tab_vndk/lib64" "/system/lib64/vndk-sp-$tab_vndk"; do
               if [ -d "$dir" ]; then
                   TAB_VNDK_SOURCE="$dir"
                   TAB_GPU_BINDS="$TAB_GPU_BINDS -b $dir:/mnt/rh-host-vndk/lib64:ro"
                   break
               fi
           done ;;
    esac
    TAB_ICD=/vendor/lib64/hw/vulkan.adreno.so
    if [ -r "$TAB_ICD" ]; then
        TAB_GPU_BINDS="$TAB_GPU_BINDS -b $TAB_ICD:$TAB_ICD:ro"
    fi
    if [ -e /dev/kgsl-3d0 ]; then
        TAB_GPU_BINDS="$TAB_GPU_BINDS -b /dev/kgsl-3d0:/dev/kgsl-3d0"
    fi
    # The stock passthrough mapper still consults the device's HIDL service manager.
    if [ "$(getprop hwservicemanager.ready)" = true ] && [ -r /dev/hwbinder ] && [ -w /dev/hwbinder ]; then
        tab_hwbinder=$(readlink -f /dev/hwbinder)
        case "$tab_hwbinder" in
            /dev/hwbinder|/dev/binderfs/hwbinder)
                if [ -c "$tab_hwbinder" ]; then
                    TAB_HW_BINDER_SOURCE="$tab_hwbinder"
                    TAB_GPU_BINDS="$TAB_GPU_BINDS -b $tab_hwbinder:/mnt/rh-host-hwbinder"
                fi ;;
        esac
    fi
}
