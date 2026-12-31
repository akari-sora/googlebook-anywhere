package dev.iml1s.rehost;

import java.io.IOException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.util.function.IntPredicate;
import java.util.regex.Pattern;

/**
 * Our own recorder's notes about a removed user's programs (rhshim_crash.c: crash-PID-TID.txt, snap-PID-TID.txt): program names, register
 * values, file paths. They go with the user's folders (UserFolders). Whose a note is says the file's owner and nothing else: Android's
 * number of the user is the uid divided by 100000. A note stays when its owner cannot be read, and so does one of root, who also owns
 * what has no owner in our table. test_user_notes.py runs this without Android.
 */
final class UserNotes {
    private static final Pattern NOTE = Pattern.compile("(crash|snap)-[0-9]+-[0-9]+\\.txt");
    private static final int PER_USER = 100000;

    /**
     * log: the notes; copies: where the recorder writes the same note once more. A copy goes with its note, by the same name, since it
     * may have no owner of its own. Returns null when the user stays and nothing was looked at, else what was done, for the log.
     */
    static String remove(Path log, Path copies, int user, IntPredicate leaving, StorageRules.Uid<Path> owner) throws IOException {
        if (user <= StorageRules.FIRST_DESKTOP_USER || !leaving.test(user)) return null;
        int gone = 0, twice = 0, root = 0, unread = 0, failed = 0;
        try (DirectoryStream<Path> all = Files.newDirectoryStream(log)) {
            for (Path note : all) {
                String name = note.getFileName().toString();
                if (!NOTE.matcher(name).matches() || !plain(note)) continue;
                int uid;
                try {
                    uid = owner.of(note);
                } catch (IOException | RuntimeException e) {
                    unread++;
                    continue;
                }
                if (uid == 0) root++;
                if (uid / PER_USER != user) continue;
                try {
                    Path copy = copies.resolve(name);
                    if (plain(copy) && Files.deleteIfExists(copy)) twice++;     // first: without its note nobody would find it again
                    if (Files.deleteIfExists(note)) gone++;
                } catch (IOException e) {
                    failed++;
                }
            }
        } catch (NoSuchFileException e) {
            return "no notes";
        }
        return gone + " notes removed, " + twice + " second copies; stay: " + failed + " not deletable, " + unread + " with an owner that cannot be read, " + root + " of root";
    }

    /** A file itself, not a folder and not a link to one. */
    private static boolean plain(Path p) {
        return Files.isRegularFile(p, LinkOption.NOFOLLOW_LINKS);
    }
}
