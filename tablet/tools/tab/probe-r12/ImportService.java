package dev.iml1s.googlebook.rehostboot;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.PowerManager;
import android.os.StatFs;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;

/** Runs ImportJob as a foreground service, so it goes on with the screen off. What it is doing is in the statics;
 *  ImportActivity and the notification show them. A stop keeps what was verified, and the next start goes on there. */
public final class ImportService extends Service {
    private static final String LOG = "RhImport", CHANNEL = "import";
    /** Free space asked for at the start: about 9 GB at the peak and a floor. */
    static final long NEED_BYTES = 10L << 30;

    /** The message is already a sentence for the user. */
    private static final class Told extends RuntimeException {
        Told(String text) { super(text); }
    }

    static volatile String line = "";
    static volatile String error;
    static volatile boolean meteredOk;
    static volatile boolean running;
    /** ro.rh.lost_back: this run loads the files that are gone from a guest (ImportJob.back), and whether it has. */
    static volatile boolean back, loaded;
    /** The files can not be loaded into this guest: nobody is asked to try it again. */
    static volatile boolean never;
    /** SlotMain, which would have ended this process with the stopped guest's slot manager in it, is gone: endIfLeft() does it. */
    static volatile boolean endProcess;
    private Thread worker;

    static boolean available(Context c) {
        try (java.io.InputStream in = c.getAssets().open("import/plan.txt")) {
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** Neither the load nor its page is cut off: the last one of the two that ends takes the process with it. */
    static void endIfLeft() {
        if (endProcess && !running && ImportActivity.open == 0) android.os.Process.killProcess(android.os.Process.myPid());
    }

    /** Whether the person is asked to load them again: only with the folders out of the clean-up's reach, or it takes them again. */
    static boolean canLoad(Context c) {
        File files = c.getFilesDir();
        if (never || !SlotService.tuneOn(files, "ro.rh.lost_back") || SlotService.tuneInt(files, "ro.rh.oat_away") <= 0 || !available(c)) return false;
        try {
            return GuestExit.onlyMissing(new String(java.nio.file.Files.readAllBytes(new File(files, "slot-out/sha.result").toPath()),
                    java.nio.charset.StandardCharsets.UTF_8));
        } catch (IOException e) {
            return false;
        }
    }

    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        startForeground(1, note(str("import_starting")), ServiceInfo.FOREGROUND_SERVICE_TYPE_DATA_SYNC);
        if (running) return START_NOT_STICKY;
        running = true;
        error = null;
        back = intent != null && intent.getBooleanExtra("back", false);
        loaded = false;
        Uri file = intent == null ? null : intent.getData();
        worker = new Thread(() -> work(file), "import");
        worker.start();
        return START_NOT_STICKY;
    }

    @Override public void onTimeout(int startId, int type) {
        if (worker != null) worker.interrupt();
        stopSelf();
    }

    @Override public void onDestroy() {
        if (worker != null) worker.interrupt();
        super.onDestroy();
    }

    private void work(Uri picked) {
        Uri uri = picked;
        PowerManager.WakeLock wake = getSystemService(PowerManager.class)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "googlebook:import");
        wake.acquire(2 * 3600 * 1000L);
        ParcelFileDescriptor fd = null;
        FileInputStream in = null;
        try {
            if (back && !canLoad(this)) throw new ImportJob.NotThisGuest("nothing is offered for it");
            checkHost();
            Importer.Source source = null;
            // For tests without the download: a recovery.zip pushed into the app's external folder. Every chunk is
            // still checked against the plan, so it cannot put other bytes in.
            File pushed = new File(getExternalFilesDir(null), "recovery.zip");
            if (uri == null && pushed.isFile()) uri = Uri.fromFile(pushed);
            boolean net = uri == null;
            if (uri != null) {
                fd = getContentResolver().openFileDescriptor(uri, "r");
                if (fd == null) throw new Told(str("import_err_open"));
                in = new FileInputStream(fd.getFileDescriptor());
                source = Importer.file(in.getChannel());
            }
            long[] shown = {0};
            long begun = android.os.SystemClock.elapsedRealtime();
            String[] last = {""};
            ImportJob job = new ImportJob(name -> getAssets().open((name.equals("tune.default") ? "rt/" : "import/") + name), getFilesDir(),
                    back ? ImportJob.BACK : "import", getApplicationInfo().nativeLibraryDir + "/librhfsck.so", (stage, done, total) -> {
                        long now = android.os.SystemClock.elapsedRealtime();
                        if (!stage.equals(last[0])) {
                            last[0] = stage;
                            Log.i(LOG, "stage " + stage + " at " + (now - begun) / 100 / 10.0 + " s");
                        }
                        if (total > 0 && done < total && now - shown[0] < 500) return;
                        shown[0] = now;
                        line = describe(stage, done, total);
                        getSystemService(NotificationManager.class).notify(1, note(line));
                        checkBattery();
                        if (net && stage.equals("download") && !meteredOk
                                && getSystemService(android.net.ConnectivityManager.class).isActiveNetworkMetered()) {
                            throw new Told(str("import_err_metered"));
                        }
                    });
            long t0 = android.os.SystemClock.elapsedRealtime();
            if (back) {
                Log.i(LOG, "files that were gone and are back: " + job.back(source));
                loaded = true;
            } else {
                job.run(source);
                // the runtime files the launcher installs skip the guest's own folders until there is a root
                new File(getFilesDir(), "rt.stamp").delete();
            }
            line = str("import_done");
            Log.i(LOG, "imported in " + (android.os.SystemClock.elapsedRealtime() - t0) / 1000 + " s");
        } catch (InterruptedException e) {
            error = str("import_err_stopped");
        } catch (ImportJob.NotThisGuest e) {
            Log.e(LOG, "nothing is put into this guest", e);
            never = true;
            error = str("files_load_not") + "\n\n" + str("files_missing") + "\n\n" + str("files_again");
        } catch (Importer.Changed e) {
            Log.e(LOG, "import failed", e);
            error = str("import_err_changed", e.getMessage());
        } catch (Importer.WrongBytes e) {
            Log.e(LOG, "import failed", e);
            error = back ? str("files_load_failed") : str("import_err_bytes", e.getMessage());
        } catch (java.net.UnknownHostException | java.net.SocketException | java.net.SocketTimeoutException
                | javax.net.ssl.SSLException e) {
            Log.e(LOG, "import failed", e);
            error = str("import_err_net");
        } catch (Told e) {
            Log.e(LOG, "import failed", e);
            error = e.getMessage();
        } catch (IOException | RuntimeException e) {
            Log.e(LOG, "import failed", e);
            String m = String.valueOf(e.getMessage());
            error = m.contains("ENOSPC") ? str("import_err_full") : back ? str("files_load_failed") : str("import_err_other", m);
        } finally {
            try {
                if (in != null) in.close();
                if (fd != null) fd.close();
            } catch (IOException ignored) {}
            if (wake.isHeld()) wake.release();
            running = false;
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
            endIfLeft();
        }
    }

