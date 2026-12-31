package dev.iml1s.rehost;

import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.SecureDirectoryStream;
import java.nio.file.attribute.BasicFileAttributeView;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** The parts of EmulatedStorage that need no Android: tools/tab/probe-r12/test_storage.py runs them. */
final class StorageRules {
    static final String STORE = "/data/media";
    static final int FIRST_DESKTOP_USER = 10;   // user 0 has no desktop: its volume keeps no media provider, and nothing of its is ever taken away

    private static final Pattern APP = Pattern.compile("[A-Za-z][A-Za-z0-9_]*(\\.[A-Za-z0-9_]+)+");
    private static final Pattern APP_DIR = Pattern.compile("/storage/emulated/(\\d+)/Android/(data|media|obb)/([A-Za-z0-9_.]+)((?:/[^/]+)*)/*");

    /** The folders to make for an app's own folder on the volume, the app's first and each one inside it after it; null: not such a path. */
    static String[] appDirs(String path) {
        Matcher m = path == null ? null : APP_DIR.matcher(path);
        if (m == null || !m.matches()) return null;
        String app = STORE + "/" + m.group(1) + "/Android/" + m.group(2) + "/" + m.group(3);
        String[] inside = m.group(4).isEmpty() ? new String[0] : m.group(4).substring(1).split("/");
        String[] out = new String[inside.length + 1];
        if (dots(m.group(3))) return null;
        out[0] = app;
        for (int i = 0; i < inside.length; i++) {
            if (dots(inside[i])) return null;
            out[i + 1] = out[i] + "/" + inside[i];
        }
        return out;
    }

    private static boolean dots(String name) {
        return name.equals(".") || name.equals("..");
    }

    /** Whether an app's folder, as Android names it, lies on the volume of the app's own user. Android has checked that before: this is the second lock. */
    static boolean sameUser(String path, int uid) {
        Matcher m = APP_DIR.matcher(path);
        return uid >= 0 && m.matches() && m.group(1).equals(String.valueOf(uid / 100000));
    }

    /**
     * Who has a volume: each desktop user, and user 0. The Storage page of Settings asks the media provider of every user for sizes, and the
     * one of user 0 has no answer without a volume: the page ended there.
     */
    static boolean hasVolume(int user) {
        return user == 0 || user >= FIRST_DESKTOP_USER;
    }

    interface Uid<T> { int of(T what) throws IOException; }

    /** Of an app, in whichever user: the numbers below belong to Android's own parts. */
    static boolean isApp(int uid) {
        return uid % 100000 >= 10000;
    }

    /**
     * The folders that uninstalled apps left on a user's volume, user 0's too. Android names a new app by an old number, and the number owns the
     * folder. uid: -1 for an app that Android does not know; owner: of the folder. One that no app owns stays.
     */
    static int removeLeftovers(Path store, int user, Uid<String> uid, Uid<Path> owner) throws IOException {
        if (uid.of("android") < 0) throw new IOException("no answer about apps");   // nothing is taken away on a wrong answer
        int n = 0;
        for (String kind : new String[] {"data", "media", "obb"}) {
            Path way = Path.of(String.valueOf(user), "Android", kind);
            try (DirectoryStream<Path> apps = Files.newDirectoryStream(store.resolve(way))) {
                for (Path p : apps) {
                    if (!Files.isDirectory(p, LinkOption.NOFOLLOW_LINKS) || !APP.matcher(p.getFileName().toString()).matches()) continue;
                    if (uid.of(p.getFileName().toString()) != -1 || !isApp(owner.of(p))) continue;
                    if (deleteTree(store, way.resolve(p.getFileName()))) n++;
                }
            }
        }
        return n;
    }

    interface User { Boolean partial(int user) throws Exception; }   // null: Android knows no such user

    /**
     * Whether a user is going, or gone. Android asks for the files to be destroyed also when it could not prepare a user who
     * stays. One that is half made has no files yet. No answer is not a yes.
     */
    static boolean leaving(int user, User known) {
        try {
            Boolean partial = known.partial(user);
            return partial == null || partial;
        } catch (Exception e) {
            return false;
        }
    }

    /**
     * Whether the user is not on Android's list, or half made: Android answers the same for both. One who is still going is on it. Somebody
     * new is protected by Android's call 43 (SecondLook.end) and by Android not giving a number twice in one run of its system server.
     * No answer is not a yes.
     */
    static boolean unknown(int user, User known) {
        try {
            return known.partial(user) == null;
        } catch (Exception e) {
            return false;
        }
    }

    /**
     * Takes the files of a removed user away: the next one with this number must not find them. Never those of the first desktop
     * user: when Android has lost its list of users, it takes them for a stranger's. Returns whether they are gone.
     */
    static boolean removeUser(Path store, int user, User known) throws IOException {
        if (user <= FIRST_DESKTOP_USER || !leaving(user, known)) return false;
        deleteTree(store, Path.of(String.valueOf(user)));
        return true;
    }

    /** Folders in folders. Each one that is open costs two handles and a piece of the thread's stack. The deepest seen in a guest was 9. */
    private static final int DEEPEST = 200;

