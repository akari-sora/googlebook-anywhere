package dev.iml1s.googlebook.rehostboot;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/** Googlebook OS Anywhere, device check: whether a host can run the rehost and, when it cannot, why. Only rules, no
 *  Android classes, so test_device_check.py runs them on a plain JVM; SlotMain collects the facts and shows the text.
 *  "ok" = seen on the anywhere matrix or the Tab; "warn" = untested there; "unknown" = could not be read; "fail" =
 *  seen not to work: a refusal code and a sentence for the person holding the device. Only a fact that was read and is
 *  known to be bad refuses. Thresholds: tools/avd/ANYWHERE.md. */
final class DeviceCheck {
    static final int PAGE_16K = 88;      // the exit code of tawcroot's own guard for the same refusal
    static final int GRALLOC_HIDL = 89;
    static final int LOW_MEMORY = 90;
    static final int NOT_ARM64 = 91;
    static final int LOW_STORAGE = 92;

    static final int MIN_TESTED_SDK = 36;    // API 36 and 37.2 hosts run the desktop
    // Measured on the API 36 tablet emulator (12-22; its swap is about 3/4 of its RAM), as the kernel's MemTotal:
    // 3.8 GiB ("4 GB") the desktop is killed after login; 4.8 ("5 GB") Android kills the app once another one is in
    // front; 5.8 ("6 GB") the guest's system server died in one of three rounds and no round passed every gate; 7.7
    // ("8 GB") passes. Nothing between 5.8 and 7.7 was measured; the limit is 6.5 (decided 12-22), and what lies
    // between it and the tested size starts normally and is called untested on the check screen.
    static final double MIN_RAM_GIB = 6.5;
    static final double SEEN_RAM_GIB = 7.5;

    static final class Facts {
        boolean arm64 = true;
        String abis = "arm64-v8a";
        int sdk = 36;
        String release = "16";
        long pageSize = 4096;
        long memTotal = 8L << 30;
        long storageFree = 64L << 30;
        boolean staged;
        boolean fetches;   // no system yet, and the app fetches it itself
        String gpu = "";            // "kgsl", "goldfish", "mali" or ""
        boolean vulkan11 = true;
        boolean full = true;        // false = a guest start: storage, GPU and Vulkan were not read
        String[] vendorHw;          // names in /vendor/lib64/hw; null = not readable from the app
    }

    static final class Row {
        final String level, name, detail;
        final int code;             // refusal code of a "fail" row, else 0
        final String reason;        // its sentence
        Row(String level, String name, String detail, int code, String reason) {
            this.level = level; this.name = name; this.detail = detail; this.code = code; this.reason = reason;
        }
        Row(String level, String name, String detail) { this(level, name, detail, 0, null); }
        boolean fails() { return "fail".equals(level); }
    }

    private static String gib(long bytes) { return String.format(Locale.ROOT, "%.1f GB", bytes / 1073741824.0); }

    static List<Row> check(Facts f) {
        List<Row> rows = new ArrayList<>();
        rows.add(f.arm64 ? new Row("ok", "cpu", "arm64-v8a") : new Row("fail", "cpu", f.abis, NOT_ARM64,
                "Googlebook needs a 64-bit ARM processor (arm64-v8a). This device has " + f.abis + "."));
        rows.add(new Row(f.sdk >= MIN_TESTED_SDK ? "ok" : "warn", "android", "Android " + f.release + " (API " + f.sdk + ")"
                + (f.sdk >= MIN_TESTED_SDK ? "" : ", older than the tested versions (API " + MIN_TESTED_SDK + " and up)")));
        rows.add(f.pageSize <= 0 ? new Row("unknown", "page_size", "not reported by the system")
                : f.pageSize == 4096 ? new Row("ok", "page_size", "4 KB") : new Row("fail", "page_size",
                f.pageSize / 1024 + " KB", PAGE_16K, "This device uses " + f.pageSize / 1024
                + " KB memory pages. Googlebook's runtime needs 4 KB pages."));
        double ram = f.memTotal / 1073741824.0;
        if (f.memTotal <= 0) {
            rows.add(new Row("unknown", "memory", "not reported by the system"));
        } else if (ram < MIN_RAM_GIB) {
            rows.add(new Row("fail", "memory", gib(f.memTotal), LOW_MEMORY, "This device has " + gib(f.memTotal)
                    + " of usable memory. Googlebook needs a device with 8 GB. 6 GB was tested and failed; nothing between"
                    + " 6 and 8 GB has been measured."));
        } else {
            rows.add(new Row(ram >= SEEN_RAM_GIB ? "ok" : "warn", "memory", gib(f.memTotal)
                    + (ram >= SEEN_RAM_GIB ? "" : ", less than the tested devices (8 GB)")));
        }
        rows.add(gralloc(f.vendorHw));
        if (!f.full) return rows;
        double need = f.staged ? 1.0 : f.fetches ? 10.0 : 7.0;  // the staged root is ~6 GiB, plus a 1 GiB floor
        rows.add(f.storageFree < 0 ? new Row("unknown", "storage", "not reported by the system")
                : f.storageFree / 1073741824.0 >= need ? new Row("ok", "storage", gib(f.storageFree) + " free")
                : new Row("fail", "storage", gib(f.storageFree) + " free", LOW_STORAGE, "This device has "
                        + gib(f.storageFree) + " of free storage. Googlebook needs " + (int) need + " GB."));
        switch (f.gpu) {
            case "kgsl": rows.add(new Row("ok", "gpu", "Adreno: native guest GPU driver, as on the Galaxy Tab S9")); break;
            case "goldfish": rows.add(new Row("ok", "gpu", "Android Emulator (gfxstream)")); break;
            case "mali": rows.add(new Row("warn", "gpu", "Mali: no guest GPU driver yet, software rendering is untested")); break;
            default: rows.add(new Row("warn", "gpu", "unknown GPU: software rendering is untested"));
        }
        rows.add(new Row(f.vulkan11 ? "ok" : "warn", "vulkan", f.vulkan11 ? "Vulkan 1.1 or newer" : "no Vulkan 1.1"));
        return rows;
    }

