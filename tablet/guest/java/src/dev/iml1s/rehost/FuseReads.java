package dev.iml1s.rehost;

import java.io.IOException;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * One file read through the media provider's own file service (tune ro.rh.storage_mount=1, default off): the few messages the kernel
 * would send for an opening for reading. The service decides who gets what and blanks out the place of a photo, as on a phone.
 * Nothing here knows what is in a file, and nothing here ever opens one by its path.
 *
 * One session is one socket to the service, with whole messages (EmulatedStorage.mount). Several openings share it: every message has a
 * number, one reader takes the answers and gives each to the opening that waits for its number. Protocol 7.13, no abilities offered.
 */
final class FuseReads {
    static final int LOOKUP = 1, FORGET = 2, OPEN = 14, READ = 15, RELEASE = 18;
    static final int MAX_PARTS = 32, MAX_NAME = 255, PIECE = 64 << 10, MAX_LATE = 4, MAX_DUE = 64;
    static final long MAX_BYTES = 2L << 30;
    private static final int IN = 40, OUT = 16, ENTRY = 128, FOLDER = 0040000, FILE = 0100000, KIND = 0170000;
    private static final int PAST_THE_SERVICE = 1 << 7;   // FOPEN_PASSTHROUGH: "read the file yourself"
    private static final long IDLE_NS = 30_000_000_000L;

    /** The socket. */
    interface Wire {
        /** One whole message into b: its length, 0 at the end of the other side, -1 if there was none for a while. */
        int receive(byte[] b) throws IOException;
        /** One whole message, or nothing of it and an exception. */
        void send(byte[] b, int length) throws IOException;
        /** Wakes a receive that waits. The number of the socket stays taken. */
        void wake();
        void close();
    }

    /** What all openings together may put on the disk. */
    interface Room {
        boolean take(long bytes);
        void give(long bytes);
    }

    /** Why there is no file. The number is the service's own error, or 0 if the reason is ours. */
    static final class Refused extends IOException {
        final int errno;
        Refused(String why, int errno) {
            super(why);
            this.errno = errno;
        }
    }

    /** A message that is sent and not answered yet. */
    private static final class Due {
        byte[] answer;    // without its head
        int error;
        boolean done;
        Opening late;     // set when nobody waits for the answer any more: who tidies up after it
        int what;
    }

    private final Wire wire;
    private final int uid;   // who opens, as the kernel would say it: the media provider itself, by Android's own list of packages
    private final Set<String> looking = new HashSet<>();   // paths; guarded by itself
    private final Map<Long, Due> due = new HashMap<>();   // guarded by this, like all below
    private long number = 1;   // the first message, FUSE_INIT, was 1
    private int users = 1;     // the mount; each opening is one more
    private int late;
    private boolean ended, reading, left;   // left: the mount has given it up
    private String why = "";

    FuseReads(Wire wire, int uid) {
        this.wire = wire;
        this.uid = uid;
    }

    /** The parts of a path below the mount, or null if it is none this service is asked for. */
    static String[] parts(String path, int user) {
        String root = "/mnt/user/" + user + "/emulated/";
        if (path == null || !path.startsWith(root)) return null;
        String[] p = path.substring(root.length()).split("/", -1);
        if (p.length < 2 || p.length > MAX_PARTS || !p[0].equals(String.valueOf(user))) return null;
        for (String s : p) {
            int n = s.getBytes(StandardCharsets.UTF_8).length;
            if (n == 0 || n > MAX_NAME || s.equals(".") || s.equals("..") || s.indexOf('\0') >= 0) return null;
        }
        return p;
    }

    /** The mount is gone, or a new one has come. Openings that run stop at their next message; the last one out closes the socket. */
    void end() {
        synchronized (this) {
            if (left) return;
            left = true;
            if (why.isEmpty()) why = "the mount has ended";
            leave();
        }
    }

    /** What ended the session, or "". */
    synchronized String ended() {
        return ended ? why : "";
    }

    private synchronized void enter() throws Refused {
        if (ended || users == 0) throw new Refused("no session: " + why, 0);
        if (late >= MAX_LATE || due.size() >= MAX_DUE) throw new Refused(late + " answers are still missing, " + due.size() + " in all", 0);
        users++;
    }

    /** Guarded by this. A session that has ended for whatever reason takes no new openings and wakes those that wait. */
    private void stop(String because) {
        if (why.isEmpty()) why = because;
        if (ended) return;
        ended = true;
        wire.wake();
        notifyAll();
    }

    private void leave() {
        users--;
        if (!why.isEmpty()) stop(why);
        if (users == 0 && !reading) wire.close();
    }

    /** What was copied: how long it is and when it was last changed. */
    static final class Copied {
        final long bytes, seconds;
        final int nanos;

        Copied(long bytes, long seconds, int nanos) {
            this.bytes = bytes;
            this.seconds = seconds;
            this.nanos = nanos;
        }
    }

