package dev.iml1s.rehost;

import android.os.IBinder;
import android.os.Parcel;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructTimeval;
import android.util.Log;
import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Path;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * The desktop user's shared storage (tune ro.rh.storage=1, default off): the part of vold without which Android has no
 * /storage/emulated/N, and no app can save a file to Downloads.
 *
 * vold tells StorageManagerService that the user's "emulated" volume exists. The service asks for it to be mounted, and
 * vold hands it the FUSE device that the media provider serves. An app cannot mount, so the files are reached another way:
 * guest.sh puts /data/media at /storage/emulated for every guest process. The media provider still has to be started for the
 * volume, and it counts as started when the kernel's first message (FUSE_INIT) has come. It gets a socket with that one
 * message in it, and nothing after it.
 *
 * User 0 has a volume as well, for the programs that ask every user's media provider (StorageRules.hasVolume). It is the folders
 * and the word "mounted": no media provider is started for it here, and it is never removed.
 *
 * The media provider opens some files a second time through the mount, at /mnt/user/N/emulated: a photo whose place the app
 * may not know, a film that has to be converted. There is nothing at that path here, so such an open fails, or is answered by the
 * provider's own file service (ro.rh.storage_mount, StorageMount). It must never lead to the files: the app would get the photo with
 * its place.
 */
final class EmulatedStorage {
    private static final String TAG = "RhStorage", SHARED = "/storage/emulated", STORE = StorageRules.STORE;
    private static final int FIRST_DESKTOP_USER = StorageRules.FIRST_DESKTOP_USER;
    private static final int MEDIA_RW = 1023, EXT_DATA_RW = 1078, EXT_OBB_RW = 1079;
    private static final long KNOWN_PACKAGES = 0x2000;   // MATCH_UNINSTALLED_PACKAGES: also one that is gone and left its data on purpose
    private static final int MAX_FAILURES = 3;   // the service resets vold 10 s after a failed mount and would go on for ever

    // android.os.IVold, IVoldListener (all oneway) and IVoldMountCallback of this image
    private static final int SET_LISTENER = 1, RESET = 4, USER_STARTED = 8, USER_STOPPED = 9, MOUNT = 15, UNMOUNT = 16,
            SETUP_APP_DIR = 23, FIXUP_APP_DIR = 24, ENSURE_APP_DIRS = 25, DESTROY_USER_STORAGE = 50;
    private static final int ON_CREATED = 5, ON_STATE = 6, ON_PATH = 8, ON_INTERNAL_PATH = 9, ON_DESTROYED = 10;
    private static final int ON_CHECKING = 1;
    private static final int TYPE_EMULATED = 2;
    private static final int FLAG_CE = 2;        // of DESTROY_USER_STORAGE: the part with the user's shared storage
    private static final int UNMOUNTED = 0, CHECKING = 1, MOUNTED = 2, EJECTING = 5, UNMOUNTABLE = 6, REMOVED = 7;

    private static final boolean ENABLED = "1".equals(property("ro.rh.storage"));
    private static final Map<String, EmulatedStorage> volumes = new ConcurrentHashMap<>();
    private static final Map<Integer, Integer> failures = new ConcurrentHashMap<>();   // failed mounts in a row, by user
    private static final StorageAsks.Times picked = new StorageAsks.Times();
    private static volatile IBinder listener;

    private final int user;
    private final String id;
    private Runnable endKernel;   // guarded by this; closes our end of the socket: the media provider reads the other one until then

    private EmulatedStorage(int user) {
        this.user = user;
        this.id = "emulated;" + user;
    }

