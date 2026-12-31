package dev.iml1s.rehost;

import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ServiceManager;

/**
 * Boundary "null" binder services (rehost): daemons that cannot run inside an app sandbox (netd needs iptables,
 * netlink and BPF; others need kernel interfaces we do not have) are replaced by a binder object that answers every
 * transaction with "no exception" and an empty payload, so callers see defaults (0, false, null, empty arrays).
 * Args: name=descriptor[@version][/code,code...] ...  getInterfaceVersion answers version (default 1), getInterfaceHash
 * "notfrozen"; the listed transaction codes return another null binder (methods that return an interface, e.g.
 * IDnsResolver.getUnstableInterface = 17, whose callers refuse a null); code=value answers value as the first int
 * (IAudioPolicyService.listAudioPatches = 56 returns the patch generation: AudioManager.updateAudioPatchCache loops
 * while it is below the port generation, so the stand-in reports the highest generation); code!err answers a
 * service-specific error (IKeystoreService.getKeyEntry = 2 -> KEY_NOT_FOUND 7: a stand-in keeps no keys).
 * This is a stand-in at the boundary, not an implementation: anything that needs real answers will misbehave.
 */
public final class NullService extends Binder {
    private static final int GET_VERSION = 0x00fffffe, GET_HASH = 0x00fffffd;
    private static final int FIRST_CALL_TRANSACTION = 1;
    private static final int CODES = 512;       // so many different codes are counted; whoever asks with others is answered, not counted
    private static final int MEDIA_PLAYER_CREATE = FIRST_CALL_TRANSACTION;
    private static final int AUDIO_LIST_PRODUCT_STRATEGIES = 89;
    private static final int AUDIO_LIST_VOLUME_GROUPS = 93;
    private final String name;
    private final int version;
    private final java.util.Set<Integer> binderCodes = new java.util.HashSet<>();
    private final java.util.Map<Integer, Integer> intCodes = new java.util.HashMap<>();   // code=value: first reply int
    private final java.util.Map<Integer, Integer> errCodes = new java.util.HashMap<>();   // code!err: service-specific error
    private final java.util.concurrent.ConcurrentHashMap<Integer, Integer> calls = new java.util.concurrent.ConcurrentHashMap<>();

