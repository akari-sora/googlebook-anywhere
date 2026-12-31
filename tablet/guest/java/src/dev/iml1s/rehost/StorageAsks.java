package dev.iml1s.rehost;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.Arrays;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.function.Consumer;

/**
 * Who may have a file through the media provider's own mount, and when (StorageMount has the sockets). Nothing of Android in here, so
 * test_storage_asks.py runs it as it is.
 *
 * A picture of the photo picker is opened by the provider's file service itself, and for that it may open the photo through the mount
 * once more. So the two kinds have places of their own, for running and for waiting, and the others have as many as the provider has
 * threads for apps: an opening from within always finds one.
 */
final class StorageAsks {
    static final int PICKER = 4, OTHERS = 16, WAITING = 8 /* of each kind */, LONGEST = 4096, PICKED = 500;
    static final long ALL_COPIES = 2L << 30, STAYS_FREE = 1L << 30;

    /** One request: the thread that opens (4 bytes) and the path. */
    static final class Ask {
        final int thread;
        final String[] parts;

        private Ask(int thread, String[] parts) {
            this.thread = thread;
            this.parts = parts;
        }

        boolean picker() {
            return parts.length > 3 && parts[1].equals(".transforms") && parts[2].equals("synthetic") && parts[3].startsWith("picker");
        }
    }

    /** What stands in the first n bytes, or null if it is no request for this user. */
    static Ask ask(byte[] b, int n, int user) {
        if (n < 5 || n > LONGEST) return null;
        int thread = ByteBuffer.wrap(b).order(ByteOrder.LITTLE_ENDIAN).getInt(0);
        String path = new String(b, 4, n - 4, StandardCharsets.UTF_8);
        if (thread <= 1 || !Arrays.equals(path.getBytes(StandardCharsets.UTF_8), Arrays.copyOfRange(b, 4, n))) return null;
        String[] parts = FuseReads.parts(path, user);
        return parts == null ? null : new Ask(thread, parts);
    }

    /** When a process began, from its line in /proc: with the number it says which process is meant. "" if the line is not one. */
    static String began(String stat) {
        String[] f = stat.substring(stat.lastIndexOf(')') + 1).trim().split(" ");   // the name of a program may have blanks and brackets
        return stat.indexOf(')') > 0 && f.length > 19 ? f[19] : "";
    }

    /** Whether Android's list of running programs has this process as this program with this number, in its own way to write it: "4711:com.x.y/u10a233". */
    static boolean listed(String list, int process, String name, int uid) {
        int user = uid / 100_000, app = uid % 100_000 - 10_000;
        return app >= 0 && app < 10_000 && Arrays.asList(list.split("\\s+")).contains(process + ":" + name + "/u" + user + "a" + app);
    }

    /** Whether a copy of this size may begin: free is what the disk has now, taken what the copies in the making may still need. */
    static boolean fits(long bytes, long taken, long free) {
        return bytes >= 0 && bytes <= ALL_COPIES - taken && free - taken - bytes >= STAYS_FREE;
    }

    /**
     * What was said of the photo picker's files the first time, for one user. The provider touches such a file at every look-up, so its
     * time is always another one; the kernel keeps for good what it was told first. Another length is another file.
     */
    static final class Picked {
        private final Map<String, FuseReads.Copied> files = new LinkedHashMap<>() {
            @Override protected boolean removeEldestEntry(Map.Entry<String, FuseReads.Copied> e) {
                return size() > PICKED;
            }
        };

        synchronized FuseReads.Copied first(String path, FuseReads.Copied now) {
            FuseReads.Copied then = files.get(path);
            if (then != null && then.bytes == now.bytes) return then;
            files.put(path, now);
            return now;
        }
    }

    /**
     * The first times by user. They outlive a mount: when the provider ends, Android takes all volumes away (reset) and mounts new ones, and an
     * app may still have a photo from before that it opens again. They go when the user is stopped or removed.
     */
    static final class Times {
        private final Map<Integer, Picked> users = new HashMap<>();

        synchronized Picked of(int user) {
            return users.computeIfAbsent(user, u -> new Picked());
        }

        synchronized void gone(int user) {
            users.remove(user);
        }
    }

    private final Consumer<Throwable> failed;
    private final int[] running = new int[2];
    @SuppressWarnings("unchecked")
    private final ArrayDeque<Runnable>[] waiting = new ArrayDeque[] {new ArrayDeque<Runnable>(), new ArrayDeque<Runnable>()};

    StorageAsks(Consumer<Throwable> failed) {
        this.failed = failed;
    }

    /** Runs it now on a thread of its own, or when one of its kind has ended. False: too many wait already. */
    boolean take(boolean picker, Runnable job) {
        int kind = picker ? 1 : 0;
        synchronized (this) {
            if (running[kind] == (picker ? PICKER : OTHERS)) {
                if (waiting[kind].size() == WAITING) return false;
                waiting[kind].add(job);
                return true;
            }
            running[kind]++;
        }
        Thread t = new Thread(() -> {
            for (Runnable j = job; j != null; j = next(kind)) {
                try {
                    j.run();
                } catch (RuntimeException | Error e) {   // the place is free again in any case
                    failed.accept(e);
                }
            }
        }, "RhStorageOpen");
        t.setDaemon(true);
        try {
            t.start();
        } catch (OutOfMemoryError e) {   // no thread to be had
            synchronized (this) {
                running[kind]--;
            }
            return false;
        }
        return true;
    }

    private synchronized Runnable next(int kind) {
        Runnable j = waiting[kind].poll();
        if (j == null) running[kind]--;
        return j;
    }

    synchronized int running(boolean picker) {
        return running[picker ? 1 : 0];
    }
}
