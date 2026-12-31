package dev.iml1s.rehost;

import android.app.IActivityManager;
import android.app.IProcessObserver;
import android.app.job.IJobScheduler;
import android.app.job.IUserVisibleJobObserver;
import android.app.job.UserVisibleJobSummary;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.util.Log;
import java.nio.charset.StandardCharsets;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

/**
 * Tells the app when a download runs in the guest (ro.rh.keep=1, default off), so that it can go on behind another app.
 *
 * A download is what Android itself shows to the user as one: a job the user can see (a user-initiated transfer), or a
 * foreground service of type dataSync. The app's slot manager hears "WORK DOWNLOAD 1" with the first and 0 with the last.
 */
final class WorkWatch {
    private static final String TAG = "RhWorkWatch";
    private static final int DATA_SYNC = 1;     // ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC

    private static final ScheduledExecutorService worker = Executors.newSingleThreadScheduledExecutor(r -> {
        Thread t = new Thread(r, TAG);
        t.setDaemon(true);
        return t;
    });
    private static final Set<String> running = new HashSet<>();     // worker thread only, as all below
    private static Boolean told;    // null: nothing yet; a process before this one may have said 1
    private static int registration;

    static boolean enabled() {
        try {
            return "1".equals(Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, "ro.rh.keep"));
        } catch (ReflectiveOperationException e) {
            return false;
        }
    }

    static void start() {
        worker.execute(WorkWatch::watch);
    }

    /** Registers with this system_server, and again with the next one when it dies. */
    private static void watch() {
        IBinder activity = ServiceManager.checkService("activity"), jobs = ServiceManager.checkService("jobscheduler");
        if (activity == null || jobs == null) {
            worker.schedule(WorkWatch::watch, 2, TimeUnit.SECONDS);
            return;
        }
        int mine = ++registration;
        running.clear();
        tell();
        try {
            IActivityManager.Stub.asInterface(activity).registerProcessObserver(new IProcessObserver.Stub() {
                public void onProcessStarted(int pid, int uid, int packageUid, String packageName, String processName) {}
                public void onForegroundActivitiesChanged(int pid, int uid, boolean foreground) {}
                public void onForegroundServicesChanged(int pid, int uid, int types) {
                    set(mine, "service of pid " + pid, (types & DATA_SYNC) != 0);
                }
                public void onProcessDied(int pid, int uid) {
                    set(mine, "service of pid " + pid, false);
                }
            });
            IJobScheduler.Stub.asInterface(jobs).registerUserVisibleJobObserver(new IUserVisibleJobObserver.Stub() {
                public void onUserVisibleJobStateChanged(UserVisibleJobSummary j, boolean on) {
                    set(mine, "job " + j.getCallingUid() + "/" + j.getNamespace() + "/" + j.getJobId(), on);
                }
            });
            activity.linkToDeath(() -> worker.schedule(WorkWatch::watch, 1, TimeUnit.SECONDS), 0);
            Log.i(TAG, "watching");
        } catch (RemoteException | RuntimeException | LinkageError e) {
            Log.w(TAG, "not registered, downloads stop behind another app", e);
        }
    }

    private static void set(int from, String what, boolean on) {
        worker.execute(() -> {
            if (from != registration || !(on ? running.add(what) : running.remove(what))) return;
            Log.i(TAG, what + (on ? " runs" : " ended"));
            tell();
        });
    }

    private static void tell() {
        boolean now = !running.isEmpty();
        if (told != null && now == told) return;
        String pkg = System.getenv("RH_SLOT_PKG");
        try (LocalSocket s = new LocalSocket()) {
            s.connect(new LocalSocketAddress((pkg != null ? pkg : "dev.iml1s.googlebook.rehostboot") + ".slotmgr"));
            s.getOutputStream().write(("WORK DOWNLOAD " + (now ? 1 : 0) + "\n").getBytes(StandardCharsets.UTF_8));
            told = now;
        } catch (java.io.IOException e) {
            Log.w(TAG, "the app did not hear it, once more in 2 s", e);
            worker.schedule(WorkWatch::tell, 2, TimeUnit.SECONDS);
        }
    }
}