    static String property(String key) {
        try {
            return (String) Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, key);
        } catch (ReflectiveOperationException e) {
            return "";
        }
    }

    /** One call to vold. Its answer is always "done", which the caller of this method writes. */
    static void onVold(int code, Parcel data, int callingUid) {
        if (!ENABLED || callingUid != 0 && callingUid != 1000) return;   // vold serves root and system only
        int start = data.dataPosition();
        try {
            data.enforceInterface("android.os.IVold");
            switch (code) {
                case SET_LISTENER: listener = data.readStrongBinder(); break;
                case RESET: for (EmulatedStorage v : volumes.values()) v.destroy(); break;
                case USER_STARTED: started(data.readInt()); break;
                case USER_STOPPED: {
                    int user = data.readInt();
                    EmulatedStorage v = volumes.get("emulated;" + user);
                    if (v != null) v.destroy();
                    picked.gone(user);
                    break;
                }
                case MOUNT: {
                    EmulatedStorage v = volumes.get(data.readString());
                    data.readInt();   // flags: primary and visible, set by the service for every volume we announce
                    data.readInt();   // the user, which is in the id
                    if (v != null) v.mount(data.readStrongBinder());
                    break;
                }
                case UNMOUNT: {
                    EmulatedStorage v = volumes.get(data.readString());
                    if (v != null) v.unmount();
                    break;
                }
                case SETUP_APP_DIR: appDir(data.readString(), data.readInt(), true); break;
                case FIXUP_APP_DIR: appDir(data.readString(), data.readInt(), false); break;
                case ENSURE_APP_DIRS: {
                    String[] paths = data.createStringArray();
                    int uid = data.readInt();
                    if (paths != null) for (String p : paths) appDir(p, uid, true);
                    break;
                }
                case DESTROY_USER_STORAGE: {
                    String uuid = data.readString();
                    int user = data.readInt();
                    if (uuid != null || user < FIRST_DESKTOP_USER || (data.readInt() & FLAG_CE) == 0) break;
                    Path files = Path.of(STORE, String.valueOf(user));
                    picked.gone(user);
                    if (!files.toFile().exists()) {
                        Log.i(TAG, "user " + user + ": no shared storage left");
                        break;
                    }
                    boolean gone = code == number("destroyUserStorage") && StorageRules.removeUser(Path.of(STORE), user, EmulatedStorage::partial);
                    Log.i(TAG, "user " + user + (gone ? ": shared storage removed" : " stays: shared storage kept"));
                    break;
                }
                default: break;
            }
        } catch (ErrnoException | IOException | RuntimeException e) {
            Log.w(TAG, "vold code " + code, e);
        } finally {
            data.setDataPosition(start);
        }
    }

    /** The number of a call in this image's own IVold: those above are written down, and here a wrong one would cost the files. */
    static int number(String call) {
        try {
            java.lang.reflect.Field f = Class.forName("android.os.IVold$Stub").getDeclaredField("TRANSACTION_" + call);
            f.setAccessible(true);
            return f.getInt(null);
        } catch (ReflectiveOperationException e) {
            Log.w(TAG, call, e);
            return -1;
        }
    }

    /** For all that is taken away with a user: whether that user is really going (StorageRules.leaving). */
    static boolean leaving(int user) {
        return StorageRules.leaving(user, EmulatedStorage::partial);
    }

    /** For a second look: whether Android is through with the user (StorageRules.unknown). */
    static boolean unknown(int user) {
        return StorageRules.unknown(user, EmulatedStorage::partial);
    }

    private static Boolean partial(int user) throws ReflectiveOperationException {
        try {
            Object users = Class.forName("android.os.IUserManager$Stub").getMethod("asInterface", IBinder.class)
                    .invoke(null, android.os.ServiceManager.checkService("user"));
            Object info = Class.forName("android.os.IUserManager").getMethod("getUserInfo", int.class).invoke(users, user);
            return info == null ? null : (Boolean) info.getClass().getField("partial").get(info);
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "user " + user + ": no answer whether it stays", e);
            throw e;
        }
    }

    private static void started(int user) {
        if (!StorageRules.hasVolume(user)) return;
        if (failures.getOrDefault(user, 0) >= MAX_FAILURES) {
            Log.w(TAG, "user " + user + ": no shared storage, " + MAX_FAILURES + " mounts failed in a row");
            return;
        }
        EmulatedStorage v = new EmulatedStorage(user);
        if (volumes.putIfAbsent(v.id, v) != null) return;
        Log.i(TAG, v.id + " announced");
        v.tell(ON_CREATED, p -> {
            p.writeInt(TYPE_EMULATED);
            p.writeString("");   // no disk
            p.writeString("");   // no partition
            p.writeInt(user);
        });
        v.state(UNMOUNTED);
    }

    private void mount(IBinder callback) {
        long t0 = android.os.SystemClock.elapsedRealtime();
        state(CHECKING);
        boolean ready = false;
        FileDescriptor ours = new FileDescriptor(), theirs = new FileDescriptor();
        StorageMount reads = null;
        try {
            prepare();
            removeLeftovers();
            tell(ON_INTERNAL_PATH, p -> p.writeString(STORE));
            tell(ON_PATH, p -> p.writeString(SHARED));
            if (desktop()) {
                if (StorageMount.ENABLED) StorageMount.ends(ours, theirs);
                else Os.socketpair(OsConstants.AF_UNIX, OsConstants.SOCK_STREAM, 0, ours, theirs);
                byte[] init = StorageRules.fuseInit();
                if (Os.write(ours, init, 0, init.length) != init.length) throw new IllegalStateException("short write");
                ready = checking(callback, theirs);
                if (ready && StorageMount.ENABLED) reads = files(ours);
                else if (ready) Log.i(TAG, id + ": the media provider answered " + answer(ours));
            } else {
                ready = true;
            }
        } catch (ErrnoException | android.os.RemoteException | java.io.InterruptedIOException | RuntimeException e) {
            Log.w(TAG, id + ": mount", e);
        } finally {
            close(theirs);
            hold(!ready ? null : reads != null ? reads::end : () -> close(ours));
            if (!ready) close(ours);
        }
        if (ready) failures.remove(user);
        else failures.merge(user, 1, Integer::sum);
        state(ready ? MOUNTED : UNMOUNTABLE);
        Log.i(TAG, id + (ready ? " mounted in " : " NOT mounted after ") + (android.os.SystemClock.elapsedRealtime() - t0) + " ms");
    }

    /** Null if this mount cannot read files: it is mounted all the same. */
    private StorageMount files(FileDescriptor ours) {
        try {
            Object media = packages("resolveContentProvider", new Class<?>[] {String.class, long.class, int.class}, "media", 0L, user);
            android.content.pm.ProviderInfo p = (android.content.pm.ProviderInfo) media;
            return StorageMount.begin(user, ours, p.applicationInfo.uid, p.processName, picked.of(user));
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, id + ": no files through the mount", e);
            return null;
        }
    }

    private boolean desktop() {
        return user >= FIRST_DESKTOP_USER;
    }

    private void unmount() {
        state(EJECTING);
        hold(null);
        state(UNMOUNTED);
    }

    private void destroy() {
        volumes.remove(id, this);
        hold(null);
        state(REMOVED);
        tell(ON_DESTROYED, p -> { });
    }

    /** Keeps the kernel's end of the new session and ends the one before it. */
    private synchronized void hold(Runnable end) {
        if (endKernel != null) endKernel.run();
        endKernel = end;
    }

    static void close(FileDescriptor fd) {
        try {
            if (fd.valid()) Os.close(fd);
        } catch (ErrnoException e) {
            Log.w(TAG, "close", e);
        }
    }

    /** What vold makes on the volume before the media provider sees it, and the /sdcard that old apps use. */
    private void prepare() throws ErrnoException {
        String root = STORE + "/" + user;
        NullService.dir(STORE + "/empty", 0555, 0, 0);   // what an app sees when it looks into a public folder (tawcroot_owners_shared)
        NullService.dir(root, 0770, MEDIA_RW, MEDIA_RW);
        NullService.dir(root + "/Android", 0771, MEDIA_RW, MEDIA_RW);
        NullService.dir(root + "/Android/data", 0771, MEDIA_RW, EXT_DATA_RW);
        NullService.dir(root + "/Android/obb", 0771, MEDIA_RW, EXT_OBB_RW);
        NullService.dir(root + "/Android/media", 0771, MEDIA_RW, MEDIA_RW);
        if (!desktop()) return;   // /sdcard is the desktop user's
        NullService.dir("/storage/self", 0755, 0, 0);
        String link = "/storage/self/primary", target = SHARED + "/" + user;
        try {
            if (target.equals(Os.readlink(link))) return;
            Os.remove(link);
        } catch (ErrnoException e) {
            if (e.errno != OsConstants.ENOENT) throw e;
        }
        Os.symlink(target, link);
    }

    /**
     * Android's installd takes an app's folders away with the app. It looks for the volume among the mounts, and there is none
     * here: so they go when the volume comes, before a new app can get the old number, and when the same app comes back.
     */
    private void removeLeftovers() {
        try {
            int n = StorageRules.removeLeftovers(Path.of(STORE), user,
                    app -> (Integer) packages("getPackageUid", new Class<?>[] {String.class, long.class, int.class}, app, KNOWN_PACKAGES, user),
                    folder -> owner(folder.toString()));
            if (n > 0) Log.i(TAG, id + ": " + n + " folders of uninstalled apps removed");
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, id + ": folders of uninstalled apps", e);
        }
    }

    /** Of the file itself, never of what a link leads to. */
    static int owner(String path) throws IOException {
        try {
            return Os.lstat(path).st_uid;
        } catch (ErrnoException e) {
            throw new IOException(path, e);
        }
    }

    private static Object packages(String method, Class<?>[] types, Object... args) throws IOException {
        try {
            Object pm = Class.forName("android.app.ActivityThread").getMethod("getPackageManager").invoke(null);
            return Class.forName("android.content.pm.IPackageManager").getMethod(method, types).invoke(pm, args);
        } catch (ReflectiveOperationException e) {
            throw new IOException(method, e);
        }
    }

    /** An app's own folder belongs to the app: StorageManagerService has checked that uid and path fit together. */
    private static void appDir(String path, int uid, boolean create) throws ErrnoException, IOException {
        String[] dirs = StorageRules.appDirs(path);
        if (dirs == null || !StorageRules.isApp(uid) || !StorageRules.sameUser(path, uid)) {
            Log.w(TAG, "not an app's folder, not an app, or another user's: uid " + uid);
            return;
        }
        int gid = dirs[0].contains("/Android/data/") ? EXT_DATA_RW : dirs[0].contains("/Android/obb/") ? EXT_OBB_RW : MEDIA_RW;
        if (create && new java.io.File(dirs[0]).isDirectory()) {
            int before = owner(dirs[0]);
            if (before != uid && StorageRules.isApp(before) && packages("getPackagesForUid", new Class<?>[] {int.class}, before) == null) {
                StorageRules.deleteTree(Path.of(STORE), Path.of(STORE).relativize(Path.of(dirs[0])));
                Log.i(TAG, "a folder of an uninstalled app removed, uid " + before + ", now " + uid);
            }
        }
        for (String d : dirs) {
            if (create) NullService.dir(d, 0770, uid, gid);
            else if (new java.io.File(d).isDirectory()) NullService.own(d, uid, gid);
        }
    }

    private static String answer(FileDescriptor fd) throws ErrnoException, java.io.InterruptedIOException {
        Os.setsockoptTimeval(fd, OsConstants.SOL_SOCKET, OsConstants.SO_RCVTIMEO, StructTimeval.fromMillis(2000));
        ByteBuffer b = ByteBuffer.allocate(256).order(ByteOrder.LITTLE_ENDIAN);
        int n;
        try {
            n = Os.read(fd, b);
        } catch (ErrnoException e) {
            if (e.errno == OsConstants.EAGAIN) return "nothing within 2 s";
            throw e;
        }
        if (n < 24) return n + " bytes";
        return "error " + b.getInt(4) + ", version " + b.getInt(16) + "." + b.getInt(20);
    }

    private static boolean checking(IBinder callback, FileDescriptor device) throws android.os.RemoteException {
        Parcel d = Parcel.obtain(), r = Parcel.obtain();
        try {
            d.writeInterfaceToken("android.os.IVoldMountCallback");
            d.writeFileDescriptor(device);
            d.writeString(SHARED);
            d.writeString(STORE);
            callback.transact(ON_CHECKING, d, r, 0);
            r.readException();
            return r.readInt() != 0;
        } finally {
            d.recycle();
            r.recycle();
        }
    }

    private void state(int state) {
        tell(ON_STATE, p -> { p.writeInt(state); p.writeInt(user); });
    }

    private interface Args { void write(Parcel p); }

    private void tell(int code, Args args) {
        IBinder to = listener;
        if (to == null) return;
        Parcel d = Parcel.obtain();
        try {
            d.writeInterfaceToken("android.os.IVoldListener");
            d.writeString(id);
            args.write(d);
            to.transact(code, d, null, IBinder.FLAG_ONEWAY);
        } catch (android.os.RemoteException e) {
            Log.w(TAG, id + ": the storage service is gone", e);
        } finally {
            d.recycle();
        }
    }
}
