package dev.iml1s.rehost;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.SecureDirectoryStream;
import java.nio.file.attribute.PosixFileAttributeView;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The drawing caches of a removed user's programs: one folder for each uid, in the guest's /tmp, which only the next start empties, or with
 * ro.rh.shader_cache=data in a place that no start empties. They go with the user's folders (UserFolders). Whose a folder is says its owner and nothing else:
 * Android's number of the user is the uid divided by 100000.
 *
 * Every program may write in /tmp and rename there what is not its own. So the owner that is read by the name only says which folders to look at. The one that
 * counts is asked of the folder that is open, and by that one its content goes (in the guest: with the layer's switch fd_delete, which the start script turns
 * on with a user's removal). If somebody changes the names after that, it costs an empty folder at most, or leaves one entry of the owners' table without a file.
 * For a file or a link there is no such proof: it stays and is named. test_user_caches.py runs this without Android.
 */
final class UserCaches {
    /** A folder to look in: `way` below `start`. No link on the way, and it is none itself. */
    static final class Place {
        final Path start, way;
        Place(Path start, Path way) { this.start = start; this.way = way; }
    }
    /** Of one reading: the number, what an open folder's owner is compared with, and whether it is a folder. */
    static final class Owner {
        final int uid;
        final Object who;
        final boolean folder;
        Owner(int uid, Object who, boolean folder) { this.uid = uid; this.who = who; this.folder = folder; }
    }
    interface Reader { Owner of(Path p) throws IOException; }
    interface Owned { boolean by(SecureDirectoryStream<Path> open, Object who) throws IOException; }

    private static final int PER_USER = 100000;
    private static final Pattern NUMBERED = Pattern.compile("(?:mesa_cache_)?([1-9][0-9]{0,9})");

    private final int user;
    private final Reader owner;
    private final Owned owned;
    private final List<String> odd = new ArrayList<>(), foreign = new ArrayList<>();
    private int gone, ofRoot;

    private UserCaches(int user, Reader owner, Owned owned) {
        this.user = user;
        this.owner = owner;
        this.owned = owned;
    }

    /** Returns what was done, for the log; null: there was nothing of him. What cannot be deleted does not keep the rest from going, and is an error at the end, which says how many went. */
    static String remove(List<Place> places, int user, Reader owner, Owned owned) throws IOException {
        UserCaches c = new UserCaches(user, owner, owned);
        IOException failed = new IOException();
        for (Place at : places) {
            try {
                StorageRules.at(at.start, at.way, (in, name) -> {
                    try (SecureDirectoryStream<Path> open = in.newDirectoryStream(name, LinkOption.NOFOLLOW_LINKS)) {
                        for (Path p : open) c.look(open, p, failed);
                    }
                });
            } catch (IOException | RuntimeException e) {
                failed.addSuppressed(e);        // of a place
            }
        }
        if (failed.getSuppressed().length == 0) return c.said();
        IOException all = new IOException("not all caches of user " + user + " are gone, " + c.gone + " drawing caches removed");
        for (Throwable one : failed.getSuppressed()) all.addSuppressed(one);
        throw all;
    }

    private void look(SecureDirectoryStream<Path> in, Path p, IOException failed) {
        Path name = p.getFileName();
        try {
            Owner o;
            try {
                o = owner.of(p);
            } catch (IOException e) {
                if (Files.notExists(p, LinkOption.NOFOLLOW_LINKS)) return;        // it went by itself
                throw e;
            }
            if (o.uid / PER_USER != user) {
                Matcher m = NUMBERED.matcher(name.toString());
                if (!m.matches() || Long.parseLong(m.group(1)) / PER_USER != user) return;
                if (o.uid == 0) ofRoot++; else foreign.add(name.toString());
            } else if (!o.folder) {
                odd.add(name.toString());
            } else if (StorageRules.deleteFolder(in, name, 0, open -> owned.by(open, o.who))) {
                gone++;
            } else {
                throw new IOException(plain(name.toString()) + " is somebody else's by now");
            }
        } catch (IOException | RuntimeException e) {
            failed.addSuppressed(e);        // of one entry
        }
    }

    private String said() {
        if (gone + ofRoot == 0 && odd.isEmpty() && foreign.isEmpty()) return null;
        return gone + " drawing caches removed" + (odd.isEmpty() ? "" : "; left alone, his and no folder: " + few(odd))
                + (foreign.isEmpty() ? "" : "; left alone, his number and another owner: " + few(foreign)) + (ofRoot == 0 ? "" : "; left alone, his number and of root: " + ofRoot);
    }

    private static String few(List<String> names) {
        names.sort(null);
        names.replaceAll(UserCaches::plain);
        return names.size() + " " + names.subList(0, Math.min(5, names.size()));
    }

    /** Every program may choose a name in /tmp. In the log it can be no line of its own and none of our words. */
    private static String plain(String name) { return name.replaceAll("[^A-Za-z0-9._-]", "?"); }

    static Owner read(Path p) throws IOException {
        Map<String, Object> a = Files.readAttributes(p, "unix:uid,owner,isDirectory", LinkOption.NOFOLLOW_LINKS);
        return new Owner((Integer) a.get("uid"), a.get("owner"), (Boolean) a.get("isDirectory"));
    }

    /** Asks the open folder itself, not the name it was found by. */
    static boolean owned(SecureDirectoryStream<Path> open, Object who) throws IOException {
        return open.getFileAttributeView(PosixFileAttributeView.class).readAttributes().owner().equals(who);
    }
}