    NullService(String name, String descriptor, int version) {
        this.name = name;
        this.version = version;
        attachInterface(null, descriptor);
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
        if (code == INTERFACE_TRANSACTION || code == DUMP_TRANSACTION || code == 0x5f434d44 /* SHELL_COMMAND_TRANSACTION (hidden) */) {
            try { return super.onTransact(code, data, reply, flags); } catch (Exception e) { return false; }
        }
        // trace: log each code's 1st, 10th, 100th... call (hot loops against a stand-in show up as rising counts)
        int n = calls.size() < CODES || calls.containsKey(code) ? calls.merge(code, 1, Integer::sum) : 0;
        if (n == 1 || n == 10 || n == 100 || n == 1000 || n == 10000 || n == 100000)
            android.util.Log.i("RhNull", name + " code " + code + " call " + n + " from uid " + getCallingUid());
        if ("vold".equals(name)) secondLook(code, data, getCallingUid());
        if ("vold".equals(name) && code == VOLD_PREPARE_USER_STORAGE) prepareUserStorage(data);
        if ("vold".equals(name)) EmulatedStorage.onVold(code, data, getCallingUid());
        if ("vold".equals(name) && code == VOLD_DESTROY_USER_STORAGE) destroyUserStorage(data, getCallingUid());
        // IMediaPlayerService is a native (C++) binder interface. Its CREATE reply starts with the returned binder,
        // not Java's writeNoException header (which the native proxy reads as a null binder). The setup wizard uses
        // MediaPlayer.create() synchronously, so the returned stand-in also sends MEDIA_PREPARED when prepareAsync is
        // called; otherwise the native MediaPlayer waits forever even though every method returned status OK.
        if (reply != null && "media.player".equals(name) && code == MEDIA_PLAYER_CREATE) {
            data.enforceInterface("android.media.IMediaPlayerService");
            IBinder client = data.readStrongBinder();
            reply.writeStrongBinder(AlarmTone.player(client, new MediaPlayerStub(client)));
            return true;
        }
        if (reply != null && "media.audio_policy".equals(name) && code == AUDIO_LIST_PRODUCT_STRATEGIES) {
            // Return 1 non-internal AudioProductStrategy covering all legacy stream types 0..10 so
            // AudioSystemAdapter.loadProductStrategies() succeeds AND AudioService.checkVolumeRangeInitialization()
            // finds valid volume groups for streams {4, 2, 3, 0, 10} without retrying every 2s.
            reply.writeNoException();
            reply.writeInt(1); // AudioProductStrategy[] length
            reply.writeInt(1); // non-null element
            int pStrat = reply.dataPosition();
            reply.writeInt(0);
            reply.writeInt(1); // id
            reply.writeInt(0); // zoneId
            reply.writeString("STRATEGY_MEDIA");
            reply.writeInt(11); // AudioAttributesEx[] length (legacy streams 0..10)
            for (int streamType = 0; streamType <= 10; streamType++) {
                reply.writeInt(1); // non-null AudioAttributesEx
                int pEx = reply.dataPosition();
                reply.writeInt(0);
                writeDefaultAudioAttributes(reply);
                reply.writeInt(streamType);
                reply.writeInt(1); // groupId
                patchParcelableSize(reply, pEx);
            }
            patchParcelableSize(reply, pStrat);
            return true;
        }
        if (reply != null && "media.audio_policy".equals(name) && code == AUDIO_LIST_VOLUME_GROUPS) {
            // Return 1 AudioVolumeGroup covering core streams so AudioService.initStreamVolume stops retrying every 2s.
            reply.writeNoException();
            reply.writeInt(1); // AudioVolumeGroup[] length
            reply.writeInt(1); // non-null element
            int pGrp = reply.dataPosition();
            reply.writeInt(0);
            reply.writeInt(1); // groupId
            reply.writeString("GROUP_DEFAULT");
            reply.writeInt(1); // AudioAttributes[] length
            writeDefaultAudioAttributes(reply);
            reply.writeIntArray(new int[]{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10});
            patchParcelableSize(reply, pGrp);
            return true;
        }
        if (reply != null && errCodes.containsKey(code)) {
            // EX_SERVICE_SPECIFIC as Parcel.writeException lays it out: code, message, empty stack-trace header, error
            reply.writeInt(-8); reply.writeString("rehost stand-in"); reply.writeInt(0); reply.writeInt(errCodes.get(code));
            return true;
        }
        if (reply != null) {
            reply.writeNoException();
            if (binderCodes.contains(code)) reply.writeStrongBinder(new NullService(name + "#" + code, name + "#" + code, version));
            else if (intCodes.containsKey(code)) { reply.writeInt(intCodes.get(code)); for (int i = 0; i < 15; i++) reply.writeInt(0); }
            else if (code == GET_VERSION) reply.writeInt(version);
            else if (code == GET_HASH) reply.writeString("notfrozen");
            // zero padding: C++ AIDL proxies fail (and some callers then treat the service as dead and retry in a
            // tight loop) when a scalar out value is missing; zeros read as false/0/empty/null in both languages
            else for (int i = 0; i < 16; i++) reply.writeInt(0);
        }
        return true;
    }

    private static void patchParcelableSize(Parcel p, int startPos) {
        int endPos = p.dataPosition();
        p.setDataPosition(startPos);
        p.writeInt(endPos - startPos);
        p.setDataPosition(endPos);
    }

    private static void writeDefaultAudioAttributes(Parcel reply) {
        reply.writeInt(1); // non-null AudioAttributes
        int pAttr = reply.dataPosition();
        reply.writeInt(0);
        reply.writeInt(2); // contentType = MUSIC
        reply.writeInt(1); // usage = MEDIA
        reply.writeInt(-1); // source = INVALID
        reply.writeInt(0); // flags
        reply.writeStringArray(new String[0]); // tags
        patchParcelableSize(reply, pAttr);
    }