    private void checkHost() {
        long kept = size(new File(getFilesDir(), back ? ImportJob.BACK : "import"));
        long free = new StatFs(getFilesDir().getPath()).getAvailableBytes();
        if (free + kept < NEED_BYTES) {
            throw new Told(str("import_err_space", free / 1e9, (NEED_BYTES - kept) / 1e9));
        }
        checkBattery();
    }

    /** Below 15% and not charging: stop before the tablet does. */
    private void checkBattery() {
        BatteryManager b = getSystemService(BatteryManager.class);
        int level = b.getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
        if (!b.isCharging() && level > 0 && level < 15) {
            throw new Told(str("import_err_battery", level));
        }
    }

    private static long size(File f) {
        File[] kids = f.listFiles();
        if (kids == null) return f.length();
        long n = 0;
        for (File k : kids) n += java.nio.file.Files.isSymbolicLink(k.toPath()) ? 0 : size(k);
        return n;
    }

    private String describe(String stage, long done, long total) {
        String what = str(stage.equals("download") ? "import_download_now"
                : stage.equals("unpack") ? "import_unpack" : stage.startsWith("files") ? "import_files"
                : stage.equals("modules") ? "import_modules" : stage.equals("check") ? "import_check" : "import_finish");
        return total > 0 ? str("import_progress", what, done / 1e9, total / 1e9) : what;
    }

    private String str(String name, Object... args) { return SlotMain.str(this, name, args); }

    private Notification note(String text) {
        getSystemService(NotificationManager.class).createNotificationChannel(
                new NotificationChannel(CHANNEL, str("import_channel"), NotificationManager.IMPORTANCE_LOW));
        return new Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.stat_sys_download)
                .setContentTitle(str("import_title")).setContentText(text).setOngoing(true).setOnlyAlertOnce(true).build();
    }
}
