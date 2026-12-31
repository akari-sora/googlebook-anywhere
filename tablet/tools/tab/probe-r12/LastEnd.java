package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** For one log line at the start: how the app's main process ended last time, and how long ago. Android keeps the last 16 ends of
 *  ALL processes of an app together, and some 60 of ours end right behind the main one, so its record is pushed out whenever it is
 *  the first to end. So the app also keeps a note of its own, files/last-run: one line of numbers and the words below, written when
 *  the window is made, left, seen again and closed. Nothing acts on it.
 *  The words: closed (the window closed itself), dropped (Android took the window away and left the process), off (the guest was
 *  switched off), restart (of the device), update (of the app), swiped (Android removed the task: swiped out of the recent apps, or a
 *  window closed by its X), stopped (by Settings or a tool), memory, fault, killed (a signal), all-killed (all our programs at once),
 *  other (any other reason of Android's), lost (Android has no record left).
 *  With more than 16 of ours ended at once Android's own text for a removed task is gone: each program's record goes in twice, first
 *  with the text, then as a plain signal, and only the last 16 stay. So 16 signals of one moment stand for it: swiped when our window
 *  closed in that moment too; all-killed when the app was asleep and could not say so (a swipe looks like that, and maybe other ends).
 *  Swiped with record=none is no proof of a swipe: a fault of the main process in that very moment, its record pushed out, says the same.
 *  An update leaves reason 16 and a restart leaves nothing, never signals: so with the main record among them, either came later.
 *  Lost = not known. Killed can be memory too where Android does not report such ends by their own reason (memory_told=false in the line).
 *  Without a record, restart and update only say that one of them came after the last sign of life. "away" is also a dark screen, or our
 *  own page over the window. */
final class LastEnd {
    static final int WORDS = 20;                 // so many ends are remembered
    static final int KEPT = 16;                  // so many records Android keeps of one app; fewer = none was pushed out yet
    static final long ONCE = 2_000;              // ms; one moment (72 programs of ours were gone within 0.3 s)
    static final int LONGEST = 500;              // bytes; the longest note there can be is shorter, a longer file is not ours
    private static final java.util.regex.Pattern NOTE = java.util.regex.Pattern.compile("1( \\d{1,10}){3}( \\d{1,15}){4} (front|away|closed|dropped|off) "
            + "(none|[a-z-]{1,12}(,[a-z-]{1,12}){0," + (WORDS - 1) + "})\n");

    /** One of Android's records (ApplicationExitInfo). swipe: its description names a removed task. */
    static final class Kept {
        final int pid, reason;
        final long at;
        final boolean swipe;

        Kept(int pid, int reason, long at, boolean swipe) {
            this.pid = pid;
            this.reason = reason;
            this.at = at;
            this.swipe = swipe;
        }
    }

    int pid, boots, back;                        // boots: Android's count of the device's starts; back: times seen again after being left
    long update, began, at, longest;             // the app's last update; when this run began; when `state` began; the longest time away (ms)
    volatile String state = "front";             // front, away, closed, dropped, off
    String before = "none";                      // the words of the ends before this run, the newest first

    LastEnd(int pid, int boots, long update, long now) {
        this.pid = pid;
        this.boots = boots;
        this.update = update;
        began = at = now;
    }

    private boolean ours() { return state.equals("closed") || state.equals("dropped") || state.equals("off"); }

    /** The window is seen, left or closed, or the guest is switched off. False: nothing new. */
    boolean is(String to, long now) {
        if (to.equals(state) || state.equals("off")) return false;
        if (state.equals("away") && to.equals("front")) {
            back++;
            longest = Math.max(longest, now - at);
        }
        state = to;
        at = now;
        return true;
    }

    private static String word(int reason, boolean swipe, boolean updated) {
        switch (reason) {
            case 2: return "killed";                                   // REASON_SIGNALED
            case 3: return "memory";                                   // REASON_LOW_MEMORY
            case 4: case 5: case 6: case 7: return "fault";            // CRASH, CRASH_NATIVE, ANR, INITIALIZATION_FAILURE
            case 10: return swipe ? "swiped" : updated ? "update" : "stopped";      // REASON_USER_REQUESTED
            case 16: return "update";                                  // REASON_PACKAGE_UPDATED
            default: return "other";
        }
    }

    /** The line about this run, said by the run `next`, which takes over the words. kept: Android's records of our processes. */
    String line(List<Kept> kept, LastEnd next) {
        Kept own = null;
        long last = 0;
        boolean asked = true, swipe = false;     // all of ours were ended on request, or one for a removed task: then the main process was too
        boolean pushedOut = kept.size() >= KEPT; // and no record older than the last sign of life is left: the main process's may have gone too
        long from = ours() ? Math.max(began, at - 10_000) : at;      // a swipe ends the others before or while the window says "closed"
        long first = Long.MAX_VALUE, latest = 0;
        int signals = 0;
        TreeMap<Integer, Integer> others = new TreeMap<>();
        for (Kept k : kept) {
            if (k.at < from) pushedOut = false;
            if (k.at < from || k.at > next.began) continue;      // of an older run, or already of the next one
            first = Math.min(first, k.at);
            latest = Math.max(latest, k.at);
            if (k.reason == 2) signals++;
            if (k.pid == pid) {
                own = k;
                continue;
            }
            last = Math.max(last, k.at);
            others.merge(k.reason, 1, Integer::sum);
            asked &= k.reason == 10;
            swipe |= k.swipe;
        }
        boolean atOnce = signals >= KEPT && signals == kept.size() && latest - first <= ONCE;
        String word;
        long end = 0;                            // 0: some time between the last sign of life and now
        if (ours()) {
            word = state;
            if (!state.equals("off") && (swipe || own != null && own.swipe)) word = "swiped";
            else if (state.equals("closed") && atOnce && Math.abs(latest - at) <= ONCE) word = "swiped";
            else if (!state.equals("off") && own != null && word(own.reason, false, false).equals("fault")) word = "fault";
            end = at;
        } else if (own != null) {
            word = own.reason == 2 && atOnce ? "all-killed" : word(own.reason, own.swipe, next.update != update);
            end = own.at;
        } else if (next.update != update) {
            word = "update";
        } else if (next.boots != boots) {
            word = "restart";
        } else {
            word = atOnce ? "all-killed" : last > 0 && pushedOut && (asked || swipe) ? word(10, swipe, false) : "lost";
            end = last;
        }
        StringBuilder o = new StringBuilder();
        for (Map.Entry<Integer, Integer> e : others.entrySet()) o.append(o.length() == 0 ? "" : ",").append(e.getKey()).append('x').append(e.getValue());
        String s = "last-end: word=" + word + " ago_s=" + (end == 0 ? "?" : (next.began - end) / 1000) + " state=" + state
                + " state_s=" + (end == 0 ? "?" : (end - at) / 1000) + " sign_ago_s=" + (next.began - at) / 1000 + " ran_s=" + (at - began) / 1000
                + " back=" + back + " longest_away_s=" + longest / 1000 + " record=" + (own == null ? "none" : own.reason)
                + " others=" + (o.length() == 0 ? "none" : o) + " before=" + before;
        StringBuilder all = new StringBuilder(word.equals("lost") ? "lost-" + state : word);
        String[] old = before.equals("none") ? new String[0] : before.split(",");
        for (int i = 0; i < old.length && i < WORDS - 1; i++) all.append(',').append(old[i]);
        next.before = all.toString();
        return s;
    }

    String text() {
        return "1 " + pid + " " + boots + " " + back + " " + update + " " + began + " " + at + " " + longest + " " + state + " " + before + "\n";
    }

    /** null: not a whole note of ours. Nothing else of the file reaches the log. */
    static LastEnd parse(String text) {
        if (!NOTE.matcher(text).matches()) return null;
        String[] v = text.trim().split(" ");
        try {
            LastEnd l = new LastEnd(Integer.parseInt(v[1]), Integer.parseInt(v[2]), Long.parseLong(v[4]), Long.parseLong(v[5]));
            l.back = Integer.parseInt(v[3]);
            l.at = Long.parseLong(v[6]);
            l.longest = Long.parseLong(v[7]);
            l.state = v[8];
            l.before = v[9];
            return l;
        } catch (NumberFormatException e) {
            return null;
        }
    }

    static LastEnd read(File f) {
        try {
            if (f.length() > LONGEST) return null;
            return parse(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8));
        } catch (java.io.IOException e) {
            return null;
        }
    }

    void write(File f) throws java.io.IOException {
        File tmp = new File(f.getPath() + ".tmp");
        Files.write(tmp.toPath(), text().getBytes(StandardCharsets.UTF_8));
        Files.move(tmp.toPath(), f.toPath(), StandardCopyOption.ATOMIC_MOVE);
    }
}
