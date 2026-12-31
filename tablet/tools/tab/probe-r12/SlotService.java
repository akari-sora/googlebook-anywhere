package dev.iml1s.googlebook.rehostboot;

import android.app.Application;
import android.app.Service;
import android.content.Intent;
import android.os.Binder;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.util.Log;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;

public class SlotService extends Service {
    private static final String TAG = "R12SlotSvc";
    private final IBinder binder = new Binder();
    private String slotName = "main";

    static {
        System.loadLibrary("probe_r12_jni");
    }

    private static native boolean nativeStartSlot(String pkg, String slot, String nativeDir, String filesDir);
    private static native void nativeExitClean();
    private static native boolean nativeTermLauncher(String tawcroot, String deb, String guestRoot);

    /** A number from files/tune.prop, 0 if the key is missing (the last line of that key wins). */
    static int tuneInt(File filesDir, String key) {
        int v = 0;
        try {
            for (String line : Files.readAllLines(new File(filesDir, "tune.prop").toPath())) {
                if (!line.startsWith(key + "=")) continue;
                try {
                    v = Integer.parseInt(line.substring(key.length() + 1).trim());
                } catch (NumberFormatException e) {
                    v = 0;
                }
            }
        } catch (IOException | RuntimeException ignored) {
        }
        return v;
    }

    static boolean slotExitOn(File filesDir) { return tuneOn(filesDir, "ro.rh.slot_exit"); }

    /** files/tune.prop has KEY=1 (the last line of that key wins, as in the guest's properties). */
    static boolean tuneOn(File filesDir, String key) {
        boolean on = false;
        try {
            for (String line : Files.readAllLines(new File(filesDir, "tune.prop").toPath())) {
                if (line.startsWith(key + "=")) on = line.equals(key + "=1");
            }
        } catch (IOException | RuntimeException ignored) {
        }
        return on;
    }

    /** Android starts the processes of an app that is not debuggable as not dumpable: /proc then hides the slots and the
     *  main process from each other, which no Linux guest expects. Called first in each of them; programs they start with
     *  exec are visible anyway. For tests only, ro.rh.test_not_dumpable=1 does the opposite: a debuggable build then has
     *  the /proc view of one that is not. */
    static void showInProc(File filesDir) {
        try {
            android.system.Os.prctl(4 /* PR_SET_DUMPABLE */, tuneOn(filesDir, "ro.rh.test_not_dumpable") ? 0 : 1, 0, 0, 0);
        } catch (android.system.ErrnoException e) {
            Log.w(TAG, "PR_SET_DUMPABLE", e);
        }
    }

    @Override
    public void onCreate() {
        super.onCreate();
        showInProc(getFilesDir());
        String proc = Application.getProcessName();
        String slot = "main";
        if (proc != null) {
            int idx = proc.indexOf(':');
            if (idx >= 0 && idx + 1 < proc.length()) {
                slot = proc.substring(idx + 1);
            }
        }
        this.slotName = slot;
        boolean ok = nativeStartSlot(getPackageName(), slot,
                getApplicationInfo().nativeLibraryDir, getFilesDir().getPath());
        Log.i(TAG, "onCreate proc=" + proc + " slot=" + slot + " ok=" + ok);
    }

    @Override
    public IBinder onBind(Intent intent) {
        return binder;
    }

    @Override
    public boolean onUnbind(Intent intent) {
        Log.i(TAG, "onUnbind proc=" + Application.getProcessName());
        stopSelf();
        return false;
    }

    @Override
    public void onDestroy() {
        super.onDestroy();
        Log.i(TAG, "onDestroy proc=" + Application.getProcessName() + " slot=" + slotName);
        if (slotName != null && (slotName.startsWith("slot")
                || (slotName.startsWith("sys_") && slotExitOn(getFilesDir())))) {
            new Handler(Looper.getMainLooper()).postDelayed(SlotService::nativeExitClean, 30);
        }
    }

