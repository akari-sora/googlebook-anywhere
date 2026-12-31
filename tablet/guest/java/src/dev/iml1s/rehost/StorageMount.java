package dev.iml1s.rehost;

import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.ParcelFileDescriptor;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructCmsghdr;
import android.system.StructMsghdr;
import android.system.StructPollfd;
import android.system.StructStatVfs;
import android.system.StructTimeval;
import android.util.Log;
import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.attribute.FileTime;
import java.time.Instant;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Files that the media provider opens through its own mount (tune ro.rh.storage_mount=1 beside ro.rh.storage=1, default off): the end of
 * the provider's file service that the kernel would hold, and the socket at which the provider's process asks (rhshim_mount.c).
 *
 * Only the process that gave the first answer of the file service is served, by the kernel's word about it and the time it began. For whom
 * the provider opens stays its own knowledge: it is not asked, not told and not needed. What comes out is what its file service said,
 * as a file without a name, open for reading only. Any trouble ends as without the switch, with "no such file", and no line in the log
 * names a file.
 */
final class StorageMount implements FuseReads.Wire {
    static final boolean ENABLED = "1".equals(EmulatedStorage.property("ro.rh.storage_mount"));
    private static final String TAG = "RhStorage";
    static final String FOLDER = StorageRules.STORE + "/mount";   // tawcroot lets no app reach it: it is no user's folder (owners.h)
    private static final int SCM_CREDENTIALS = 2, FIRST_ANSWER_MS = 2000, REQUEST_MS = 1000, ONE_LOOK_MS = 5000, SEND_MS = 1000, LIST_MS = 3000;
    private static final long ONE_OPENING_NS = 20_000_000_000L;
    private static final int O_TMPFILE = 0x400000 | 0x4000;   // arm64: the kernel's word for it and O_DIRECTORY
    private static final int LINES = 40;   // of one mount in the log: an app may ask as often as it likes

    private static final Map<Integer, StorageMount> mounts = new ConcurrentHashMap<>();   // by user
    private static final StorageAsks places = new StorageAsks(e -> Log.w(TAG, "an opening through the mount: " + e.getClass().getSimpleName()));
    private static LocalSocket bound;   // guarded by the class; it owns the server's socket
    private static long taken;          // guarded by the class: bytes that the copies in the making may still need

    private final int user;
    private final FileDescriptor fd;
    private int process;
    private String began;
    private FuseReads reads;
    private int lines;   // guarded by this
    private final StorageAsks.Picked picked;   // the user's: it was there before this mount and stays after it

    private StorageMount(int user, FileDescriptor fd, StorageAsks.Picked picked) {
        this.user = user;
        this.fd = fd;
        this.picked = picked;
    }

    // ---- the socket to the file service

    @Override public int receive(byte[] b) throws IOException {
        try {
            return Os.read(fd, b, 0, b.length);
        } catch (ErrnoException e) {
            if (e.errno == OsConstants.EAGAIN || e.errno == OsConstants.EINTR) return -1;
            throw new IOException(e.getMessage());
        }
    }

    @Override public void send(byte[] b, int length) throws IOException {
        try {
            int n = Os.write(fd, b, 0, length);
            if (n != length) throw new IOException(n + " of " + length + " bytes");
        } catch (ErrnoException e) {
            throw new IOException(e.getMessage());
        }
    }

    @Override public void wake() {
        try {
            Os.shutdown(fd, OsConstants.SHUT_RDWR);
        } catch (ErrnoException e) {
            Log.w(TAG, "user " + user + ": the file service's socket: " + e.getMessage());
        }
    }

    @Override public void close() {
        EmulatedStorage.close(fd);
    }

    // ---- the mount

    /** Two ends with whole messages. The kernel writes on every answer who sent it, from the first one on. */
    static void ends(FileDescriptor ours, FileDescriptor theirs) throws ErrnoException {
        Os.socketpair(OsConstants.AF_UNIX, OsConstants.SOCK_SEQPACKET, 0, ours, theirs);
        Os.setsockoptInt(ours, OsConstants.SOL_SOCKET, OsConstants.SO_PASSCRED, 1);
        Os.setsockoptTimeval(ours, OsConstants.SOL_SOCKET, OsConstants.SO_SNDTIMEO, StructTimeval.fromMillis(SEND_MS));
    }