    /**
     * What is at `way` below a place, and all in it. Returns whether something was there: this may be the second time. A program of the
     * user may still run and put a link where a folder was a moment ago, and all of the guest is one uid outside. So only the place
     * itself is opened by a path. All below it is reached by its name in the folder that is open: a link on the way is an error, and at
     * the end it goes itself, never what it leads to. In the guest that is true with the layer's switch fd_delete, which the start script
     * turns on with a user's removal and with shared storage: without it the layer makes a path of the open folder and the name again, and
     * deletes what lies there by then. It holds in a folder of ours that is mounted too (/data/media with ro.rh.storage=1).
     * What is no folder any more by the time it is opened or deleted as one is an error too, and the next look or start goes on.
     */
    static boolean deleteTree(Path place, Path way) throws IOException {
        return at(place, way, (in, name) -> delete(in, name, 0));
    }

    interface Last { void at(SecureDirectoryStream<Path> in, Path name) throws IOException; }

    /** The same way down for something else than deleting: `last` gets the open folder and the name in it. False: not there. */
    static boolean at(Path place, Path way, Last last) throws IOException {
        DirectoryStream<Path> all;
        try {
            all = Files.newDirectoryStream(place);
        } catch (NoSuchFileException e) {
            return false;
        }
        try (all) {
            if (!(all instanceof SecureDirectoryStream)) throw new IOException("this Java has no folders by handle");
            return below((SecureDirectoryStream<Path>) all, way, last);
        }
    }

    private static boolean below(SecureDirectoryStream<Path> in, Path way, Last last) throws IOException {
        Path name = way.getName(0);
        try {
            isFolder(in, name);
        } catch (NoSuchFileException e) {
            return false;
        }
        if (way.getNameCount() == 1) {
            last.at(in, name);
            return true;
        }
        try (SecureDirectoryStream<Path> next = in.newDirectoryStream(name, LinkOption.NOFOLLOW_LINKS)) {
            return below(next, way.subpath(1, way.getNameCount()), last);
        }
    }

    private static void delete(SecureDirectoryStream<Path> in, Path name, int depth) throws IOException {
        if (depth > DEEPEST) throw new IOException("too many folders in folders");
        if (!isFolder(in, name)) {
            in.deleteFile(name);
            return;
        }
        deleteFolder(in, name, depth, open -> true);
    }

    interface Wanted { boolean is(SecureDirectoryStream<Path> open) throws IOException; }

    /** wanted is asked of the folder that is open, before anything in it goes. Returns false if it was not that one, and then nothing is touched. */
    static boolean deleteFolder(SecureDirectoryStream<Path> in, Path name, int depth, Wanted wanted) throws IOException {
        try (SecureDirectoryStream<Path> all = in.newDirectoryStream(name, LinkOption.NOFOLLOW_LINKS)) {
            if (!wanted.is(all)) return false;
            for (Path p : all) {
                try {
                    delete(all, p.getFileName(), depth + 1);
                } catch (NoSuchFileException e) {
                    // Somebody else was faster. If it only moved within the folder, that one is not empty, and that is an error.
                }
            }
        }
        in.deleteDirectory(name);
        return true;
    }

    private static boolean isFolder(SecureDirectoryStream<Path> in, Path name) throws IOException {
        return in.getFileAttributeView(name, BasicFileAttributeView.class, LinkOption.NOFOLLOW_LINKS).readAttributes().isDirectory();
    }

    /**
     * The first message of a FUSE mount: struct fuse_in_header (40 bytes) and struct fuse_init_in (64). Version 7.13 with no
     * abilities: from 7.14 on libfuse moves data with splice(), and with passthrough the media provider opens every file through
     * the mount.
     */
    static byte[] fuseInit() {
        ByteBuffer b = ByteBuffer.allocate(40 + 64).order(ByteOrder.LITTLE_ENDIAN);
        b.putInt(b.capacity()).putInt(26 /* FUSE_INIT */).putLong(1 /* unique */).putLong(0 /* node */);
        b.putInt(0).putInt(0).putInt(0).putInt(0);   // uid, gid, pid, extensions
        b.putInt(7).putInt(13).putInt(128 << 10 /* read ahead */).putInt(0 /* flags */);
        return b.array();
    }

    /** An error for the log, below the line that names it, with all that is in it. There are names in it that programs chose: none of them begins a line of its own. */
    static String told(Throwable e) {
        StringBuilder to = new StringBuilder();
        told(e, "", to, 0);
        return to.toString();
    }
    private static void told(Throwable e, String what, StringBuilder to, int inside) {
        to.append("\n").append(what).append(e.toString().replaceAll("[^ -~]", "?"));
        StackTraceElement[] at = e.getStackTrace();
        for (int i = 0; i < Math.min(at.length, 8); i++) to.append("\n    at ").append(at[i]);
        if (inside > 3) return;
        for (Throwable s : e.getSuppressed()) told(s, "and: ", to, inside + 1);
        if (e.getCause() != null) told(e.getCause(), "from: ", to, inside + 1);
    }
}
