package dev.iml1s.googlebook.rehostboot;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.os.IBinder;
import android.util.Log;

/** The foreground service of ro.rh.keep=1, in the app's main process: Android's own way to say that the user started
 *  something that should go on behind another app. SlotMain starts it and ends it (KeepPolicy). It must never throw: an
 *  exception in this process ends the guest. */
public final class KeepService extends Service {
    private static final String LOG = "R12Sf", CHANNEL = "keep", WORK = "work";
    private static final int ID = 1;

    /** Starts it, or changes the text of its notification. False: Android refused, the app is frozen as without it. */
    static boolean show(Context c, int work) {
        try {
            return c.startService(new Intent(c, KeepService.class).putExtra(WORK, work)) != null;
        } catch (RuntimeException e) {
            Log.w(LOG, "keep: refused: " + e);
            return false;
        }
    }

    static void end(Context c) {
        try {
            c.stopService(new Intent(c, KeepService.class));
        } catch (RuntimeException e) {
            Log.w(LOG, "keep: " + e);
        }
    }

    @Override public IBinder onBind(Intent i) { return null; }

    @Override
    public int onStartCommand(Intent i, int flags, int startId) {
        try {
            getSystemService(NotificationManager.class).createNotificationChannel(new NotificationChannel(CHANNEL,
                    "Running behind another app", NotificationManager.IMPORTANCE_LOW));   // no sound, no pop-up
            Notification.Builder b = new Notification.Builder(this, CHANNEL).setSmallIcon(android.R.drawable.stat_notify_sync_noanim)
                    .setContentTitle("Googlebook keeps running").setContentText(KeepPolicy.words(i.getIntExtra(WORK, 0)))
                    .setOngoing(true).setOnlyAlertOnce(true).setShowWhen(false);
            Intent open = getPackageManager().getLaunchIntentForPackage(getPackageName());
            if (open != null) b.setContentIntent(PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE));
            startForeground(ID, b.build(), ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE);
        } catch (RuntimeException e) {
            Log.w(LOG, "keep: not in the foreground: " + e);
            stopSelf();
        }
        return START_NOT_STICKY;    // a new process without the guest has nothing to keep
    }
}
