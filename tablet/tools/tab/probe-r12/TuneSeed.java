package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** Default profile: assets/rt/tune.default becomes files/tune.prop whenever there is
 *  none or an empty one (the harness's prep touches it; experiment_revert removes it), so the promo APK always boots
 *  the promo stack unless a round wrote its own non-empty tune. files/tune.prop.auto keeps a copy of what was seeded.
 *  Refresh: tune.prop byte-identical to tune.prop.auto (our seed, untouched) and the APK's default differs -> both
 *  replaced, so a newer promo APK applies over an older seed. Any other non-empty tune.prop is left as it is.
 *  With ro.rh.places_first in the default, a new guest's first starts have another number of places (FirstStart.java).
 *  Int branches ship the default empty: nothing is read or written, so experiments are unaffected. */
final class TuneSeed {
    /** def: the text of assets/rt/tune.default. Returns what was done, as lines for the log. */
    static List<String> seed(File files, String def) {
        List<String> said = new ArrayList<>();
        File tune = new File(files, "tune.prop");
        File mark = new File(files, "tune.prop.auto");
        File next = new File(files, "tune.prop.auto.seed-tmp");   // the marker of the list that is being written: there only while the two change places
        StringBuilder props = new StringBuilder();
        int keys = 0;
        for (String line : def.split("\n")) {
            String l = line.trim();
            if (l.isEmpty() || l.startsWith("#") || l.indexOf('=') <= 0) continue;
            props.append(l).append('\n');
            keys++;
        }
        String why;
        if (keys == 0) {
            why = "none in this APK";
        } else {
            FirstStart first = FirstStart.decide(props.toString(), new File(files, "guestroot"));
            byte[] b = first.props.getBytes(StandardCharsets.UTF_8);
            String places = first.why;
            try {
                byte[] seeded = mark.exists() ? Files.readAllBytes(mark.toPath()) : null;
                byte[] cur = tune.length() > 0 ? Files.readAllBytes(tune.toPath()) : null;
                // tune.prop identical to this APK's default is ours too, whatever the marker says: a crash between the
                // two renames below leaves tune = new default with the old (or no) marker (independent review 12-20).
                boolean current = cur != null && Arrays.equals(cur, b);
                // And one that an app before this one was writing when it was ended: else its list would count as a round's own for every later app.
                boolean ours = cur != null && (first.isOurs(cur) || seeded != null && Arrays.equals(cur, seeded)
                        || next.length() == cur.length && Arrays.equals(cur, Files.readAllBytes(next.toPath())));
                String act = null;
                if (cur == null) act = seeded == null ? "applied" : "re-seeded";
                else if (ours && !current) act = "refreshed";
                if (act == null) {
                    if (!ours) {
                        why = "skipped: tune.prop present (" + tune.length() + " bytes, a round's own tune)";
                        if (places != null) places = "a round's own tune, left as it is";
                    } else if (seeded == null || !Arrays.equals(seeded, b)) {
                        writeAtomic(files, mark, b);  // repair: the marker always names what tune.prop holds
                        why = "kept: tune.prop is the current seed (marker repaired)";
                    } else {
                        why = "kept: tune.prop is the current seed";
                    }
                } else {
                    // tune.prop first, then the marker, each tmp + rename: a crash in between is repaired above.
                    Files.write(next.toPath(), b);
                    writeAtomic(files, tune, b);
                    writeAtomic(files, mark, b);
                    why = act + ": " + keys + " keys to files/tune.prop (+ tune.prop.auto)";
                }
            } catch (IOException e) {
                why = "failed: " + e;
            }
            if (places != null) said.add("places for this start: " + FirstStart.inForce(tune) + ", " + places);
        }
        said.add("tune default " + why);
        return said;
    }

    private static void writeAtomic(File dir, File dest, byte[] data) throws IOException {
        File tmp = new File(dir, dest.getName() + ".seed-tmp");
        Files.write(tmp.toPath(), data);
        if (!tmp.renameTo(dest)) throw new IOException("rename " + tmp + " -> " + dest);
    }
}