    /**
     * Takes the first answer and says who gave it. provider: the media provider's number and the name of its process, by Android's list.
     * Null, and the socket stays the caller's, if this mount cannot read files: then it is as without the switch.
     */
    static StorageMount begin(int user, FileDescriptor ours, int uid, String provider, StorageAsks.Picked picked) throws IOException {
        StorageMount m = new StorageMount(user, ours, picked);
        try {
            Os.setsockoptTimeval(ours, OsConstants.SOL_SOCKET, OsConstants.SO_RCVTIMEO, StructTimeval.fromMillis(FIRST_ANSWER_MS));
            ByteBuffer b = ByteBuffer.allocate(256).order(ByteOrder.LITTLE_ENDIAN);
            StructMsghdr h = new StructMsghdr(null, new ByteBuffer[] {b}, null, 0);
            int n = Os.recvmsg(ours, h, 0);
            if (n < 24) return m.not("the first answer has " + n + " bytes");
            for (StructCmsghdr c : h.msg_control == null ? new StructCmsghdr[0] : h.msg_control)
                if (c.cmsg_level == OsConstants.SOL_SOCKET && c.cmsg_type == SCM_CREDENTIALS && c.cmsg_data.length >= 12)
                    m.process = ByteBuffer.wrap(c.cmsg_data).order(ByteOrder.LITTLE_ENDIAN).getInt(0);
            if (m.process <= 1) return m.not("nobody says who gave the first answer");
            m.began = began(m.process);
            boolean itself = runs(m.process, uid, provider);
            Log.i(TAG, "user " + user + ": first answer: error " + b.getInt(4) + ", version " + b.getInt(16) + "." + b.getInt(20) + ", from process " + m.process
                    + ", the media provider: " + (itself ? "yes" : "no"));
            if (!itself || m.began.isEmpty() || b.getInt(4) != 0) return m.not("the first answer is not the media provider's own yes");
            Os.setsockoptTimeval(ours, OsConstants.SOL_SOCKET, OsConstants.SO_RCVTIMEO, StructTimeval.fromMillis(ONE_LOOK_MS));
        } catch (ErrnoException e) {
            return m.not("no first answer: " + e.getMessage());
        }
        if (!serve()) return m.not("nobody can ask");
        m.reads = new FuseReads(m, uid);
        mounts.put(user, m);
        return m;
    }

    /**
     * Whether this process is that program of that user: by Android's own list, not by what a process says about itself. It is the list
     * that `dumpsys activity lru` prints: the call for programs (getRunningAppProcesses) shows root only those of user 0.
     */
    private static boolean runs(int process, int uid, String name) {
        try (ParcelFileDescriptor.AutoCloseInputStream in = list()) {
            StructPollfd p = new StructPollfd();
            p.fd = in.getFD();
            p.events = (short) OsConstants.POLLIN;
            StringBuilder all = new StringBuilder();
            byte[] b = new byte[8192];
            long until = System.nanoTime() + LIST_MS * 1_000_000L;
            for (long left; all.length() < 1 << 20 && (left = (until - System.nanoTime()) / 1_000_000) > 0 && Os.poll(new StructPollfd[] {p}, (int) left) > 0; ) {
                int n = in.read(b);
                if (n <= 0) break;
                all.append(new String(b, 0, n, StandardCharsets.ISO_8859_1));
            }
            return StorageAsks.listed(all.toString(), process, name, uid);
        } catch (ErrnoException | IOException | android.os.RemoteException | RuntimeException e) {
            Log.w(TAG, "the list of running programs: " + e);
            return false;
        }
    }