    private static final class MediaPlayerStub extends Binder {
        // Android 17 IMediaPlayer.h: PREPARE_ASYNC is the ninth transaction. IMediaPlayerClient.NOTIFY is first.
        private static final int PREPARE_ASYNC = FIRST_CALL_TRANSACTION + 8;
        private static final int CLIENT_NOTIFY = FIRST_CALL_TRANSACTION;
        private static final int MEDIA_PREPARED = 1;
        private final IBinder client;

        MediaPlayerStub(IBinder client) {
            this.client = client;
            attachInterface(null, "android.media.IMediaPlayer");
        }

        @Override
        protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
            if (code == INTERFACE_TRANSACTION || code == DUMP_TRANSACTION || code == 0x5f434d44) {
                try { return super.onTransact(code, data, reply, flags); } catch (Exception e) { return false; }
            }
            data.enforceInterface("android.media.IMediaPlayer");
            // Native IMediaPlayer replies contain raw status values and no Java exception header. Padding supplies
            // harmless false/zero out-values for isPlaying, duration and the other methods this no-audio stand-in sees.
            if (reply != null) for (int i = 0; i < 16; i++) reply.writeInt(0);
            if (code == PREPARE_ASYNC && client != null) notifyPrepared();
            return true;
        }

        private void notifyPrepared() {
            Parcel event = Parcel.obtain();
            try {
                event.writeInterfaceToken("android.media.IMediaPlayerClient");
                event.writeInt(MEDIA_PREPARED);
                event.writeInt(0);
                event.writeInt(0);
                client.transact(CLIENT_NOTIFY, event, null, IBinder.FLAG_ONEWAY);
            } catch (Exception e) {
                android.util.Log.w("RhNull", "media.player: MEDIA_PREPARED callback failed", e);
            } finally {
                event.recycle();
            }
        }
    }

    // IVold.prepareUserStorage(String uuid, int userId, int flags): vold creates the per-user DE/CE directories that
    // the framework then fills (UserDataPreparer reads their user.serial xattr). The stand-in creates them like
    // vold's FsCrypt prepare_user_storage (no encryption policy: the rehost has no file-based encryption).
    private static final int VOLD_PREPARE_USER_STORAGE = 49, FLAG_DE = 1, FLAG_CE = 2;
    private static void prepareUserStorage(Parcel data) {
        int pos = data.dataPosition();
        try {
            data.enforceInterface("android.os.IVold");
            String uuid = data.readString(); int user = data.readInt(), flags = data.readInt();
            if (uuid != null) return;   // adoptable storage volumes are not supported
            final int system = 1000, misc = 9998, mediaRw = 1023;
            if ((flags & FLAG_DE) != 0) {
                dir("/data/system_de/" + user, 0770, system, system);
                dir("/data/misc_de/" + user, 01771, system, misc);
                dir("/data/vendor_de/" + user, 0771, 0, 0);
                dir("/data/user_de/" + user, 0771, system, system);
                prepareMntUser(user, mediaRw);
            }
            if ((flags & FLAG_CE) != 0) {
                dir("/data/system_ce/" + user, 0770, system, system);
                dir("/data/misc_ce/" + user, 01771, system, misc);
                dir("/data/vendor_ce/" + user, 0771, 0, 0);
                dir("/data/media/" + user, 0770, mediaRw, mediaRw);
                if (user != 0) dir("/data/user/" + user, 0771, system, system);
            }
            dir("/data/misc/profiles/cur/" + user, 0771, system, system);
            android.util.Log.i("RhNull", "vold: prepared user " + user + " storage flags " + flags);
        } catch (Exception e) {
            android.util.Log.w("RhNull", "vold: prepareUserStorage failed", e);
        } finally {
            data.setDataPosition(pos);
        }
    }
    /** The reverse, for a user who is really gone (UserFolders). Which user goes is asked in one place, for the shared files too. */
    private static final int VOLD_DESTROY_USER_STORAGE = 50;
    private static void destroyUserStorage(Parcel data, int callingUid) {
        if (!"1".equals(EmulatedStorage.property("ro.rh.user_folders")) || callingUid != 0 && callingUid != 1000) return;
        int pos = data.dataPosition();
        try {
            data.enforceInterface("android.os.IVold");
            String uuid = data.readString();
            int user = data.readInt();
            if (uuid != null || EmulatedStorage.number("destroyUserStorage") != VOLD_DESTROY_USER_STORAGE) return;
            synchronized (SECOND_LOOK) {
                if (cleanUp(user, EmulatedStorage::leaving, false)) SECOND_LOOK.end(user);
            }
        } catch (Exception e) {
            notDone("vold: destroyUserStorage failed", e);
        } finally {
            data.setDataPosition(pos);
        }
    }
    /** Where the drawing cache of a program lies, by its uid: SlotLauncher, without and with ro.rh.shader_cache=data. */
    private static final java.util.List<UserCaches.Place> CACHES = java.util.List.of(new UserCaches.Place(java.nio.file.Path.of("/"), java.nio.file.Path.of("tmp")),
            new UserCaches.Place(java.nio.file.Path.of("/data"), java.nio.file.Path.of("rh/mesa_cache")));
    /** Line by line: one entry of the log ends after 4 KB, and an error can have more in it. */
    private static void notDone(String what, Exception e) {
        for (String line : (what + StorageRules.told(e)).split("\n")) android.util.Log.w("RhFolders", line);
    }
    /** Returns whether all of it is gone. */
    private static boolean cleanUp(int user, java.util.function.IntPredicate leaving, boolean unlisted) {
        userNotes(user, leaving);
        try {
            int n = UserFolders.remove(java.nio.file.Path.of("/data"), user, leaving, unlisted, () -> UserCaches.remove(CACHES, user, UserCaches::read, UserCaches::owned),
                    done -> android.util.Log.i("RhFolders", "user " + user + ": " + done));
            if (n != 0) android.util.Log.i("RhFolders", "user " + user + (n < 0 ? " stays: folders kept" : ": folders removed, " + n));
            return n >= 0;
        } catch (Exception e) {
            notDone("user " + user + ": the next start goes on", e);
            return false;
        }
    }
    /** SecondLook: it begins when Android throws a user's storage keys away, and it ends when Android makes some, or folders, for his number. */
    private static final int VOLD_CREATE_KEYS = 43, VOLD_DESTROY_KEYS = 44, LOOKS = 12, LOOKS_APART_MS = 10_000;
    private static final SecondLook SECOND_LOOK = new SecondLook();
    private static void secondLook(int code, Parcel data, int callingUid) {
        if (code != VOLD_CREATE_KEYS && code != VOLD_DESTROY_KEYS && code != VOLD_PREPARE_USER_STORAGE) return;
        if (!"1".equals(EmulatedStorage.property("ro.rh.user_folders")) || callingUid != 0 && callingUid != 1000) return;
        int pos = data.dataPosition();
        try {
            data.enforceInterface("android.os.IVold");
            if (code == VOLD_PREPARE_USER_STORAGE) data.readString();       // the volume
            int user = data.readInt();
            if (user <= StorageRules.FIRST_DESKTOP_USER) return;       // never looked at, so they never wait for the lock
            if (code != VOLD_DESTROY_KEYS) SECOND_LOOK.end(user);
            else if (EmulatedStorage.number("createUserStorageKeys") == VOLD_CREATE_KEYS && EmulatedStorage.number("destroyUserStorageKeys") == VOLD_DESTROY_KEYS)
                SECOND_LOOK.start(user, LOOKS, LOOKS_APART_MS, NullService::lookAgain, said -> android.util.Log.w("RhFolders", said));
        } catch (Exception e) {
            notDone("vold: code " + code, e);
        } finally {
            data.setDataPosition(pos);
        }
    }
    /** Not while Android itself is still at the removal. A new user with the number has ended the looks by his first call. */
    private static boolean lookAgain(int user) {
        if (!EmulatedStorage.unknown(user)) return false;
        android.util.Log.i("RhFolders", "user " + user + ": gone, and Android did not ask or something was left: a second look");
        return cleanUp(user, EmulatedStorage::unknown, true);
    }
    /** A failure here does not keep the folders. */
    private static void userNotes(int user, java.util.function.IntPredicate leaving) {
        try {
            String done = UserNotes.remove(java.nio.file.Path.of("/data/rh/log"), java.nio.file.Path.of("/data/data/dev.iml1s.googlebook.rehostboot/files"),
                    user, leaving, note -> EmulatedStorage.owner(note.toString()));
            if (done != null) android.util.Log.i("RhFolders", "user " + user + ": " + done);
        } catch (Exception e) {
            notDone("user " + user + ": crash notes", e);
        }
    }
    private static void prepareMntUser(int user, int mediaRw) throws android.system.ErrnoException {
        mntTree("/mnt/user", 0755, user, 0755, 0);
        mntTree("/mnt/installer", 0755, user, 0755, 0);
        mntTree("/mnt/androidwritable", 0755, user, 0755, 0);
        mntTree("/mnt/pass_through", 0700, user, 0710, mediaRw);
    }
    private static void mntTree(String root, int rootMode, int user, int userMode, int gid) throws android.system.ErrnoException {
        dir(root, rootMode, 0, 0);
        String base = root + "/" + user;
        dir(base, userMode, 0, gid);
        dir(base + "/self", userMode, 0, gid);
        dir(base + "/emulated", userMode, 0, gid);
        dir(base + "/emulated/" + user, userMode, 0, gid);
        try {
            android.system.Os.symlink("/storage/emulated/" + user, base + "/self/primary");
        } catch (android.system.ErrnoException e) {
            if (e.errno != android.system.OsConstants.EEXIST) throw e;
        }
    }
    static void dir(String path, int mode, int uid, int gid) throws android.system.ErrnoException {
        try { android.system.Os.mkdir(path, mode); } catch (android.system.ErrnoException e) { if (e.errno != android.system.OsConstants.EEXIST) throw e; }
        own(path, uid, gid);
        android.system.Os.chmod(path, mode);
    }
    /** Gives a folder to its owner, never what a link in its place leads to. */
    static void own(String path, int uid, int gid) throws android.system.ErrnoException {
        if (!android.system.OsConstants.S_ISDIR(android.system.Os.lstat(path).st_mode))
            throw new android.system.ErrnoException("not a folder: " + path, android.system.OsConstants.ENOTDIR);
        android.system.Os.lchown(path, uid, gid);
    }

    static void registerAll(String[] args) {
        for (String a : args) {
            String codes = "";
            int sl = a.indexOf('/', a.indexOf('=') + 1); if (sl > 0) { codes = a.substring(sl + 1); a = a.substring(0, sl); }   // service names may contain '/
            int eq = a.indexOf('='), at = a.indexOf('@');
            String name = a.substring(0, eq);
            String desc = at > 0 ? a.substring(eq + 1, at) : a.substring(eq + 1);
            int ver = at > 0 ? Integer.parseInt(a.substring(at + 1)) : 1;
            NullService svc = new NullService(name, desc, ver);
            for (String c : codes.split(",")) {
                if (c.isEmpty()) continue;
                int e = c.indexOf('='), x = c.indexOf('!');
                if (x > 0) svc.errCodes.put(Integer.parseInt(c.substring(0, x)), Integer.parseInt(c.substring(x + 1)));
                else if (e > 0) svc.intCodes.put(Integer.parseInt(c.substring(0, e)), Integer.parseInt(c.substring(e + 1)));
                else svc.binderCodes.add(Integer.parseInt(c));
            }
            ServiceManager.addService(name, svc);
            System.err.println("rhnull: " + name + " (" + desc + " v" + ver + ") registered");
            // The process that stands in for Wi-Fi also provides the guest's default network (RhNetAgent), unless
            // ro.rh.netagent=0. The Tab's boundary policy runs these stand-ins as separate services (rhwifi), not
            // as CombinedStandins; start() is idempotent where both apply.
            if ("wifi".equals(name) && RhNetAgent.enabled()) RhNetAgent.start();
        }
    }

    public static void main(String[] args) {
        registerAll(args);
        Binder.joinThreadPool();
    }
}