    /** Copies one file into to. The thread is the one of the media provider that opens the file; deadline: System.nanoTime(). */
    Copied copy(String[] parts, int thread, long deadline, Room room, OutputStream to) throws IOException {
        enter();
        Opening o = new Opening(thread, deadline);
        try {
            return o.copy(parts, room, to);
        } finally {
            o.finish();
        }
    }

    private final class Opening {
        final int thread;
        final long deadline;
        final List<Long> nodes = new ArrayList<>();
        long handle;
        boolean open, handed;   // handed: the tidying waits for a late answer

        Opening(int thread, long deadline) {
            this.thread = thread;
            this.deadline = deadline;
        }

        Copied copy(String[] parts, Room room, OutputStream to) throws IOException {
            long node = 1, size = 0, seconds = 0;
            int nanos = 0;
            for (int i = 0; i < parts.length; i++) {
                ByteBuffer e = in(lookup(node, parts[i], String.join("/", Arrays.copyOf(parts, i + 1))));
                if (e.capacity() != ENTRY) throw broken("an answer to LOOKUP of " + e.capacity() + " bytes");
                node = e.getLong(0);
                if (node == 0) throw new Refused("no such file", 0);
                nodes.add(node);
                int kind = e.getInt(100) & KIND;
                if (kind != (i < parts.length - 1 ? FOLDER : FILE)) throw new Refused("not a file in folders", 0);
                size = e.getLong(48);
                seconds = e.getLong(72);
                nanos = e.getInt(92);
            }
            if (size < 0 || size > MAX_BYTES) throw new Refused("too large: " + size, 0);
            if (!room.take(size)) throw new Refused("no room for " + size, 0);
            try {
                ByteBuffer h = in(ask(OPEN, node, ByteBuffer.allocate(8)));   // flags 0: reading
                if (h.capacity() != 16) throw broken("an answer to OPEN of " + h.capacity() + " bytes");
                handle = h.getLong(0);
                open = true;
                if ((h.getInt(8) & PAST_THE_SERVICE) != 0) throw new Refused("the file is to be read past the service", 0);
                return new Copied(bytes(node, size, to), seconds, nanos);
            } finally {
                room.give(size);
            }
        }

        /**
         * The file has to be exactly as long as LOOKUP said. For a film that Android converts for the app, LOOKUP names more than there will
         * be, until it is converted: so it may not open the first time.
         */
        private long bytes(long node, long size, OutputStream to) throws IOException {
            long at = 0;
            while (true) {
                int want = (int) Math.min(PIECE, Math.max(1, size - at));   // at the end one byte more: there must be none
                ByteBuffer q = little(40);
                q.putLong(handle).putLong(at).putInt(want);
                byte[] got = ask(READ, node, q);
                if (got.length > want) throw broken("more bytes than asked for");
                if (got.length == 0) {
                    if (at == size) return at;
                    throw new Refused("it ends after " + at + " of " + size, 0);
                }
                at += got.length;
                if (at > size) throw new Refused("longer than " + size, 0);
                to.write(got, 0, got.length);
            }
        }

        /**
         * One look-up of a path at a time: the provider makes the folders and files of its photo picker when they are looked up for the
         * first time. Two at once would get two different times for one file, and of two that make one folder the second gets an error
         * (EFAULT). By the path, not by the folder's number: a folder that was made by this look-up gets another number than the same
         * folder a moment later (its "transforms").
         */
        private byte[] lookup(long node, String part, String path) throws IOException {
            byte[] name = part.getBytes(StandardCharsets.UTF_8);
            synchronized (looking) {
                while (!looking.add(path)) {
                    long ms = (deadline - System.nanoTime()) / 1_000_000;
                    if (ms <= 0) throw new Refused("the time is over", 0);
                    try {
                        looking.wait(ms);
                    } catch (InterruptedException e) {
                        throw new Refused("interrupted", 0);
                    }
                }
            }
            try {
                return ask(LOOKUP, node, ByteBuffer.allocate(name.length + 1).put(name));
            } finally {
                synchronized (looking) {
                    looking.remove(path);
                    looking.notifyAll();
                }
            }
        }

        /** Sends one message and waits for its answer, until the opening's time is over. */
        private byte[] ask(int what, long node, ByteBuffer body) throws IOException {
            Due d = new Due();
            d.what = what;
            synchronized (FuseReads.this) {
                if (ended) throw new Refused(why, 0);
                if (deadline - System.nanoTime() <= 0) throw new Refused("the time is over", 0);
                long n = ++number;
                due.put(n, d);
                try {
                    wire.send(message(what, n, node, thread, body), IN + body.capacity());
                } catch (IOException e) {
                    due.remove(n);
                    throw new Refused("not sent: " + e.getMessage(), 0);
                }
                read();
                while (!d.done) {
                    if (ended) throw new Refused(why, 0);
                    long left = deadline - System.nanoTime();
                    if (left <= 0) {
                        d.late = this;
                        handed = true;
                        late++;
                        throw new Refused("no answer in time", 0);
                    }
                    try {
                        FuseReads.this.wait(left / 1_000_000 + 1);
                    } catch (InterruptedException e) {
                        d.late = this;
                        handed = true;
                        late++;
                        Thread.currentThread().interrupt();
                        throw new Refused("interrupted", 0);
                    }
                }
            }
            if (d.error != 0) throw new Refused("the service says " + d.error, d.error);
            return d.answer;
        }