    private static ParcelFileDescriptor.AutoCloseInputStream list() throws IOException, android.os.RemoteException {
        android.os.IBinder activity = android.os.ServiceManager.checkService("activity");
        if (activity == null) throw new IOException("nobody has it");
        ParcelFileDescriptor[] ends = ParcelFileDescriptor.createPipe();
        try (ParcelFileDescriptor to = ends[1]) {
            activity.dumpAsync(to.getFileDescriptor(), new String[] {"lru"});
        }
        return new ParcelFileDescriptor.AutoCloseInputStream(ends[0]);
    }

    private StorageMount not(String why) {
        Log.w(TAG, "user " + user + ": no files through the mount: " + why);
        return null;
    }

    /** The volume is gone or comes anew. The socket is closed by the last opening that uses it. */
    void end() {
        mounts.remove(user, this);
        reads.end();
    }

    private static String began(int process) throws IOException {
        return StorageAsks.began(new String(Files.readAllBytes(Path.of("/proc/" + process + "/stat")), StandardCharsets.UTF_8));
    }

    // ---- those who ask

    private static synchronized boolean serve() {
        if (bound != null) return true;
        LocalSocket s = new LocalSocket(LocalSocket.SOCKET_SEQPACKET);
        try {
            NullService.dir(FOLDER, 0711, 0, 0);
            Files.deleteIfExists(Path.of(FOLDER, "socket"));
            Files.write(Path.of(FOLDER, "process"), (Os.getpid() + "\n").getBytes(StandardCharsets.UTF_8));   // the asker compares it with what the kernel says
            s.bind(new LocalSocketAddress(FOLDER + "/socket", LocalSocketAddress.Namespace.FILESYSTEM));
            LocalServerSocket server = new LocalServerSocket(s.getFileDescriptor());
            Thread t = new Thread(() -> listen(server), "RhStorageAsk");
            t.setDaemon(true);
            t.start();
            bound = s;
            return true;
        } catch (ErrnoException | IOException | RuntimeException e) {
            Log.w(TAG, "no socket for the mount: " + e.getClass().getSimpleName() + " " + e.getMessage());
            closed(s);
            return false;
        }
    }

    private static void listen(LocalServerSocket server) {
        while (true) {
            LocalSocket c;
            try {
                c = server.accept();
            } catch (IOException e) {
                Log.w(TAG, "nobody can ask any more: " + e.getMessage());
                synchronized (StorageMount.class) {
                    closed(bound);
                    bound = null;   // the next mount makes a new one
                }
                return;
            }
            try {
                if (!heard(c)) answer(c, OsConstants.ENOENT, null);
            } catch (ErrnoException | IOException | RuntimeException e) {
                answer(c, OsConstants.ENOENT, null);
            }
        }
    }

    /** Who asks is settled before a byte of the request is read. True: somebody answers it. */
    private static boolean heard(LocalSocket c) throws ErrnoException, IOException {
        long until = System.nanoTime() + ONE_OPENING_NS;   // waiting for a place counts
        int asks = c.getPeerCredentials().getPid();
        StorageMount m = null;
        for (StorageMount x : mounts.values()) if (x.process == asks && x.began.equals(began(asks))) m = x;
        if (m == null) return false;
        FileDescriptor s = c.getFileDescriptor();
        Os.setsockoptTimeval(s, OsConstants.SOL_SOCKET, OsConstants.SO_RCVTIMEO, StructTimeval.fromMillis(REQUEST_MS));
        Os.setsockoptTimeval(s, OsConstants.SOL_SOCKET, OsConstants.SO_SNDTIMEO, StructTimeval.fromMillis(SEND_MS));
        byte[] b = new byte[StorageAsks.LONGEST + 1];
        StorageAsks.Ask ask = StorageAsks.ask(b, Os.read(s, b, 0, b.length), m.user);
        if (ask == null || !new File("/proc/" + asks + "/task/" + ask.thread).isDirectory()) return false;
        StorageMount mount = m;
        boolean taken = places.take(ask.picker(), () -> mount.open(c, ask, until));
        if (!taken) mount.say("too many at once", 0, 0);
        return taken;
    }

