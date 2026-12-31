package dev.iml1s.rehost;

import java.io.IOException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;
import java.util.function.IntPredicate;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The folders of a removed user (tune ro.rh.user_folders=1, default off): what vold makes for a user and takes away. Android
 * empties the apps' ones itself and leaves the folders, with the user's serial number on them, and all of misc_* and vendor_*
 * to vold. While they are there, the next user with this number cannot be made. With them go his files in Android's job store.
 * test_user_folders.py runs this without Android.
 */
final class UserFolders {
    private static final String[] PLACES = {"media", "vendor_ce", "misc_ce", "system_ce", "user", "vendor_de", "misc_de", "misc/profiles/cur", "system_de"};
    /** Android looks here at each start for users it does not know, and then asks again: so this one goes when all others are gone. */
    private static final String LAST = "user_de";
    /**
     * Android's job store: a file for each uid, with two side names (AtomicFile). After a removal that ran to its end Android has
     * emptied the user's files. After one that was cut it does not: the next start loads them, drops the jobs of a user it does not
     * know from its memory only and writes nothing, so a new user with the number could get them. At a start we are asked after that, and
     * in a removal after Android has dropped them, so what it still writes has none of them.
     */
    private static final String JOBS = "system/job";
    /**
     * Android's own folder of a user, not the file N.xml beside it. Android takes it itself just before it asks, but not when its deletion before
     * that failed (SecondLook), and at a start it does not look here for users it does not know. So it goes before the last one, by which
     * the next start finds what a cut has left, and only when Android is through with the user.
     */
    private static final String ANDROIDS = "system/users";
    private static final Pattern JOB_FILE = Pattern.compile("jobs_([1-9][0-9]{0,9})\\.xml(\\.new|\\.bak)?");
    private static final int PER_USER = 100000;

    interface Caches { String remove() throws IOException; }

    /**
     * Returns how many places had something; -1: the user stays, nothing is touched. Both storage classes go, whichever Android asks
     * for: it asks for the first one only while it makes a user, and what is left of the other one then would be the new user's.
     * What cannot be deleted does not keep the other places from going, but the last one: Android asks again only while that is there.
     * caches: what lies outside his folders under the numbers of his programs (UserCaches), after them: a program that ran until then may have made one.
     */
    static int remove(Path data, int user, IntPredicate leaving, boolean unlisted, Caches caches, Consumer<String> say) throws IOException {
        if (user <= StorageRules.FIRST_DESKTOP_USER || !leaving.test(user)) return -1;
        int n = 0;
        Path his = Path.of(String.valueOf(user));
        IOException failed = new IOException("not all of user " + user + " is gone");
        try {
            boolean again = !Files.exists(data.resolve(LAST).resolve(String.valueOf(user)), LinkOption.NOFOLLOW_LINKS);
            String done = jobs(data.resolve(JOBS), user, again);
            if (done != null) say.accept(done);
        } catch (IOException | RuntimeException e) {
            failed.addSuppressed(e);        // of the jobs
        }
        List<String> places = new ArrayList<>(List.of(PLACES));
        if (unlisted) places.add(ANDROIDS);
        for (String place : places) {
            try {
                if (StorageRules.deleteTree(data.resolve(place), his)) n++;
            } catch (IOException | RuntimeException e) {
                failed.addSuppressed(e);        // of a folder
            }
        }
        try {
            String went = caches.remove();
            if (went != null) say.accept(went);
        } catch (IOException | RuntimeException e) {
            failed.addSuppressed(e);        // of the caches
        }
        if (failed.getSuppressed().length > 0) throw failed;
        return StorageRules.deleteTree(data.resolve(LAST), his) ? n + 1 : n;
    }

    /**
     * Whose a file is says the uid in its name. Only plain files go. What has no name as Android makes it is left alone and named.
     * Returns what was done, for the log; null: this was done before, and there is nothing new.
     */
    private static String jobs(Path store, int user, boolean again) throws IOException {
        List<Path> his = new ArrayList<>(), odd = new ArrayList<>();
        try (DirectoryStream<Path> all = Files.newDirectoryStream(store)) {
            for (Path file : all) {
                Matcher name = JOB_FILE.matcher(file.getFileName().toString());
                if (!name.matches() || !Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS)) odd.add(file.getFileName());
                else if (Long.parseLong(name.group(1)) / PER_USER == user) his.add(file);
            }
        } catch (NoSuchFileException e) {
            return again ? null : "no job store";
        }
        if (his.isEmpty() && again) return null;
        for (String end : new String[] {".bak", ".new", ".xml"}) {      // Android takes a .bak in place of the .xml: that one may not be left alone
            for (Path file : his) if (file.toString().endsWith(end)) Files.deleteIfExists(file);
        }
        return his.size() + " job files removed" + (odd.isEmpty() ? "" : "; left alone, " + odd.size() + ": " + odd.subList(0, Math.min(5, odd.size())));
    }
}
