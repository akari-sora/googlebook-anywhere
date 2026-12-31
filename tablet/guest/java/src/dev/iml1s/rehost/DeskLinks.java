package dev.iml1s.rehost;

import android.app.ActivityManager.RunningTaskInfo;
import android.app.IActivityTaskManager;
import android.app.TaskInfo;
import android.app.TaskStackListener;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.util.Log;
import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.HashSet;
import java.util.Set;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Brings back a page that was opened from Home and is never drawn (tune ro.rh.desk_links=1, on in the release).
 *
 * Android puts a new window on the desk only while the desk is active. Home makes it inactive, and the window shell
 * (a part of SystemUI) makes it active again when it answers the next start. An app that opens its page as a second task,
 * like Chrome's link dispatcher, can be faster than that answer. The page's task then has no desk and stays invisible.
 *
 * This thread hears of each task that comes to the front. One that still has no desk after the shell has answered is
 * moved by the shell's own command, "dumpsys activity service SystemUIService WMShell desktopmode moveTaskToDesk".
 */
final class DeskLinks {
    private static final String TAG = "RhDeskLinks";
    private static final int DISPLAY = 0, FREEFORM = 5, HOME = 2;
    private static final long SETTLE_MS = 60;

    private static final ScheduledExecutorService worker = Executors.newSingleThreadScheduledExecutor(r -> {
        Thread t = new Thread(r, TAG);
        t.setDaemon(true);
        return t;
    });
    private static final Set<Integer> pending = new HashSet<>();  // guarded by itself
    private static IActivityTaskManager tasks;  // worker thread only

    static boolean enabled() {
        try {
            return "1".equals(Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, "ro.rh.desk_links"));
        } catch (ReflectiveOperationException e) {
            return false;
        }
    }

    static void start() {
        worker.execute(DeskLinks::watch);
    }

    /** Registers with this system_server, and again with the next one when it dies. */
    private static void watch() {
        try {
            IBinder b;
            while ((b = ServiceManager.checkService("activity_task")) == null) SystemClock.sleep(500);
            tasks = IActivityTaskManager.Stub.asInterface(b);
            tasks.registerTaskStackListener(new TaskStackListener() {
                @Override public void onTaskMovedToFront(RunningTaskInfo t) {
                    try {
                        front(t);
                    } catch (ReflectiveOperationException | RuntimeException e) {
                        Log.w(TAG, "task " + t.taskId, e);
                    }
                }
            });
            b.linkToDeath(() -> worker.schedule(DeskLinks::watch, 1, TimeUnit.SECONDS), 0);
            Log.i(TAG, "watching");
        } catch (android.os.RemoteException | RuntimeException e) {
            Log.w(TAG, "not registered, once more in 5 s", e);
            worker.schedule(DeskLinks::watch, 5, TimeUnit.SECONDS);
        }
    }

    private static int number(TaskInfo t, String field) throws ReflectiveOperationException {
        return TaskInfo.class.getField(field).getInt(t);
    }

    private static boolean outside(TaskInfo t) throws ReflectiveOperationException {
        if (number(t, "parentTaskId") != -1 || number(t, "displayId") != DISPLAY || number(t, "topActivityType") == HOME) return false;
        Object config = TaskInfo.class.getField("configuration").get(t);
        Object window = config.getClass().getField("windowConfiguration").get(config);
        return (int) window.getClass().getMethod("getWindowingMode").invoke(window) == FREEFORM;
    }

    private static void front(RunningTaskInfo t) throws ReflectiveOperationException {
        if (!outside(t)) return;  // a first task from Home is outside too, until the shell answers
        int id = t.taskId;
        synchronized (pending) {
            if (!pending.add(id)) return;
        }
        long at = SystemClock.uptimeMillis();
        worker.schedule(() -> check(id, at), SETTLE_MS, TimeUnit.MILLISECONDS);
    }

    private static void check(int id, long at) {
        try {
            String desk = desk();  // waits for a shell that is late: its answer to the start comes before this one
            SystemClock.sleep(SETTLE_MS);
            for (RunningTaskInfo t : tasks.getTasks(50, false, false, DISPLAY)) {
                if (t.taskId != id || !outside(t)) continue;
                if (desk == null) {
                    Log.w(TAG, "task " + id + " has no desk and there is none");
                    return;
                }
                shell("moveTaskToDesk", "" + id, desk);
                Log.i(TAG, "task " + id + " moved to desk " + desk + ", " + (SystemClock.uptimeMillis() - at) + " ms after it came forward");
            }
        } catch (Exception e) {
            Log.w(TAG, "task " + id + " not checked", e);
        } finally {
            synchronized (pending) {
                pending.remove(id);
            }
        }
    }

    /** The active desk, else the last one of the display, else null. */
    private static String desk() throws Exception {
        for (String ask : new String[] {"getActiveDeskId", "getDeskIds"}) {
            Matcher m = Pattern.compile("(?m)^\\s*(\\d+)\\s*$").matcher(shell(ask, "" + DISPLAY));
            String last = null;
            while (m.find()) last = m.group(1);
            if (last != null) return last;
        }
        return null;
    }

    private static String shell(String... command) throws Exception {
        String[] a = new String[4 + command.length];
        System.arraycopy(new String[] {"service", "SystemUIService", "WMShell", "desktopmode"}, 0, a, 0, 4);
        System.arraycopy(command, 0, a, 4, command.length);
        ParcelFileDescriptor[] p = ParcelFileDescriptor.createPipe();
        try (InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(p[0])) {
            try (ParcelFileDescriptor w = p[1]) {
                ServiceManager.checkService("activity").dumpAsync(w.getFileDescriptor(), a);
            }
            ByteArrayOutputStream o = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            for (int n; (n = in.read(buf)) > 0; ) o.write(buf, 0, n);
            return o.toString("UTF-8");
        }
    }
}