    /** The guest imports the host's graphics buffers through a stable-C mapper: the host's /vendor/lib64/hw/
     *  mapper.NAME.so (AIDL, Android 14+ vendors), or the Tab's bridge over a Qualcomm HIDL Mapper 4
     *  (guest/hal/gralloc/rhmapper_tab.cpp). Mapper 2 and 3 have neither: on the API 35 emulator a newer image's
     *  AIDL mapper could not import the host's buffers (AIMAPPER_ERROR_BAD_BUFFER) and nothing was drawn (12-22). A
     *  vendor may also keep its mapper in an APEX, so "nothing found" is unknown, not a refusal. */
    private static Row gralloc(String[] hw) {
        if (hw == null) return new Row("unknown", "graphics_buffers", "vendor libraries not readable from an app");
        String aidl = null, hidl4 = null, old = null;
        for (String n : hw) {
            if (n.startsWith("mapper.") && n.endsWith(".so")) aidl = n;
            else if (n.startsWith("android.hardware.graphics.mapper@4.")) hidl4 = n;
            else if (n.startsWith("android.hardware.graphics.mapper@")) old = n;
        }
        if (aidl != null) return new Row("ok", "graphics_buffers", aidl);
        if (hidl4 != null) {
            boolean qti = hidl4.contains("qti");
            return new Row(qti ? "ok" : "warn", "graphics_buffers", hidl4 + (qti ? "" : ", untested"));
        }
        if (old == null) return new Row("warn", "graphics_buffers", "no mapper library found, untested");
        return new Row("fail", "graphics_buffers", old, GRALLOC_HIDL, "This device's graphics driver only has the old "
                + "HIDL buffer interface (" + old + "). Googlebook needs a driver made for Android 14 or newer.");
    }

    /** The first refusal, or null when nothing here is known to fail. */
    static Row refusal(List<Row> rows) {
        for (Row r : rows) if (r.fails()) return r;
        return null;
    }

    /** files/compat.txt and logcat: one key=value line per row, then one "refuse CODE NAME: sentence" per refusal. */
    static String keyValues(List<Row> rows) {
        StringBuilder kv = new StringBuilder("verdict=" + verdict(rows) + "\n");
        for (Row r : rows) kv.append(r.name).append('=').append(r.level).append(' ').append(r.detail).append('\n');
        for (Row r : rows) if (r.fails()) kv.append("refuse ").append(r.code).append(' ').append(r.name).append(": ")
                .append(r.reason).append('\n');
        return kv.toString();
    }

    static String verdict(List<Row> rows) {
        boolean warn = false;
        for (Row r : rows) {
            if (r.fails()) return "no";
            warn |= !"ok".equals(r.level);
        }
        return warn ? "likely" : "yes";
    }

    /** One log line for a start: the verdict, then every row that is not "ok" (why it is not a plain yes). */
    static String summary(List<Row> rows) {
        StringBuilder s = new StringBuilder("verdict=" + verdict(rows));
        for (Row r : rows) if (!"ok".equals(r.level)) s.append("; ").append(r.level).append(' ').append(r.name).append(": ")
                .append(r.detail);
        return s.toString();
    }

    /** The screen: the answer first, then the reasons, then every checked item. */
    static String screen(List<Row> rows, boolean staged) {
        StringBuilder t = new StringBuilder();
        String v = verdict(rows);
        t.append("no".equals(v) ? "This device cannot run Googlebook."
                : "yes".equals(v) ? "This device can run Googlebook."
                : "This device can probably run Googlebook. Items marked ! are untested, ? could not be read.").append("\n\n");
        for (Row r : rows) if (r.fails()) t.append(r.reason).append(" (code ").append(r.code).append(")\n\n");
        for (Row r : rows) {
            t.append("ok".equals(r.level) ? "  ok  " : "warn".equals(r.level) ? "  !   " : r.fails() ? "  X   " : "  ?   ")
                    .append(r.name.replace('_', ' ')).append(": ").append(r.detail).append('\n');
        }
        if (!"no".equals(v)) t.append(staged ? "\nOpen Googlebook again from the launcher to start it."
                : "\nThe Googlebook files are not installed yet (a computer copies them over USB).");
        return t.toString();
    }

    private DeviceCheck() {}
}
