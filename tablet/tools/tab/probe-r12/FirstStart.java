package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.Arrays;

/** The switch ro.rh.places_first=N: the pool uses N places instead of ro.rh.zb.places in the first start of a new guest, and only
 *  there. That start does everything a guest does once, and nothing is switched off in it yet, so with few places the full pool ends
 *  programs that are in use. "First" is every start before a person has finished the setup, so one that is cut before that is
 *  followed by another first one. The sign is Android's own (user_setup_complete in the settings of the person's user), none of ours:
 *  a guest from before this switch has it too. In doubt a start is not the first: the smaller number, as in every other start. Not
 *  in doubt, but a first start: no users yet, or a user's folder without the file of the settings (it is one of the first that Android writes there).
 *  The pool reads its number from files/tune.prop, once, so the app writes it there before the guest starts. */
final class FirstStart {
    static final String KEY = "ro.rh.places_first", PLACES = "ro.rh.zb.places";
    private static final int MIN = 48, MAX = 60;  // what the pool takes; any other number means "all" to it
    private static final int MOST = 4 << 20;      // bytes of a settings file; those seen have some 20 thousand
    private static final byte[] NAME = "user_setup_complete".getBytes(StandardCharsets.US_ASCII);

    /** The list for this start; it is one of the other two, the app's own and the same with the larger number. */
    final String props;
    private final String plain, larger;
    /** Why this start has its number, for the log; null: the switch is not in the list, and nothing was looked at. */
    final String why;

    private FirstStart(boolean first, String plain, String larger, String why) {
        this.props = first ? larger : plain;
        this.plain = plain;
        this.larger = larger;
        this.why = why;
    }

    /** props: the app's own list, KEY=VALUE lines. */
    static FirstStart decide(String props, File guestroot) {
        String first = value(props, KEY), places = value(props, PLACES);
        if (first == null) return new FirstStart(false, props, props, null);
        int f = number(first), p = number(places);
        if (f <= p || p < MIN || f > MAX)
            return new FirstStart(false, props, props, KEY + "=" + first + " is not used: it has to be more than " + PLACES + "=" + places
                    + ", both " + MIN + " to " + MAX);
        String larger = with(props, first), not = notFirst(guestroot);
        return new FirstStart(not == null, props, larger,
                not == null ? "a first start, nobody has finished the setup" : "not a first start, " + not);
    }

    /** The list is one the app wrote: a cut between its two files must not make it a round's own list. */
    boolean isOurs(byte[] list) {
        return Arrays.equals(list, plain.getBytes(StandardCharsets.UTF_8)) || Arrays.equals(list, larger.getBytes(StandardCharsets.UTF_8));
    }

    /** The value of the last line of that key, as in the guest's properties; null without one. */
    static String value(String props, String key) {
        String v = null;
        for (String line : props.split("\n")) if (line.startsWith(key + "=")) v = line.substring(key.length() + 1);
        return v;
    }

    /** What the pool will read, for the log. */
    static String inForce(File tune) {
        try {
            return value(new String(Files.readAllBytes(tune.toPath()), StandardCharsets.UTF_8), PLACES);
        } catch (IOException e) {
            return "not read";
        }
    }

    private static int number(String s) {
        return s != null && s.matches("[0-9]{2}") ? Integer.parseInt(s) : -1;
    }

    private static String with(String props, String places) {
        StringBuilder out = new StringBuilder();
        for (String line : props.split("\n")) out.append(line.startsWith(PLACES + "=") ? PLACES + "=" + places : line).append('\n');
        return out.toString();
    }

    /** null when nobody has finished the setup, else why this start does not count as a first one. */
    private static String notFirst(File guestroot) {
        Path users = new File(guestroot, "data/system/users").toPath();
        if (absent(users)) return null;
        String[] names = users.toFile().list();
        if (names == null) return "the users could not be read";
        String doubt = null;
        for (String user : names) {
            if (!user.matches("[1-9][0-9]+")) continue;  // user 0 is nobody's: his sign is set without a person
            Path file = users.resolve(user).resolve("settings_secure.xml");
            if (absent(file)) continue;
            char said = '?';
            try {
                said = setup(bounded(file));
            } catch (IOException | RuntimeException e) {
                // stays in doubt
            }
            if (said == '1') return "user " + user + " has finished the setup";
            if (said != '0') doubt = "it could not be read whether user " + user + " has finished the setup";
        }
        return doubt;
    }

    /** The whole file. The guest writes there what it likes, and this runs in the app before the guest starts: a pipe would hold the start
     *  for ever, and a link or a very large file could end the app. */
    private static byte[] bounded(Path file) throws IOException {
        if (!Files.readAttributes(file, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS).isRegularFile()) throw new IOException("not a plain file");
        try (InputStream in = Files.newInputStream(file, LinkOption.NOFOLLOW_LINKS)) {
            byte[] b = in.readNBytes(MOST + 1);
            if (b.length > MOST) throw new IOException("too large");
            return b;
        }
    }

    /** Seen that it is not there; one that may not be looked at is not absent. */
    private static boolean absent(Path p) {
        return Files.notExists(p, LinkOption.NOFOLLOW_LINKS);
    }

    /** The value of user_setup_complete in Android's binary XML: '1', '0', or '?' for everything else. The bytes are those of
     *  BinaryXmlSerializer: attribute 0x2f, its name as a number of two bytes, the text's length in two bytes, the text. */
    static char setup(byte[] b) {
        if (b.length < 4 || b[0] != 'A' || b[1] != 'B' || b[2] != 'X' || b[3] != 0) return '?';
        char said = '?';
        int found = 0;
        for (int i = 9; i + NAME.length + 7 <= b.length; i++) {
            if (b[i] != NAME[0] || b[i - 1] != NAME.length || b[i - 2] != 0 || b[i - 5] != 0x2f
                    || !Arrays.equals(NAME, Arrays.copyOfRange(b, i, i + NAME.length))) continue;
            found++;
            int v = i + NAME.length;
            boolean one = b[v] == 0x2f && b[v + 3] == 0 && b[v + 4] == 1;  // the next attribute, its text one byte long
            said = one && (b[v + 5] == '1' || b[v + 5] == '0') ? (char) b[v + 5] : '?';
        }
        return found == 1 ? said : '?';
    }
}
