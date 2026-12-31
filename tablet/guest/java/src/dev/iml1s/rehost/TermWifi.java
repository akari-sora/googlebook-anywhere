package dev.iml1s.rehost;

import android.app.IActivityManager;
import android.app.IProcessObserver;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.util.Log;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.Iterator;
import java.util.Map;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/**
 * "Download using Wi-Fi only" in Google's Terminal (ro.rh.term_wifi=1).
 *
 * The guest's network says "metered", so that no background download starts by itself (RhNetAgent). Google's installer of the
 * Terminal has that switch on and then waits without end. So while that installer runs, and only when the tablet's own network
 * is not metered, the guest's network says "not metered" too. The installer listens to that word and begins by itself. Afterwards
 * it is "metered" again. For that time the word holds for every program in the guest.
 *
 * The installer runs from the press on "Install": its app then has a service that the user sees, and files/linux/completed is
 * not there yet. On a metered network that service is seen for a few milliseconds only: the installer puts itself to sleep until
 * the network is another one. So the service's going says nothing; the word ends with the installation, with the app's process or by
 * the limits in Rule. The app says whether the tablet's network is metered; it is asked only in that time.
 */
final class TermWifi {
    private static final String TAG = "RhTermWifi", APP = "com.android.virtualization.terminal";

    interface Net { void unmetered(boolean on) throws Exception; }

    /** One user's installation. The word is given only while the download grows: 2 minutes without a new byte end it, and 30 minutes in all. */
    static final class Rule {
        static final long STILL_MS = 120_000, ALL_MS = 1_800_000;
        private long bytes = -1, since, first = -1;
        private boolean free;

        boolean give(boolean installing, boolean tabletUnmetered, long have, long now) {
            if (have != bytes || !free) since = now;
            bytes = have;
            free = installing && tabletUnmetered;
            if (free && first < 0) first = now;
            return free && now - since < STILL_MS && now - first < ALL_MS;
        }
    }

    private static final ScheduledExecutorService worker = Executors.newSingleThreadScheduledExecutor(r -> {
        Thread t = new Thread(r, TAG);
        t.setDaemon(true);
        return t;
    });
    private static final Map<Integer, Integer> running = new HashMap<>();   // pid of the Terminal: its user. Worker thread only, as all below
    private static final Map<Integer, Rule> rules = new HashMap<>();        // by user
    private static Net net;
    private static int registration, looks;
    private static boolean given;
    private static long givenAt;

    static boolean enabled() {
        try {
            return "1".equals(Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, "ro.rh.term_wifi"));
        } catch (ReflectiveOperationException e) {
            return false;
        }
    }

    static void start(Net network) {
        worker.execute(() -> { net = network; watch(); });
    }

    /** Registers with this system_server, and again with the next one when it dies. */
    private static void watch() {
        IBinder activity = ServiceManager.checkService("activity");
        if (activity == null) {
            worker.schedule(TermWifi::watch, 2, TimeUnit.SECONDS);
            return;
        }
        int mine = ++registration;
        running.clear();
        look(++looks);
        try {
            IActivityManager.Stub.asInterface(activity).registerProcessObserver(new IProcessObserver.Stub() {
                public void onProcessStarted(int pid, int uid, int packageUid, String packageName, String processName) {}
                public void onForegroundActivitiesChanged(int pid, int uid, boolean foreground) {}
                public void onForegroundServicesChanged(int pid, int uid, int types) {
                    if (types != 0) worker.execute(() -> began(mine, pid, uid));
                }
                public void onProcessDied(int pid, int uid) {
                    worker.execute(() -> { if (mine == registration && running.remove(pid) != null) look(++looks); });
                }
            });
            activity.linkToDeath(() -> worker.schedule(TermWifi::watch, 1, TimeUnit.SECONDS), 0);
            Log.i(TAG, "watching");
        } catch (RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG, "not registered, the network stays metered", e);
        }
    }

    /** The service is there: a press on "Install", or the installer goes on because the word was given. Only a press begins the limits anew. */
    private static void began(int from, int pid, int uid) {
        int user = uid / 100000;
        if (from != registration || !terminal(user, uid)) return;
        running.put(pid, user);
        if (!given) rules.remove(user);
        look(++looks);
    }

    /** Whose program it is: the owner of the Terminal's own folder. The name in /proc is that of our slot, not the guest's program. */
    private static boolean terminal(int user, int uid) {
        try {
            return EmulatedStorage.owner("/data/user/" + user + "/" + APP) == uid;
        } catch (IOException e) {
            return false;
        }
    }

    /** Looks at the installation, sets the word, and comes again until the installation is complete or the Terminal's process gone, and the word taken back. */
    private static void look(int turn) {
        if (turn != looks) return;      // a newer look has begun
        boolean want = false, any = false;
        running.keySet().removeIf(pid -> !Files.exists(Path.of("/proc/" + pid)));       // its end is seen here too
        try {
            for (Iterator<Integer> all = running.values().iterator(); all.hasNext(); ) {
                int user = all.next();
                Path files = Path.of("/data/user/" + user + "/" + APP + "/files"), linux = files.resolve("linux");
                boolean complete = Files.exists(linux.resolve("completed")), installing = Files.isDirectory(files) && !complete;
                if (complete) all.remove();     // the Terminal's own reset takes the files away again; only the next press is an installation
                any |= installing;
                want |= rules.computeIfAbsent(user, u -> new Rule()).give(installing, installing && tablet(), size(linux), SystemClock.elapsedRealtime());
            }
        } catch (RuntimeException e) {
            want = false;
            Log.w(TAG, "could not look: metered", e);
        }
        if (want != given) {
            try {
                net.unmetered(want);
                long now = SystemClock.elapsedRealtime();
                Log.i(TAG, want ? "the Terminal is being installed and the tablet's own network is not metered: not metered"
                        : "metered again after " + (now - givenAt) / 1000 + " s" + (any ? ", the installation is not complete" : ""));
                given = want;
                givenAt = now;
            } catch (Exception e) {
                Log.w(TAG, "the network's word stays as it is", e);
            }
        }
        if (!running.isEmpty() || given) worker.schedule(() -> look(turn), any || running.isEmpty() ? 2 : 10, TimeUnit.SECONDS);
    }

    private static long size(Path dir) {
        long n = 0;
        try (DirectoryStream<Path> all = Files.newDirectoryStream(dir)) {
            for (Path p : all) n += Files.size(p);
        } catch (IOException e) {
            return 0;
        }
        return n;
    }

    /** Is the tablet's own network there and not metered? The app says it (SlotMain, "NET"); no answer means metered. */
    private static boolean tablet() {
        String pkg = System.getenv("RH_SLOT_PKG");
        try (LocalSocket s = new LocalSocket()) {
            s.connect(new LocalSocketAddress((pkg != null ? pkg : "dev.iml1s.googlebook.rehostboot") + ".slotmgr"));
            s.setSoTimeout(3000);
            s.getOutputStream().write("NET\n".getBytes(StandardCharsets.UTF_8));
            return new String(s.getInputStream().readNBytes(9), StandardCharsets.UTF_8).equals("UNMETERED");
        } catch (IOException e) {
            Log.w(TAG, "the app did not say which network the tablet has", e);
            return false;
        }
    }
}