    public static final class SysBroker extends SlotService {}
    public static final class SysInit extends SlotService {}
    public static final class SysSm extends SlotService {}
    public static final class SysLogd extends SlotService {}
    public static final class SysSf extends SlotService {}
    public static final class SysGfx extends SlotService {}
    public static final class SysGpu extends SlotService {}
    public static final class SysKeystore extends SlotService {}
    public static final class SysKeymint extends SlotService {}
    public static final class SysSuspend extends SlotService {}
    public static final class SysInstalld extends SlotService {}
    public static final class SysIdmap2d extends SlotService {}
    public static final class SysArtd extends SlotService {}
    public static final class SysGatekeeper extends SlotService {}
    public static final class SysAconfigSys extends SlotService {}
    public static final class SysAconfigMain extends SlotService {}
    public static final class SysBootanim extends SlotService {}
    public static final class SysHealth extends SlotService {}
    public static final class SysPower extends SlotService {}
    public static final class SysStandins extends SlotService {}
    public static final class SysSs extends SlotService {}

    /** Option C, kill-order insurance (switch files/term-proc, default off; guest_slot_r12.sh binds this slot
     *  instead of starting the launcher itself). Android charges a phantom process to the app process whose
     *  cgroup holds it, and a child inherits the cgroup at fork, so the Terminal's launcher is forked here: the
     *  Debian instance and every Terminal job become phantoms of :sys_term. SlotMain binds :sys_term without
     *  BIND_IMPORTANT, so its oom adj is worse than the guest's. PhantomProcessList trims the worst parent adj
     *  first, so Terminal jobs go before the guest core. The excessive-CPU kill also hits :sys_term (and the
     *  Terminal) rather than the main process that holds the guest.
     *  P3 (tune ro.rh.term_proc=1, default off): the launcher and its device watcher are threads of this process and
     *  the instance's vsock relay too, so the launcher's two processes and the two socat go away. */
    public static final class SysTerm extends SlotService {
        private static java.lang.Process launcher;

        @Override
        public void onCreate() {
            super.onCreate();
            synchronized (SysTerm.class) {
                if (launcher != null && launcher.isAlive()) return;
                String n = getApplicationInfo().nativeLibraryDir;
                java.io.File f = getFilesDir();
                if (tuneOn(f, "ro.rh.term_proc")) {
                    boolean ok = nativeTermLauncher(n + "/libtawcroot.so", new java.io.File(f, "term/deb").getPath(),
                            new java.io.File(f, "guestroot").getPath());
                    Log.i(TAG, "term-proc: Terminal launcher as threads: " + (ok ? "listening" : "FAILED"));
                    return;
                }
                java.io.File out = new java.io.File(f, "slot-out/vmlaunch.out");
                out.getParentFile().mkdirs();
                // The same command, environment and output file as guest_slot_r12.sh's launcher line.
                ProcessBuilder b = new ProcessBuilder(n + "/librhvmlaunch.so", n + "/libtawcroot.so",
                        new java.io.File(f, "term/deb").getPath(), new java.io.File(f, "guestroot").getPath());
                b.environment().put("FILES", f.getPath());
                b.environment().put("NATIVE", n);
                b.environment().put("PKG", getPackageName());
                b.redirectInput(ProcessBuilder.Redirect.from(new java.io.File("/dev/null")));
                b.redirectErrorStream(true);
                b.redirectOutput(out);
                try {
                    launcher = b.start();
                    Log.i(TAG, "term-proc: Terminal launcher " + launcher + " forked by :sys_term pid "
                            + android.os.Process.myPid());
                } catch (java.io.IOException e) {
                    Log.e(TAG, "term-proc: Terminal launcher failed to start", e);
                }
            }
        }
    }

