package dev.iml1s.googlebook.rehostboot;

/** ro.rh.slot_exit=1: what the app does when the guest script ends without the app having asked for it. The guest's
 *  init leaves files/guestroot/data/rh/guest-exit when it ends on a sys.powerctl request; no such file is a crash. */
final class GuestExit {
    static final int CLOSE = 0;           // the user powered the guest off
    static final int RESTART = 1;         // the user (or a tool) rebooted it: not counted
    static final int RESTART_COUNTED = 2; // everything else, under the restart limit

    /** A user cannot reach the power menu and confirm this soon after the guest started: a reboot asked for earlier
     *  than that may come back every time and is counted. */
    static final long QUICK_MS = 60_000;

    static int decide(String record, long ranMs) {
        String v = value(record, "powerctl=");
        if (v == null) return RESTART_COUNTED;
        if (v.equals("shutdown,userrequested")) return CLOSE;
        // A reboot the guest asks for by itself (RescueParty, a watchdog) carries its own reason and is counted.
        if (v.equals("reboot") || v.equals("reboot,") || v.equals("reboot,userrequested") || v.equals("reboot,shell"))
            return ranMs < QUICK_MS ? RESTART_COUNTED : RESTART;
        return RESTART_COUNTED;
    }

    /** Whether a start that ended before the desktop failed by itself. Not: the user powered off, or the system killed
     *  the init (SIGKILL without a shutdown request: Android ending processes is no fault of what was started). */
    static boolean failedStart(String record, int rc) {
        if (value(record, "powerctl=") == null && rc == 128 + 9) return false;
        return decide(record, 0) != CLOSE;
    }

    /** Whether a slot process of the guest ended by its own fault, from Android's record of the exit
     *  (android.app.ApplicationExitInfo reason and status). SIGKILL and low memory are the system's doing. */
    static boolean slotFailed(int reason, int status) {
        switch (reason) {
            case 1:   // REASON_EXIT_SELF
            case 4:   // REASON_CRASH
            case 5:   // REASON_CRASH_NATIVE
            case 6:   // REASON_ANR
            case 7:   // REASON_INITIALIZATION_FAILURE
                return true;
            case 2:   // REASON_SIGNALED
                return status != 9;
            default:
                return false;
        }
    }

    /** Whether Android's record may still change: the real reason can come after an unknown one or a plain SIGKILL. */
    static boolean unsettled(int reason, int status) { return reason == 0 || (reason == 2 && status == 9); }

    /** A SIGKILL that stayed one. Where Android reports low memory kills and its own kills with their own reason, what
     *  is left for the system server is its own doing. */
    static boolean killedItself(int reason, int status, boolean systemServer, boolean lowMemoryReported) {
        return reason == 2 && status == 9 && systemServer && lowMemoryReported;
    }

    /** Whether the guest's dropbox got a record of its system server crashing or hanging since `since`. A Java crash
     *  and the guest's own watchdog end that process with SIGKILL, so Android's record alone does not show them. */
    static boolean systemServerRecorded(java.io.File dropbox, long since) {
        java.io.File[] all = dropbox.listFiles();
        if (all == null) return false;
        for (java.io.File f : all) {
            String n = f.getName();
            if ((n.startsWith("system_server_crash@") || n.startsWith("system_server_native_crash@")
                    || n.startsWith("system_server_watchdog@")) && f.lastModified() >= since) return true;
        }
        return false;
    }

    /** Why the start script's check refused (status 65 and its result, slot-out/sha.result): the name of the text for the person,
     *  "files_missing" when files of the image are gone and none is changed, "files_changed" when one is, read twice; null when it said
     *  neither, also when some could not be read just now: a restart may help those. It does not help the first two. */
    static String originals(int rc, String checked) {
        if (rc != 65 || checked == null) return null;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("(?m)^slot-r12 originals: missing (\\d+), changed (\\d+), unclear \\d+$").matcher(checked);
        if (!m.find()) return null;
        return !m.group(2).equals("0") ? "files_changed" : m.group(1).equals("0") ? null : "files_missing";
    }

    /** Whether the last start found every file of the image, each as it has to be. */
    static boolean whole(String checked) {
        return checked != null && java.util.regex.Pattern.compile("(?m)^verify rc=0 ok=(\\d+) bad=0 entries=\\1 ").matcher(checked).find();
    }

    /** Whether loading them again is what helps: files are gone, and every other one was read and is right. */
    static boolean onlyMissing(String checked) {
        return checked != null && java.util.regex.Pattern.compile("(?m)^slot-r12 originals: missing [1-9]\\d*, changed 0, unclear 0$").matcher(checked).find();
    }

    /** One line for the host log and the message to the user. */
    static String describe(String record, int rc) {
        String v = value(record, "powerctl=");
        if (v != null) return "sys.powerctl=" + v + " uid=" + value(record, "uid=") + " pid=" + value(record, "pid=");
        if (rc == 42) return "the guest init asked for a soft reboot (zygote died)";
        if (rc > 128) return "the guest init ended on signal " + (rc - 128) + " without a shutdown request";
        return "the guest init ended with status " + rc + " without a shutdown request";
    }

    private static String value(String record, String key) {
        if (record == null) return null;
        for (String line : record.split("\n")) if (line.startsWith(key)) return line.substring(key.length()).trim();
        return null;
    }
}
