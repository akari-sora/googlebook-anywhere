package dev.iml1s.googlebook.rehostboot;

/** ro.rh.keep=1: whether the app asks Android to let it run while it is behind another one. It does only for work the
 *  user started: a command in the Terminal, sound, a download. Pure decisions; the caller owns the clock, looks for the
 *  work and holds the service (KeepService). After left() call next() every delay() ms until it answers DONE. */
final class KeepPolicy {
    static final int JOB = 1, SOUND = 2, DOWNLOAD = 4;              // the work, as bits
    static final int WAIT = 0, START = 1, STOP = 2, DONE = 3;       // next()'s answers

    static final long FIRST_MS = 1000;  // Android takes the service only for about 5 s after the app left the screen
    static final int FIRST_LOOKS = 4;
    static final long LOOK_MS = 5000;
    static final int QUIET_LOOKS = 4;   // 20 s without work: a gap between two songs or two downloads is shorter

    private boolean on;
    private int looks = FIRST_LOOKS;    // before the start: looks done; while on: how many in a row found nothing

    void left() { if (!on) looks = 0; }

    /** The app is in front again (or gone). True: end the service. */
    boolean back() {
        boolean was = on;
        on = false;
        looks = FIRST_LOOKS;
        return was;
    }

    long delay() { return on ? LOOK_MS : FIRST_MS; }

    int next(int work) {
        if (!on) {
            if (looks >= FIRST_LOOKS) return DONE;
            looks++;
            if (work == 0) return looks < FIRST_LOOKS ? WAIT : DONE;
            on = true;
            looks = 0;
            return START;
        }
        looks = work == 0 ? looks + 1 : 0;
        if (looks < QUIET_LOOKS) return WAIT;
        back();
        return STOP;
    }

    /** /proc/PID/stat of a command the user runs in the Terminal, in front or with &amp;: it is on a terminal and in a
     *  process group of its own, as the shell makes one per command line. The waiting shell is in its session's group. A
     *  command stopped with Ctrl-Z does not count. */
    static boolean isJob(String stat) {
        int end = stat.lastIndexOf(')');    // the name may hold spaces and brackets
        if (end < 0 || end + 2 > stat.length()) return false;
        String[] f = stat.substring(end + 2).split(" ");   // state ppid pgrp session tty_nr
        return f.length > 4 && !"0".equals(f[4]) && !f[2].equals(f[3]) && !f[0].isEmpty() && "TtZX".indexOf(f[0].charAt(0)) < 0;
    }

    static String words(int work) {
        StringBuilder s = new StringBuilder();
        if ((work & JOB) != 0) s.append("a command runs in the Terminal");
        if ((work & SOUND) != 0) s.append(s.length() == 0 ? "" : ", ").append("sound plays");
        if ((work & DOWNLOAD) != 0) s.append(s.length() == 0 ? "" : ", ").append("a download runs");
        return s.length() == 0 ? "" : Character.toUpperCase(s.charAt(0)) + s.substring(1);
    }
}
