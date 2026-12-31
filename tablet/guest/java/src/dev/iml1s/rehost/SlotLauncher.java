package dev.iml1s.rehost;

import android.net.LocalServerSocket;
import android.net.LocalSocket;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Guest-side pre-warmed slot entry point.
 * Starts ART + framework classes inside a declared host slot BEFORE touching
 * /dev/binder, waits on its abstract LocalServerSocket for rhzygote-broker's
 * spawn request, switches virtual uid/gid/groups/argv0 via tawcroot, and
 * enters ZygoteInit.zygoteInit(targetSdk, null, null, args, null).
 */
public final class SlotLauncher {
    /* "mark ..." lines: only their time in the log is read. With slot_jni's "entering tawcroot_slot_enter" and this
     * class's "READY" they split a place's warm-up: runtime start, our library, the shared libraries, the rest. */
    static {
        safeLog("mark class");
        System.load("/system/lib64/librhslot_guest.so");
    }

    private static native int nativeSetIdentity(int uid, int gid, int[] gids);
    private static native void nativeSetPrctlName(String name);
    private static native boolean nativePeerIsUs(java.io.FileDescriptor fd);

    private static int[] parseGids(String csv) {
        if (csv == null || csv.isEmpty()) return new int[0];
        String[] parts = csv.split(",");
        List<Integer> list = new ArrayList<>(parts.length);
        for (String p : parts) {
            p = p.trim();
            if (!p.isEmpty()) list.add(Integer.parseInt(p));
        }
        int[] out = new int[list.size()];
        for (int i = 0; i < out.length; i++) out[i] = list.get(i);
        return out;
    }

    private static void safeLog(String msg) {
        System.err.println("rhslotlauncher: " + msg);
        try {
            android.util.Log.i("RhSlotLauncher", msg);
        } catch (Throwable ignored) {}
    }