    public static final class Slot00 extends SlotService {}
    public static final class Slot01 extends SlotService {}
    public static final class Slot02 extends SlotService {}
    public static final class Slot03 extends SlotService {}
    public static final class Slot04 extends SlotService {}
    public static final class Slot05 extends SlotService {}
    public static final class Slot06 extends SlotService {}
    public static final class Slot07 extends SlotService {}
    public static final class Slot08 extends SlotService {}
    public static final class Slot09 extends SlotService {}
    public static final class Slot10 extends SlotService {}
    public static final class Slot11 extends SlotService {}
    public static final class Slot12 extends SlotService {}
    public static final class Slot13 extends SlotService {}
    public static final class Slot14 extends SlotService {}
    public static final class Slot15 extends SlotService {}
    public static final class Slot16 extends SlotService {}
    public static final class Slot17 extends SlotService {}
    public static final class Slot18 extends SlotService {}
    public static final class Slot19 extends SlotService {}
    public static final class Slot20 extends SlotService {}
    public static final class Slot21 extends SlotService {}
    public static final class Slot22 extends SlotService {}
    public static final class Slot23 extends SlotService {}
    public static final class Slot24 extends SlotService {}
    public static final class Slot25 extends SlotService {}
    public static final class Slot26 extends SlotService {}
    public static final class Slot27 extends SlotService {}
    public static final class Slot28 extends SlotService {}
    public static final class Slot29 extends SlotService {}
    public static final class Slot30 extends SlotService {}
    public static final class Slot31 extends SlotService {}
    public static final class Slot32 extends SlotService {}
    public static final class Slot33 extends SlotService {}
    public static final class Slot34 extends SlotService {}
    public static final class Slot35 extends SlotService {}
    public static final class Slot36 extends SlotService {}
    public static final class Slot37 extends SlotService {}
    public static final class Slot38 extends SlotService {}
    public static final class Slot39 extends SlotService {}
    public static final class Slot40 extends SlotService {}
    public static final class Slot41 extends SlotService {}
    public static final class Slot42 extends SlotService {}
    public static final class Slot43 extends SlotService {}
    public static final class Slot44 extends SlotService {}
    public static final class Slot45 extends SlotService {}
    public static final class Slot46 extends SlotService {}
    public static final class Slot47 extends SlotService {}
    public static final class Slot48 extends SlotService {}
    public static final class Slot49 extends SlotService {}
    public static final class Slot50 extends SlotService {}
    public static final class Slot51 extends SlotService {}
    public static final class Slot52 extends SlotService {}
    public static final class Slot53 extends SlotService {}
    public static final class Slot54 extends SlotService {}
    public static final class Slot55 extends SlotService {}
    public static final class Slot56 extends SlotService {}
    public static final class Slot57 extends SlotService {}
    public static final class Slot58 extends SlotService {}
    public static final class Slot59 extends SlotService {}

    public static String classNameForSlot(String slot) {
        switch (slot) {
            case "sys_broker": return SysBroker.class.getName();
            case "sys_init": return SysInit.class.getName();
            case "sys_sm": return SysSm.class.getName();
            case "sys_logd": return SysLogd.class.getName();
            case "sys_sf": return SysSf.class.getName();
            case "sys_gfx": return SysGfx.class.getName();
            case "sys_gpu": return SysGpu.class.getName();
            case "sys_keystore": return SysKeystore.class.getName();
            case "sys_keymint": return SysKeymint.class.getName();
            case "sys_suspend": return SysSuspend.class.getName();
            case "sys_installd": return SysInstalld.class.getName();
            case "sys_idmap2d": return SysIdmap2d.class.getName();
            case "sys_artd": return SysArtd.class.getName();
            case "sys_gatekeeper": return SysGatekeeper.class.getName();
            case "sys_aconfig_sys": return SysAconfigSys.class.getName();
            case "sys_aconfig_main": return SysAconfigMain.class.getName();
            case "sys_bootanim": return SysBootanim.class.getName();
            case "sys_health": return SysHealth.class.getName();
            case "sys_power": return SysPower.class.getName();
            case "sys_standins": return SysStandins.class.getName();
            case "sys_ss": return SysSs.class.getName();
            case "sys_term": return SysTerm.class.getName();
            default:
                if (slot != null && slot.startsWith("slot") && slot.length() == 6) {
                    return SlotService.class.getName() + "$Slot" + slot.substring(4);
                }
                return null;
        }
    }
}
