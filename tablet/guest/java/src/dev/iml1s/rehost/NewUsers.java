package dev.iml1s.rehost;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.regex.Pattern;

/**
 * Nobody makes a further user, a guest session or a profile (tune ro.rh.no_new_users=1, default off): Android's own restrictions. For user 0 and
 * every full user no_add_user and the three for a private space, a work profile and a cloned app; no_add_guest for user 0. Android asks the
 * restriction of the user who CALLS, not of the one who gets the profile (createUserInternal in the image's services.jar): a command calls as
 * user 0, a page of Settings as the user in front. Users who are already there stay, and removing one ends as without this switch: so the log
 * says how many there are.
 *
 * Android keeps a restriction in the user's file, also over an update and a way back to an older app. So a note of ours says which ones WE set,
 * one line each ("10 no_add_user"), and only these are taken back. One that somebody else set gets no line. The note is written before the
 * restriction and goes after it: a start that is cut in between leaves a line too many, never a restriction that nobody takes back.
 * test_new_users.py runs this without Android.
 */
final class NewUsers {
    /** What is asked of Android's user service (NewUsersStart). */
    interface Users {
        /** Everybody who is there, by number; true: one of Android's "full" users, not a profile of another one. */
        Map<Integer, Boolean> there() throws Exception;
        /** Whether the part of a restriction that set() writes is on, not what a policy adds to it. */
        boolean has(int user, String key) throws Exception;
        void set(int user, String key, boolean on) throws Exception;
        /** Android writes the user's file a little after set(). Waits for that; false: not seen. */
        boolean saved(int user) throws Exception;
        /** The names in a folder to the disk. A file's own force() is not that: after a power cut the old name could be back. */
        void force(Path folder) throws Exception;
    }

    private static final String ADD_USER = "no_add_user", ADD_GUEST = "no_add_guest";
    private static final List<String> ADD_PROFILE = List.of("no_add_private_profile", "no_add_managed_profile", "no_add_clone_profile");
    private static final Pattern LINE = Pattern.compile("(0|[1-9][0-9]{0,5}) (" + ADD_USER + "|" + ADD_GUEST + "|" + String.join("|", ADD_PROFILE) + ")");

    private final Path note;
    private final Users users;
    private Set<String> ours = new TreeSet<>();
    private int others, further;

    private NewUsers(Path note, Users users) {
        this.note = note;
        this.users = users;
    }

    /** What this start does: true sets, false takes back, null is nothing at all. With the removal of a user on, this switch counts as off. */
    static Boolean job(String asked, String removal, boolean noteThere) {
        if ("1".equals(asked) && !"1".equals(removal)) return true;
        return noteThere ? false : null;
    }

    /** Returns the line for the log. It begins with "RED" if something is not as it should be. The start goes on in any case. */
    static String run(boolean on, Path note, StorageRules.Uid<Path> owner, Users users) {
        NewUsers n = new NewUsers(note, users);
        List<String> red = new ArrayList<>();
        int all = 0, done = 0;
        try {
            // Root takes back what the note says: so it counts only as a plain file of root's.
            if (Files.exists(note, LinkOption.NOFOLLOW_LINKS)) {
                if (Files.isRegularFile(note, LinkOption.NOFOLLOW_LINKS) && owner.of(note) == 0) n.read();
                else red.add("the note is not a file of ours and does not count");
            }
            Set<String> what = on ? n.wanted() : new TreeSet<>(n.ours);
            all = what.size();
            for (String w : what) {
                try {
                    if (on) n.add(w); else n.takeBack(w);
                    done++;
                } catch (Exception e) {
                    red.add(w + ": " + e.getMessage());
                }
            }
        } catch (Exception e) {
            red.add(e.toString());
        }
        return (red.isEmpty() ? "" : "RED, ") + (on ? "no new users: " + done + " of " + all + " set" + (n.others == 0 ? "" : ", " + n.others + " of them by somebody else") + "; further users already there: " + n.further
                : "new users again: " + done + " of " + all + " taken back") + (red.isEmpty() ? "" : "; " + String.join("; ", red));
    }

    private Set<String> wanted() throws Exception {
        Set<String> w = new TreeSet<>(List.of("0 " + ADD_USER, "0 " + ADD_GUEST));
        for (String key : ADD_PROFILE) w.add("0 " + key);       // he is no full user here, but every command calls as him
        for (Map.Entry<Integer, Boolean> u : users.there().entrySet()) {
            int user = u.getKey();
            if (user != 0 && user != StorageRules.FIRST_DESKTOP_USER) further++;
            if (!u.getValue()) continue;
            w.add(user + " " + ADD_USER);
            for (String key : ADD_PROFILE) w.add(user + " " + key);
        }
        return w;
    }

    private void add(String w) throws Exception {
        if (has(w)) {
            if (!ours.contains(w)) others++;
            return;
        }
        write(w, true);
        String said = "taken, but it is not there";
        try {
            set(w, true);
        } catch (Exception e) {
            said = "refused: " + e.getMessage();
        }
        if (has(w)) return;
        write(w, false);
        throw new IOException(said);
    }

    /**
     * The line goes when the restriction is off in Android's file too. If that was not seen, it stays and the next start looks again: Android may
     * have ended before it wrote. Only then could a restriction that somebody sets himself in between be taken back, once.
     */
    private void takeBack(String w) throws Exception {
        if (has(w)) {
            set(w, false);
            if (has(w)) throw new IOException("still there");
            if (!users.saved(user(w))) throw new IOException("not seen in the user's file, the next start looks again");
        }
        write(w, false);
    }

    private static int user(String w) {
        return Integer.parseInt(w.substring(0, w.indexOf(' ')));
    }

    private boolean has(String w) throws Exception {
        return users.has(user(w), w.substring(w.indexOf(' ') + 1));
    }

    private void set(String w, boolean on) throws Exception {
        users.set(user(w), w.substring(w.indexOf(' ') + 1), on);
    }

    private void read() throws IOException {
        for (String l : Files.readAllLines(note, StandardCharsets.ISO_8859_1)) if (LINE.matcher(l).matches()) ours.add(l);
    }

    /** The whole note anew, on the disk before anything else happens. Without a line there is no file. */
    private void write(String w, boolean on) throws Exception {
        Set<String> next = new TreeSet<>(ours);
        if (on) next.add(w); else next.remove(w);
        if (next.isEmpty()) {
            Files.deleteIfExists(note);
        } else {
            Path tmp = note.resolveSibling(note.getFileName() + ".new");
            Files.deleteIfExists(tmp);
            try (FileChannel c = FileChannel.open(tmp, Set.of(StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE),
                    PosixFilePermissions.asFileAttribute(PosixFilePermissions.fromString("rw-------")))) {
                ByteBuffer b = ByteBuffer.wrap((String.join("\n", next) + "\n").getBytes(StandardCharsets.ISO_8859_1));
                while (b.hasRemaining()) c.write(b);
                c.force(true);
            }
            Files.move(tmp, note, StandardCopyOption.ATOMIC_MOVE);
        }
        users.force(note.getParent());
        ours = next;
    }
}
