# Extend the original linker's SP-HAL sections with Tab vendor library aliases.
# Use the Tab's VNDK-SP allowlist and keep its platform ABI in a separate namespace.
function finish_section(    paths, platform, fallback_dir) {
    if (!sphal) return
    paths = "/vendor/${LIB}/hw:/mnt/rh-host-vendor/lib64:/mnt/rh-host-vendor/lib64/egl:/mnt/rh-host-vendor/lib64/hw:" \
            "/mnt/rh-host-odm/lib64:/mnt/rh-host-odm/lib64/hw"
    platform = "libc++.so:libcutils.so:libutils.so:libhidlbase.so:libhardware.so:libbase.so:libz.so:" \
               "libdmabufheap.so:libion.so:libgralloctypes.so:libprocessgroup.so:" \
               "android.hardware.graphics.common@1.0.so:android.hardware.graphics.common@1.1.so:" \
               "android.hardware.graphics.common@1.2.so:android.hardware.graphics.mapper@2.0.so:" \
               "android.hardware.graphics.mapper@2.1.so:android.hardware.graphics.mapper@3.0.so:" \
               "android.hardware.graphics.mapper@4.0.so"
    fallback_dir = "/mnt/rh-host-vendor/lib64/vndk-sp:/mnt/rh-host-odm/lib64/vndk-sp:/mnt/rh-host-vndk/lib64"
    print "namespace.sphal.permitted.paths += /mnt/rh-host-vendor/lib64:/mnt/rh-host-odm/lib64"
    if (vndk_libraries != "" && system_namespace != "") {
        print "namespace.sphal.search.paths += " paths
        print "additional.namespaces += tab_vndk"
        print "namespace.sphal.links += tab_vndk"
        print "namespace.sphal.link.tab_vndk.shared_libs = " vndk_libraries
        print "namespace.tab_vndk.isolated = true"
        print "namespace.tab_vndk.search.paths = " fallback_dir
        print "namespace.tab_vndk.links = " system_namespace
        print "namespace.tab_vndk.link." system_namespace ".shared_libs = " llndk
    } else {
        print "namespace.sphal.search.paths += " paths ":" fallback_dir
        print "namespace.sphal.permitted.paths += /mnt/rh-host-vndk/lib64"
        if (system_namespace != "") print "namespace.sphal.link." system_namespace ".shared_libs += " platform
    }
    if (section == "[system]") system_patched = 1
}

/^\[[^]]+\]/ {
    finish_section()
    section = $0
    sphal = 0
    system_namespace = ""
    llndk = ""
}
/^namespace\.sphal\.search\.paths[[:space:]]*=/ { sphal = 1 }
/^namespace\.sphal\.link\.(default|system)\.shared_libs[[:space:]]*=/ {
    split($1, names, ".")
    system_namespace = names[4]
    llndk = $3
}
/^namespace\.sphal\.link\.(default|system)\.shared_libs[[:space:]]*\+=/ {
    if ($1 == "namespace.sphal.link." system_namespace ".shared_libs") llndk = llndk ":" $3
}
{ print }
END {
    finish_section()
    if (!system_patched) exit 1
}