        /** Nobody waits any more: the service closes the file and then forgets the names, in that order, as the kernel does it. */
        void finish() {
            synchronized (FuseReads.this) {
                if (!handed) tidy();   // else the late answer comes first
            }
        }

        /** Guarded by the session. The opening counts as a user of the session until the service has let go of it. */
        private void tidy() {
            try {
                if (!ended && open) {
                    open = false;
                    long n = ++number;
                    Due d = new Due();
                    d.what = RELEASE;
                    d.late = this;
                    due.put(n, d);
                    wire.send(message(RELEASE, n, nodes.get(nodes.size() - 1), thread, little(24).putLong(handle)), IN + 24);
                    read();
                    return;
                }
                if (!ended) for (int i = nodes.size() - 1; i >= 0; i--) wire.send(message(FORGET, ++number, nodes.get(i), thread, little(8).putLong(1)), IN + 8);
            } catch (IOException e) {
                stop("not tidied up: " + e.getMessage());   // the service would keep what nobody closes
                due.values().removeIf(d -> d.late == this);
            }
            leave();
        }

        /** Guarded by the session. */
        void lateAnswer(Due d) {
            if (d.what != RELEASE) late--;
            if (d.error == 0 && d.what == LOOKUP && d.answer.length == ENTRY && in(d.answer).getLong(0) != 0) nodes.add(in(d.answer).getLong(0));
            if (d.error == 0 && d.what == OPEN && d.answer.length == 16) {
                handle = in(d.answer).getLong(0);
                open = true;
            }
            tidy();
        }

        private Refused broken(String how) {
            synchronized (FuseReads.this) {
                stop(how);
            }
            return new Refused(how, 0);
        }
    }

    /** Guarded by this: the reader runs while an answer is due, and a while after. */
    private void read() {
        if (reading) return;
        reading = true;
        Thread t = new Thread(this::answers, "RhStorageReads");
        t.setDaemon(true);
        t.start();
    }

    private void answers() {
        byte[] b = new byte[OUT + PIECE + 4096];
        long quiet = System.nanoTime();
        String because = "";
        while (true) {
            int n;
            try {
                n = wire.receive(b);
            } catch (IOException e) {
                n = 0;
                because = e.getMessage();
            }
            synchronized (this) {
                if (n > 0) {
                    String wrong = answer(b, n);
                    if (!wrong.isEmpty()) stop(wrong);
                    quiet = System.nanoTime();
                } else if (n == 0) {
                    stop("the service has ended" + (because.isEmpty() ? "" : ": " + because));
                }
                if (ended || due.isEmpty() && System.nanoTime() - quiet > IDLE_NS) {
                    reading = false;
                    if (ended) for (Due d : due.values()) if (d.late != null) users--;   // their answers do not come any more
                    if (ended) due.clear();
                    if (users <= 0) wire.close();
                    return;
                }
            }
        }
    }

    /** Guarded by this. "", or what is wrong with this message. */
    private String answer(byte[] b, int n) {
        ByteBuffer h = in(b);
        if (n < OUT || h.getInt(0) != n) return "an answer of " + n + " bytes that says " + (n < 4 ? "nothing" : h.getInt(0));
        long number = h.getLong(8);
        int error = h.getInt(4);
        if (number == 0) return "";   // a notice of the service: a name it had given out is no longer good. We keep none.
        Due d = due.remove(number);
        if (d == null) return "an answer nobody waits for";
        if (error > 0 || error < -4095 || error != 0 && n != OUT) return "an answer with the error " + error;
        d.error = -error;
        d.answer = Arrays.copyOfRange(b, OUT, n);
        d.done = true;
        if (d.late != null) d.late.lateAnswer(d);
        notifyAll();
        return "";
    }

    private byte[] message(int what, long number, long node, int thread, ByteBuffer body) {
        ByteBuffer m = little(IN + body.capacity());
        m.putInt(m.capacity()).putInt(what).putLong(number).putLong(node).putInt(uid).putInt(uid).putInt(thread).putInt(0);
        m.put(body.array());
        return m.array();
    }

    private static ByteBuffer little(int size) {
        return ByteBuffer.allocate(size).order(ByteOrder.LITTLE_ENDIAN);
    }

    private static ByteBuffer in(byte[] b) {
        return ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN);
    }
}