    private void open(LocalSocket c, StorageAsks.Ask ask, long until) {
        long t0 = System.nanoTime();
        FileDescriptor file = null, forReading = null;
        int error = OsConstants.ENOENT;
        try {
            file = Os.open(FOLDER, OsConstants.O_RDWR | O_TMPFILE | OsConstants.O_EXCL | OsConstants.O_CLOEXEC, 0600);
            FuseReads.Copied n = reads.copy(ask.parts, ask.thread, until, ROOM, into(file));
            time(file, ask.picker() ? picked.first(String.join("/", ask.parts), n) : n);
            forReading = again(file);
            error = 0;
            say("a file", n.bytes, (System.nanoTime() - t0) / 1_000_000);
        } catch (FuseReads.Refused e) {
            if (e.errno != 0) error = e.errno;
            say("no file: " + e.getMessage(), 0, (System.nanoTime() - t0) / 1_000_000);
        } catch (ErrnoException | IOException | RuntimeException e) {
            say("no file: " + (e instanceof ErrnoException ? OsConstants.errnoName(((ErrnoException) e).errno) : e.getClass().getSimpleName()), 0, 0);
        } finally {
            answer(c, forReading == null ? error : 0, forReading);
            if (forReading != null) EmulatedStorage.close(forReading);
            if (file != null) EmulatedStorage.close(file);
        }
    }

    private static OutputStream into(FileDescriptor file) {
        return new OutputStream() {
            @Override public void write(int b) throws IOException {
                write(new byte[] {(byte) b}, 0, 1);
            }

            @Override public void write(byte[] b, int at, int n) throws IOException {
                try {
                    for (int done = 0; done < n; ) done += Os.write(file, b, at + done, n - done);
                } catch (ErrnoException e) {
                    throw new IOException(OsConstants.errnoName(e.errno));
                }
            }
        };
    }

    /** The copy was last changed when the file was: Chrome refuses a file whose time is another one at the next opening. */
    private static void time(FileDescriptor file, FuseReads.Copied n) throws IOException {
        try (ParcelFileDescriptor p = ParcelFileDescriptor.dup(file)) {
            Files.setLastModifiedTime(Path.of("/proc/self/fd/" + p.getFd()), FileTime.from(Instant.ofEpochSecond(n.seconds, n.nanos)));
        }
    }

    /** The same file, open for reading only and at its beginning. It has no name and gets none (O_EXCL). */
    private static FileDescriptor again(FileDescriptor file) throws ErrnoException, IOException {
        try (ParcelFileDescriptor p = ParcelFileDescriptor.dup(file)) {
            return Os.open("/proc/self/fd/" + p.getFd(), OsConstants.O_RDONLY | OsConstants.O_CLOEXEC, 0);
        }
    }

    private static void answer(LocalSocket c, int error, FileDescriptor file) {
        try {
            if (file != null) c.setFileDescriptorsForSend(new FileDescriptor[] {file});
            c.getOutputStream().write(ByteBuffer.allocate(4).order(ByteOrder.LITTLE_ENDIAN).putInt(error).array());
        } catch (IOException e) {
            // whoever asked is gone: there is nobody to tell
        } finally {
            closed(c);
        }
    }

    private static void closed(LocalSocket s) {
        try {
            if (s != null) s.close();
        } catch (IOException e) {
            Log.w(TAG, "close: " + e.getMessage());
        }
    }

    /** User, what, size, time. Never a path or a name. */
    private synchronized void say(String what, long bytes, long ms) {
        if (++lines > LINES) return;
        Log.i(TAG, "user " + user + ", through the mount: " + what + ", " + bytes + " bytes, " + ms + " ms" + (lines == LINES ? "; no more lines about this mount" : ""));
    }

    private static final FuseReads.Room ROOM = new FuseReads.Room() {
        @Override public boolean take(long bytes) {
            synchronized (StorageMount.class) {
                StructStatVfs v;
                try {
                    v = Os.statvfs(StorageRules.STORE);
                } catch (ErrnoException e) {
                    return false;
                }
                if (!StorageAsks.fits(bytes, taken, v.f_bavail * v.f_frsize)) return false;
                taken += bytes;
                return true;
            }
        }

        @Override public void give(long bytes) {
            synchronized (StorageMount.class) {
                taken -= bytes;
            }
        }
    };
}