    private static String sysprop(String key) {
        try {
            Object v = Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, key);
            return v == null ? "" : (String) v;
        } catch (Throwable t) {
            return "";
        }
    }

    /**
     * switch ro.rh.shader_cache=data: the per-uid Mesa (Turnip) shader cache lives under guest
     * /data/rh/mesa_cache/&lt;uid&gt;, which survives reboots. guest_slot_r12.sh wipes the guest /tmp at every start,
     * so the default /tmp/mesa_cache_&lt;uid&gt; made every boot recompile every shader. Created and chowned here, as
     * uid 0, before the identity switch. Returns the directory, or null for the default.
     * Mesa builds for Android (DETECT_OS_ANDROID) keep the disk cache off unless MESA_SHADER_CACHE_DISABLE=false
     * (util/disk_cache_os.c disk_cache_enabled), so setupMesaShaderCache sets that too; before that the cache
     * directory stayed empty and the switch was inert.
     */
    private static String prepareShaderCache(int targetUid, int targetGid) {
        if (!"data".equals(sysprop("ro.rh.shader_cache"))) return null;
        try {
            java.io.File parent = new java.io.File("/data/rh/mesa_cache");
            if (!parent.isDirectory()) {
                parent.mkdirs();
                android.system.Os.chmod(parent.getPath(), 0711);
            }
            java.io.File dir = new java.io.File(parent, Integer.toString(targetUid));
            if (!dir.isDirectory()) {
                dir.mkdirs();
                android.system.Os.chown(dir.getPath(), targetUid, targetGid);
                android.system.Os.chmod(dir.getPath(), 0700);
            }
            return dir.getPath();
        } catch (Throwable t) {
            safeLog("shader cache under /data failed, /tmp is used: " + t);
            return null;
        }
    }

    private static void setupMesaShaderCache(int targetUid, String prepared) {
        try {
            if (prepared != null) {
                android.system.Os.setenv("MESA_SHADER_CACHE_DIR", prepared, true);
                android.system.Os.setenv("MESA_SHADER_CACHE_DISABLE", "false", true);
                return;
            }
            String dir = "/tmp/mesa_cache_" + targetUid;
            java.io.File f = new java.io.File(dir);
            if (!f.isDirectory()) {
                f.mkdirs();
            }
            android.system.Os.setenv("MESA_SHADER_CACHE_DIR", dir, true);
        } catch (Throwable ignored) {}
    }

    private static long[] runFullPrewarm() {
        long tFont0 = System.nanoTime();
        // ro.rh.zb.slot_fonts=0: every app gets its font map in bindApplication, which replaces the one loaded here.
        if (!"0".equals(System.getenv("RH_PREWARM_FONTS"))) try {
            Class<?> ziCls = Class.forName("com.android.internal.os.ZygoteInit");
            Method mPreloadFonts = ziCls.getDeclaredMethod("preloadFonts");
            mPreloadFonts.setAccessible(true);
            mPreloadFonts.invoke(null);
        } catch (Throwable t) {
            try {
                Class<?> tfCls = Class.forName("android.graphics.Typeface");
                Method mLoadMap = tfCls.getDeclaredMethod("loadPreinstalledSystemFontMap");
                mLoadMap.setAccessible(true);
                mLoadMap.invoke(null);
            } catch (Throwable ignored) {}
        }
        try {
            Class.forName("android.graphics.Typeface");
            Class.forName("android.graphics.fonts.SystemFonts");
        } catch (Throwable ignored) {}
        long prewarmFontMs = (System.nanoTime() - tFont0) / 1_000_000L;

        long tCls0 = System.nanoTime();
        try {
            Class<?> acCls = Class.forName("android.os.flagging.AconfigPackage");
            acCls.getMethod("load", String.class).invoke(null, "android.view.flags");
        } catch (Throwable ignored) {}
        ClassLoader bcl = Object.class.getClassLoader();
        String[] noInitClasses = {
            "android.app.ActivityThread",
            "android.app.Instrumentation",
            "android.app.LoadedApk",
            "android.app.ContextImpl",
            "android.app.Application",
            "android.app.ApplicationLoaders",
            "android.app.Activity",
            "android.app.ResourcesManager",
            "android.content.ContentProvider",
            "android.content.ContentResolver",
            "android.os.GraphicsEnvironment",
            "android.view.View",
            "android.view.ViewGroup",
            "android.view.ViewRootImpl",
            "android.view.WindowInsets",
            "android.view.LayoutInflater",
            "android.view.Surface",
            "android.view.SurfaceControl",
            "android.view.Choreographer",
            "android.view.WindowManagerGlobal",
            "android.view.accessibility.AccessibilityManager",
            "android.view.inputmethod.InputMethodManager",
            "android.webkit.WebViewFactory",
            "android.graphics.HardwareRenderer",
            "android.graphics.RenderNode",
            "android.widget.TextView",
            "android.widget.ImageView",
            "android.widget.Button",
            "android.widget.EditText",
            "android.widget.ScrollView",
            "android.widget.FrameLayout",
            "android.widget.LinearLayout",
        };
        for (String cn : noInitClasses) {
            try {
                Class.forName(cn, false, bcl);
            } catch (Throwable ignored) {}
        }
        String[] initClasses = {
            "android.graphics.Canvas",
            "android.graphics.Paint",
            "android.graphics.Path",
            "android.graphics.Matrix",
            "android.graphics.Rect",
            "android.graphics.RectF",
            "android.graphics.Color",
            "android.content.res.ColorStateList",
            "android.content.res.TypedArray",
            "android.util.TypedValue",
            "android.util.DisplayMetrics",
        };
        for (String cn : initClasses) {
            try {
                Class.forName(cn);
            } catch (Throwable ignored) {}
        }
        long prewarmClsMs = (System.nanoTime() - tCls0) / 1_000_000L;

        long tRes0 = System.nanoTime();
        long resOk = 0;
        try {
            String[] idmaps = new java.io.File("/data/resource-cache").list();
            if (idmaps != null && idmaps.length >= 5) {
                android.content.res.Resources.getSystem();
                resOk = 1;
            }
        } catch (Throwable ignored) {}
        long prewarmResMs = (System.nanoTime() - tRes0) / 1_000_000L;
        return new long[] { resOk, prewarmFontMs, prewarmClsMs, prewarmResMs };
    }

    public static void main(String[] args) throws Throwable {
        long tMain0 = System.nanoTime();
        if (args.length < 1) {
            System.err.println("usage: SlotLauncher <abstract-zslot-sock> | --direct <uid> <gid> <niceName> <cls> [args...]");
            System.exit(2);
        }

        Class<?> zygoteInitCls = Class.forName("com.android.internal.os.ZygoteInit");
        safeLog("mark libs begin");
        try {
            Method mPreloadLibs = zygoteInitCls.getDeclaredMethod("preloadSharedLibraries");
            mPreloadLibs.setAccessible(true);
            mPreloadLibs.invoke(null);
        } catch (Throwable t) {
            System.err.println("rhslotlauncher: preloadSharedLibraries warn: " + t);
        }
        safeLog("mark libs end");
        try {
            Method mPreloadText = zygoteInitCls.getDeclaredMethod("preloadTextResources");
            mPreloadText.setAccessible(true);
            mPreloadText.invoke(null);
        } catch (Throwable ignored) {}
        try {
            Class<?> aksCls = Class.forName("android.security.keystore2.AndroidKeyStoreProvider");
            Method mInstall = aksCls.getMethod("install");
            mInstall.invoke(null);
        } catch (Throwable t) {
            System.err.println("rhslotlauncher: AndroidKeyStoreProvider.install warn: " + t);
        }
        Method mNativeZygoteInit = zygoteInitCls.getDeclaredMethod("nativeZygoteInit");
        mNativeZygoteInit.setAccessible(true);

        Class<?> runtimeInitCls = Class.forName("com.android.internal.os.RuntimeInit");
        Method mAppInit = runtimeInitCls.getDeclaredMethod(
                "applicationInit", int.class, long[].class, long[].class, String[].class, ClassLoader.class);
        mAppInit.setAccessible(true);
        try {
            sDispatch = Thread.class.getDeclaredMethod("dispatchUncaughtException", Throwable.class);
            sDispatch.setAccessible(true);
        } catch (Throwable t) {
            System.err.println("rhslotlauncher: no Thread.dispatchUncaughtException, a main thread's crash skips the pre-handler: " + t);
        }

        Method mSetArgV0 = null;
        try {
            mSetArgV0 = android.os.Process.class.getMethod("setArgV0", String.class);
            mSetArgV0.setAccessible(true);
        } catch (Throwable ignored) {}

        if ("--direct".equals(args[0]) && args.length >= 6) {
            int dUid = Integer.parseInt(args[1]);
            int dGid = Integer.parseInt(args[2]);
            int[] dGids = "-".equals(args[3]) ? new int[0] : parseGids(args[3]);
            String dNice = args[4];
            String[] dArgv = new String[args.length - 5];
            System.arraycopy(args, 5, dArgv, 0, dArgv.length);
            try { android.system.Os.umask(0077); } catch (Throwable ignored) {}
            try { android.content.res.Resources.getSystem(); } catch (Throwable ignored) {}
            String dShaders = prepareShaderCache(dUid, dGid);
            nativeSetIdentity(dUid, dGid, dGids);
            setupMesaShaderCache(dUid, dShaders);
            nativeSetPrctlName(dNice);
            if (mSetArgV0 != null) {
                try { mSetArgV0.invoke(null, dNice); } catch (Throwable ignored) {}
            }
            System.err.println("rhslotlauncher: direct uid=" + dUid + " nice=" + dNice + " cls=" + dArgv[0]);
            ClassLoader cl = null;
            if (dArgv.length > 0 && "com.android.server.SystemServer".equals(dArgv[0])) {
                try { Class.forName("android.media.SoundPool"); } catch (Throwable ignored) {}
                Method mSsCl = zygoteInitCls.getDeclaredMethod("getOrCreateSystemServerClassLoader");
                mSsCl.setAccessible(true);
                cl = (ClassLoader) mSsCl.invoke(null);
                if (cl != null) {
                    Thread.currentThread().setContextClassLoader(cl);
                }
                try {
                    Method mPrefetch = zygoteInitCls.getDeclaredMethod("prefetchStandaloneSystemServerJars");
                    mPrefetch.setAccessible(true);
                    mPrefetch.invoke(null);
                } catch (NoSuchMethodException ignored) {}
            }
            mNativeZygoteInit.invoke(null);
            Runnable r = (Runnable) mAppInit.invoke(null, 36, null, null, dArgv, cl);
            if (r != null) runGuestMain(r);
            return;
        }
        String sockName = args[0];

        boolean fullPrewarm = "1".equals(System.getenv("RH_PREWARM_FULL"));
        boolean resPrewarmed = false;
        long prewarmFontMs = 0, prewarmClsMs = 0, prewarmResMs = 0;
        if (fullPrewarm) {
            long[] pw = runFullPrewarm();
            resPrewarmed = (pw[0] == 1);
            prewarmFontMs = pw[1];
            prewarmClsMs = pw[2];
            prewarmResMs = pw[3];
        }
        long prewarmTotalMs = (System.nanoTime() - tMain0) / 1_000_000L;

        int uid = 0, gid = 0, targetSdk = 36;
        int[] gids = new int[0];
        String niceName = "slot";
        List<String> appArgs = new ArrayList<>();

        try (LocalServerSocket server = new LocalServerSocket(sockName)) {
            safeLog("READY sock=" + sockName
                    + " full=" + (fullPrewarm ? 1 : 0)
                    + " res_prewarmed=" + (resPrewarmed ? 1 : 0)
                    + " prewarm_res_ms=" + prewarmResMs
                    + " prewarm_font_ms=" + prewarmFontMs
                    + " prewarm_cls_ms=" + prewarmClsMs
                    + " prewarm_total_ms=" + prewarmTotalMs);
            for (;;) {
                try (LocalSocket client = server.accept()) {
                    if (!nativePeerIsUs(client.getFileDescriptor())) continue;  // the name is abstract: allow only the spawn broker (uid 0)
                    BufferedReader br = new BufferedReader(
                            new InputStreamReader(client.getInputStream(), StandardCharsets.UTF_8));
                    String first = br.readLine();
                    if (first == null) continue;
                    if ("PING".equals(first)) {
                        client.getOutputStream().write(("PONG " + (resPrewarmed ? "1" : "0") + "\n")
                                .getBytes(StandardCharsets.UTF_8));
                        client.getOutputStream().flush();
                        continue;
                    }
                    if ("WARMRES".equals(first)) {
                        if (!resPrewarmed) {
                            long[] pw = runFullPrewarm();
                            resPrewarmed = (pw[0] == 1);
                            if (!resPrewarmed) {
                                try {
                                    android.content.res.Resources.getSystem();
                                    resPrewarmed = true;
                                } catch (Throwable ignored) {}
                            }
                        }
                        client.getOutputStream().write("OK\n".getBytes(StandardCharsets.UTF_8));
                        client.getOutputStream().flush();
                        continue;
                    }
                    long tSpawn0 = System.nanoTime();
                    String line = first;
                    do {
                        if ("END".equals(line)) break;
                        int sp = line.indexOf(' ');
                        if (sp > 0) {
                            String k = line.substring(0, sp);
                            String v = line.substring(sp + 1);
                            switch (k) {
                                case "UID": uid = Integer.parseInt(v); break;
                                case "GID": gid = Integer.parseInt(v); break;
                                case "GIDS": gids = parseGids(v); break;
                                case "NICENAME": niceName = v; break;
                                case "TARGETSDK": targetSdk = Integer.parseInt(v); break;
                                case "ARG": appArgs.add(v); break;
                                default: break;
                            }
                        }
                    } while ((line = br.readLine()) != null);
                    long tSpawnRes0 = System.nanoTime();
                    if (!resPrewarmed) {
                        try {
                            android.content.res.Resources.getSystem();
                        } catch (Throwable ignored) {}
                    }
                    long spawnResMs = (System.nanoTime() - tSpawnRes0) / 1_000_000L;
                    long tSetId0 = System.nanoTime();
                    String shaders = prepareShaderCache(uid, gid);
                    int rc = nativeSetIdentity(uid, gid, gids);
                    if (rc != 0) {
                        client.getOutputStream().write(("ERR setid=" + rc + "\n").getBytes(StandardCharsets.UTF_8));
                        System.exit(3);
                    }
                    setupMesaShaderCache(uid, shaders);
                    nativeSetPrctlName(niceName);
                    if (mSetArgV0 != null) {
                        try { mSetArgV0.invoke(null, niceName); } catch (Throwable ignored) {}
                    }
                    long setidMs = (System.nanoTime() - tSetId0) / 1_000_000L;
                    client.getOutputStream().write("GO\n".getBytes(StandardCharsets.UTF_8));
                    client.getOutputStream().flush();
                    // Wait for broker OK after binder_register_all(spid, uid, ctx) completes,
                    // while keeping Resources.getSystem()/idmap2 running as uid 0 before GO.
                    long tGoWait0 = System.nanoTime();
                    try { br.readLine(); } catch (Throwable ignored) {}
                    long goWaitMs = (System.nanoTime() - tGoWait0) / 1_000_000L;
                    long spawnTotalMs = (System.nanoTime() - tSpawn0) / 1_000_000L;
                    safeLog("enter nice=" + niceName
                            + " uid=" + uid
                            + " res_prewarmed=" + (resPrewarmed ? 1 : 0)
                            + " spawn_res_ms=" + spawnResMs
                            + " setid_ms=" + setidMs
                            + " go_wait_ms=" + goWaitMs
                            + " spawn_total_ms=" + spawnTotalMs);
                    break;
                }
            }
        }

        String[] argv = appArgs.toArray(new String[0]);
        if ("com.android.systemui".equals(niceName) && "1".equals(sysprop("ro.rh.frame_step"))) FrameStep.install();
        safeLog("nativeZygoteInit nice=" + niceName + " cls=" + (argv.length > 0 ? argv[0] : ""));
        mNativeZygoteInit.invoke(null);
        Runnable r = (Runnable) mAppInit.invoke(null, targetSdk, null, null, argv, null);
        if (r != null) runGuestMain(r);
    }

    private static Method sDispatch;  // Thread.dispatchUncaughtException, looked up in main; null: not there

    /**
     * The guest program's main thread. What it throws goes to Android's crash report from inside main: when main
     * returns, app_process first stops this thread's binder (AppRuntime::onStarted) and only then hands an exception on,
     * so the report could not leave the process ("Couldn't report crash", Bad file descriptor). It goes the way a thread
     * takes it (dispatchUncaughtException): Android's pre-handler writes FATAL EXCEPTION first, also for a program whose
     * own handler does not pass the crash on.
     */
    private static void runGuestMain(Runnable r) {
        try {
            r.run();
        } catch (Throwable t) {
            Thread thread = Thread.currentThread();
            try {
                if (sDispatch != null) {
                    sDispatch.invoke(thread, t);  // no second way after a failed one: a crash would be reported twice
                } else {
                    thread.getUncaughtExceptionHandler().uncaughtException(thread, t);
                }
            } catch (ReflectiveOperationException e) {
                safeLog("crash not handed on: " + e);
            } finally {
                System.exit(10);  // Android's handler ends the process itself; this is for one that returns
            }
        }
    }
}
