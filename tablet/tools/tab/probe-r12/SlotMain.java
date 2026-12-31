package dev.iml1s.googlebook.rehostboot;

import android.app.Activity;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.ServiceConnection;
import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Process;
import android.util.Log;
import android.util.Size;
import android.view.Display;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.TimeUnit;

public final class SlotMain extends Activity {
    private static final String LOG = "R12Sf";
    private boolean presentReady;
    // vis_px (round --vis-px): the round creates files/launch-marker right before Chrome's am start; the
    // presenter's magenta marker (the hw_keys display timer's) then puts the launch time into a host screen recording.
    // Only CREATE events of that one name do anything: with no marker file there is no effect.
    private android.os.FileObserver launchMarkerObs;
    private boolean guestStarted;
    // ro.rh.bg_rest=1 (default off): the guest sleeps while this activity is stopped (RestPolicy, MotionInjector).
    private static final int BG_REST_SLEEP = 1;
    private final RestPolicy rest = new RestPolicy();
    private final android.os.Handler restHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable restDue = () -> { rest.due(); restSend(); };
    private final Runnable restRetry = this::restSend;
    // ro.rh.sound=1: the guest's sound is held while this activity is stopped (its players pause and go on by
    // themselves), because nothing outside the app could stop it. ro.rh.keep=1 lets it play on: its notification can.
    private static boolean soundLoaded;
    private final RestPolicy hold = new RestPolicy();
    private final Runnable holdRetry = this::holdSend;
    // ro.rh.net_renew=1: the guest hears when Android has cut this app's network behind another app, and when it is back or another one (NetPolicy).
    // One for the process, as the guest is: a new activity must know that "gone" was said, or the guest stays without a network.
    private static final NetPolicy net = new NetPolicy();
    private final Runnable netRetry = this::netSend;
    private android.net.ConnectivityManager.NetworkCallback netWord;
    // ro.rh.slot_exit=1: the guest can be stopped as a whole and started again (RESTART_GUEST from its init).
    private final GuestRestartLimiter guestRestarts = new GuestRestartLimiter(3, 10 * 60 * 1000);
    private Runnable guestRun;
    private volatile long guestStartedWall;  // when the running guest script was started (wall clock)
    private volatile boolean wayBackTried;  // a renewed set that hung was taken back once by this process
    private volatile boolean guestStopping;  // no new slot bindings while set
    private boolean guestDown;               // stopped for good: Activity destroyed or restart limit reached
    private int guestGen;                    // the run whose end counts; an older script's exit is our own doing
    private static LastEnd run;              // this process's note for the start after it

    // K-mirror (rehost-term, guest switch ro.rh.term_hwkbd=2, default off): the guest hardware keyboard
    // (/dev/input/event9: tawcroot rhkbd + the presenter's kbd server) is attached exactly while the host has a
    // physical alphabetic keyboard (Book Cover, USB, Bluetooth), hot-plugged both ways from the host InputManager
    // list + listener (the guest EventHub watches /dev/input). Acts only once the slot script has written
    // files/hwkbd-ready = mirror (after boot_completed and hide_error_dialogs); in every other mode it does nothing.
    private static KbdMirror kbdMirror;

    private static GuestBattery battery;     // ro.rh.battery: the guest shows this device's battery

    /** Before the guest starts. Android answers the registration with its last battery message, so the first thing the guest
     *  reads is the real level; while the app is frozen the messages wait, and the guest is frozen with it. */
    private static void tellBattery(Context app, File files) {
        if (battery != null) return;
        battery = new GuestBattery(files);
        try {
            boolean on = SlotService.tuneOn(files, "ro.rh.battery");
            battery.begin(on);
            if (!on) return;
            android.content.BroadcastReceiver r = new android.content.BroadcastReceiver() {
                @Override public void onReceive(Context c, Intent i) {
                    try {
                        String said = battery.put(i.getIntExtra("level", -1), i.getIntExtra("scale", 100),
                                i.getIntExtra("status", 1), i.getIntExtra("plugged", 0));
                        if (said != null) Log.i(LOG, "battery for the guest: " + said.trim());
                    } catch (java.io.IOException | RuntimeException e) {
                        Log.w(LOG, "battery for the guest: " + e);      // it keeps what it has
                    }
                }
            };
            Intent now = app.registerReceiver(r, new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED),
                    Context.RECEIVER_NOT_EXPORTED);
            if (now != null) r.onReceive(app, now);
        } catch (java.io.IOException | RuntimeException e) {
            Log.w(LOG, "battery for the guest: " + e);
        }
    }

    // Pass-through guest IME bridge (rehost-term, guest switch ro.rh.ime=rh, default off). The guest's RhIme has no
    // UI and hands every key straight back to the app; it connects to @dev.iml1s.googlebook.rehostboot.ime. When a
    // guest editor wants a keyboard ('S') the host view becomes a text editor and the HOST soft keyboard comes up;
    // whatever the host IME commits or composes (on-screen keys, CJK, voice) is sent to the guest editor; 'H' drops
    // it. With no guest IME connected nothing changes (the view never claims to be an editor).
    private ImeBridge imeBridge;

    private static final class ImeBridge {
        private final android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());
        private final SurfaceView view;
        private final android.view.inputmethod.InputMethodManager imm;
        private volatile java.io.OutputStream out;
        volatile boolean wantEditor;

        ImeBridge(SurfaceView view) {
            this.view = view;
            imm = view.getContext().getSystemService(android.view.inputmethod.InputMethodManager.class);
            Thread t = new Thread(this::serve, "RhImeBridge");
            t.setDaemon(true);
            t.start();
        }

        private void serve() {
            try (LocalServerSocket server = new LocalServerSocket("dev.iml1s.googlebook.rehostboot.ime")) {
                for (;;) {
                    LocalSocket socket = server.accept();
                    if (socket.getPeerCredentials().getUid() != Process.myUid()) { socket.close(); continue; }
                    Log.i(LOG, "ime bridge: guest IME connected");
                    out = socket.getOutputStream();
                    main.post(() -> { view.setFocusable(true); view.setFocusableInTouchMode(true); });
                    java.io.InputStream in = socket.getInputStream();
                    for (int op; (op = in.read()) >= 0; ) {
                        final int o = op;
                        main.post(() -> guestRequest(o == 'S'));
                    }
                    out = null;
                    main.post(() -> guestRequest(false));
                    socket.close();
                    Log.i(LOG, "ime bridge: guest IME gone");
                }
            } catch (java.io.IOException e) {
                Log.w(LOG, "ime bridge stopped: " + e);
            }
        }

        private void guestRequest(boolean want) {
            if (want == wantEditor) {
                if (want) showHostKeyboard();
                return;
            }
            wantEditor = want;
            if (want) {
                view.requestFocus();
                imm.restartInput(view);
                showHostKeyboard();
            } else {
                android.view.WindowInsetsController c = view.getWindowInsetsController();
                if (c != null) c.hide(WindowInsets.Type.ime());
                imm.hideSoftInputFromWindow(view.getWindowToken(), 0);
                imm.restartInput(view);
            }
            Log.i(LOG, "ime bridge: guest " + (want ? "wants" : "dropped") + " a keyboard");
        }

        // After restartInput the view becomes the served view asynchronously; a bare showSoftInput right away was
        // dropped now and then (AVD). The insets controller waits for the IME target; posted to run after the restart.
        private void showHostKeyboard() {
            view.post(() -> {
                android.view.WindowInsetsController c = view.getWindowInsetsController();
                if (c != null) c.show(WindowInsets.Type.ime());
                boolean r = imm.showSoftInput(view, 0);
                // Evidence (t20 RH: request seen, host keyboard never up on the Tab): what the host IMM answered.
                android.content.res.Configuration hc = view.getResources().getConfiguration();
                Log.i(LOG, "ime bridge: show host keyboard (host keyboard=" + hc.keyboard + " hidden="
                        + hc.hardKeyboardHidden + ", 1=nokeys 2=qwerty / 1=no 2=yes) controller=" + (c != null)
                        + " showSoftInput=" + r
                        + " focused=" + view.isFocused() + " windowFocus=" + view.hasWindowFocus()
                        + " editor=" + view.onCheckIsTextEditor() + " active=" + imm.isActive(view));
                view.postDelayed(() -> {
                    WindowInsets in = view.getRootWindowInsets();
                    Log.i(LOG, "ime bridge: host ime visible after 600 ms: "
                            + (in != null && in.isVisible(WindowInsets.Type.ime())));
                }, 600);
            });
        }

        synchronized boolean send(int op, byte[] payload) {
            java.io.OutputStream o = out;
            if (o == null) return false;
            try {
                byte[] rec = new byte[5 + payload.length];
                rec[0] = (byte) op;
                rec[1] = (byte) (payload.length >>> 24); rec[2] = (byte) (payload.length >>> 16);
                rec[3] = (byte) (payload.length >>> 8); rec[4] = (byte) payload.length;
                System.arraycopy(payload, 0, rec, 5, payload.length);
                o.write(rec);
                o.flush();
                return true;
            } catch (java.io.IOException e) {
                out = null;
                return false;
            }
        }

        /** A key event from the host IME, ordered after the text before it ('K': u32 action, keycode, meta). */
        boolean sendKey(int a, int k, int m) {
            byte[] p = {(byte) (a >>> 24), (byte) (a >>> 16), (byte) (a >>> 8), (byte) a,
                    (byte) (k >>> 24), (byte) (k >>> 16), (byte) (k >>> 8), (byte) k,
                    (byte) (m >>> 24), (byte) (m >>> 16), (byte) (m >>> 8), (byte) m};
            return send('K', p);
        }

        boolean send(int op, CharSequence text) {
            return send(op, String.valueOf(text).getBytes(StandardCharsets.UTF_8));
        }

        android.view.inputmethod.InputConnection connection(android.view.View v, android.view.inputmethod.EditorInfo info) {
            if (!wantEditor || out == null) return null;
            // No suggestions: Latin host keyboards commit each character at once (no composing region in front of a
            // terminal); CJK host IMEs still compose and commit through the same calls.
            info.inputType = android.text.InputType.TYPE_CLASS_TEXT | android.text.InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS;
            info.imeOptions = android.view.inputmethod.EditorInfo.IME_FLAG_NO_FULLSCREEN
                    | android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI
                    | android.view.inputmethod.EditorInfo.IME_ACTION_NONE;
            // Composition stays on the host (the host IME's own candidate strip shows it); the guest gets only final
            // text, and the host IME's key events go through the same ordered channel ('K'), so Enter can never
            // overtake the text before it. AVD: forwarding composing text into the Terminal's xterm doubled letters.
            final StringBuilder composing = new StringBuilder();
            return new android.view.inputmethod.BaseInputConnection(v, false) {
                @Override public boolean commitText(CharSequence text, int newCursorPosition) {
                    composing.setLength(0);
                    return send('C', text);
                }
                @Override public boolean setComposingText(CharSequence text, int newCursorPosition) {
                    composing.setLength(0);
                    composing.append(text);
                    return true;
                }
                @Override public boolean finishComposingText() {
                    if (composing.length() == 0) return true;
                    String t = composing.toString();
                    composing.setLength(0);
                    return send('C', t);
                }
                @Override public boolean sendKeyEvent(android.view.KeyEvent e) {
                    finishComposingText();
                    return sendKey(e.getAction(), e.getKeyCode(), e.getMetaState());
                }
                @Override public CharSequence getTextBeforeCursor(int n, int flags) { return composing; }
                @Override public CharSequence getTextAfterCursor(int n, int flags) { return ""; }
                @Override public boolean deleteSurroundingText(int before, int after) {
                    byte[] p = {(byte) (before >>> 24), (byte) (before >>> 16), (byte) (before >>> 8), (byte) before,
                            (byte) (after >>> 24), (byte) (after >>> 16), (byte) (after >>> 8), (byte) after};
                    return send('D', p);
                }
            };
        }
    }

    private static final class KbdMirror implements android.hardware.input.InputManager.InputDeviceListener {
        private final android.hardware.input.InputManager im;
        private final File ready;
        private final File node;
        private final android.os.FileObserver watch;
        private int last = -1;

        KbdMirror(Context context, File files) {
            ctx = context;
            im = context.getSystemService(android.hardware.input.InputManager.class);
            // standins-one: the guest's own setup service writes it (gb-diet.sh setup), so it lies in the guest's /data.
            File dir = SlotService.tuneOn(files, "ro.rh.standins_one") ? new File(files, "guestroot/data/rh/setup") : files;
            if (dir != files) dir.mkdirs();
            ready = new File(dir, "hwkbd-ready");
            node = new File(files, "guestroot/dev/input/event9");
            android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());
            im.registerInputDeviceListener(this, main);
            watch = new android.os.FileObserver(dir, android.os.FileObserver.CREATE | android.os.FileObserver.CLOSE_WRITE
                    | android.os.FileObserver.DELETE | android.os.FileObserver.MOVED_TO) {
                @Override public void onEvent(int event, String path) {
                    if ("hwkbd-ready".equals(path)) main.post(KbdMirror.this::apply);
                }
            };
            watch.startWatching();
            main.post(this::apply);
        }

        private boolean mirrorOn() {
            try {
                return ready.exists() && "mirror".equals(new String(java.nio.file.Files.readAllBytes(ready.toPath()),
                        StandardCharsets.UTF_8).trim());
            } catch (java.io.IOException e) {
                return false;
            }
        }

        private String hostKeyboard() {
            for (int id : im.getInputDeviceIds()) {
                android.view.InputDevice d = im.getInputDevice(id);
                if (d != null && !d.isVirtual() && d.isEnabled()
                        && d.getKeyboardType() == android.view.InputDevice.KEYBOARD_TYPE_ALPHABETIC) {
                    return d.getName() + " (id " + id + (d.isExternal() ? ", external)" : ", internal)");
                }
            }
            return null;
        }

        private final Context ctx;

        // The host's own verdict (what its IME policy uses): a keyboard in the configuration and not hidden. A Book
        // Cover folded back reports hardKeyboardHidden=YES while its device stays in the list (t9-t25: the Tab's
        // host configuration is qwerty/v/v in every session, i.e. a keyboard attached and open).
        private boolean hostKeyboardUsable() {
            android.content.res.Configuration c = ctx.getResources().getConfiguration();
            return c.keyboard == android.content.res.Configuration.KEYBOARD_QWERTY
                    && c.hardKeyboardHidden != android.content.res.Configuration.HARDKEYBOARDHIDDEN_YES;
        }

        void apply() {
            if (!mirrorOn()) { last = -1; return; }
            String keyboard = hostKeyboard();
            if (keyboard != null && !hostKeyboardUsable()) keyboard = null;  // present but folded away / hidden
            int want = keyboard != null ? 1 : 0;
            if (want == last) return;
            last = want;
            boolean ok;
            if (want == 1) {
                try { ok = node.exists() || node.createNewFile(); } catch (java.io.IOException e) { ok = false; }
            } else {
                ok = !node.exists() || node.delete();
            }
            Log.i(LOG, "hwkbd mirror: host keyboard " + (keyboard != null ? keyboard : "none") + " -> guest keyboard "
                    + (want == 1 ? "attached" : "detached") + (ok ? "" : " (FAILED)"));
        }

        @Override public void onInputDeviceAdded(int id) { apply(); }
        @Override public void onInputDeviceRemoved(int id) { apply(); }
        @Override public void onInputDeviceChanged(int id) { apply(); }
    }
    private boolean managerStarted;
    private volatile Size surfaceSize;
    private final ConcurrentHashMap<String, ServiceConnection> boundConns = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<String, CompletableFuture<Boolean>> bindFutures = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<Integer, String> pidToSlot = new ConcurrentHashMap<>();
    private final ConcurrentHashMap<String, Integer> slotToPid = new ConcurrentHashMap<>();
    /** (ro.rh.sched_hostgroup=1): app slots the guest classed background, held by a second binding
     *  without foreground scheduling (the host then puts the process in its background cgroup); the primary
     *  BIND_IMPORTANT binding is dropped while it is held and restored when the guest classes it foreground again. */
    private final ConcurrentHashMap<String, ServiceConnection> bgConns = new ConcurrentHashMap<>();
    private static final int BG_FLAGS = Context.BIND_AUTO_CREATE | Context.BIND_IMPORTANT | Context.BIND_NOT_FOREGROUND;

    static {
        System.loadLibrary("r12present");
    }

    private static native boolean startPresenter();
    private static native void presentSurface(Object surface, int width, int height);
    private static native boolean presentRest(int what);
    private static final int HOLD = 2;  // to presentRest: not the sleep of the guest but its sound
    private static final int NET = 4;   // its network
    private static native void soundHold(boolean on);
    private static native boolean presentKey(long eventTimeMs, long downTimeMs, int action, int keyCode,
            int repeat, int metaState, int scanCode, int flags);
    private static native boolean presentMouse(long timeMs, int action, int buttons, int button, int meta,
            float x, float y, float v, float h);
    private static native void presentEnterMarker(boolean on);
    private static native boolean presentMotion(long timeMs, int action, int source, int pointerId,
            int buttons, float x, float y, float pressure);

    @Override
    public void onCreate(Bundle state) {
        super.onCreate(state);
        ImportService.endProcess = false;      // this activity ends the process again
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        getWindow().setDecorFitsSystemWindows(false);
        SurfaceView view = new SurfaceView(this) {
            // A text editor only while the guest's pass-through IME (ro.rh.ime=rh) asked for a keyboard: then the
            // HOST soft keyboard / IME types into the guest editor (ImeBridge). Otherwise unchanged (not an editor).
            @Override public boolean onCheckIsTextEditor() { return imeBridge != null && imeBridge.wantEditor; }
            // While the host soft keyboard serves the guest, hardware keys (Book Cover, harness `input text`) skip the
            // host IME and go to the guest as before; only the host keyboard's own text uses the bridge. AVD: the host
            // Gboard turned harness keys into doubled text ("unanaamee").
            @Override public boolean dispatchKeyEventPreIme(android.view.KeyEvent e) {
                if (imeBridge != null && imeBridge.wantEditor && !e.isSystem()) return SlotMain.this.dispatchKeyEvent(e);
                return super.dispatchKeyEventPreIme(e);
            }
            @Override public android.view.inputmethod.InputConnection onCreateInputConnection(
                    android.view.inputmethod.EditorInfo out) {
                return imeBridge != null ? imeBridge.connection(this, out) : null;
            }
        };
        view.setOnApplyWindowInsetsListener((v, insets) -> {
            Log.i(LOG, "host bars status=" + insets.isVisible(WindowInsets.Type.statusBars())
                    + " navigation=" + insets.isVisible(WindowInsets.Type.navigationBars()));
            return insets;
        });
        view.getHolder().addCallback(new SurfaceHolder.Callback() {
            @Override public void surfaceCreated(SurfaceHolder holder) {}

            @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
                presentSurface(holder.getSurface(), w, h);
                surfaceSize = new Size(w, h);
                Log.i(LOG, "host surface changed " + w + "x" + h);
            }

            @Override public void surfaceDestroyed(SurfaceHolder holder) {
                surfaceSize = null;
                presentSurface(null, 0, 0);
            }
        });
        setContentView(view);
        imeBridge = new ImeBridge(view);
        // Sender must hold DUMP (adb shell does, ordinary apps do not).
        registerReceiver(new android.content.BroadcastReceiver() {
            @Override public void onReceive(Context c, Intent i) { if (!maybeTouchSelfTest(i)) imeTest(i); }
        }, new android.content.IntentFilter("dev.iml1s.googlebook.rehostboot.IME_TEST"), "android.permission.DUMP",
                null, Context.RECEIVER_EXPORTED);
        lastEnd();
        installRuntime();
        startSlotManager();
        action(getIntent());
    }

    /** Says in one line how the run before ended (LastEnd). On a thread of its own: the start does not wait for it. */
    private void lastEnd() {
        if (run != null) {      // the window is made again in the same process
            note("front");
            return;
        }
        LastEnd now = run = new LastEnd(Process.myPid(), 0, 0, System.currentTimeMillis());
        new Thread(() -> {
            try {
                File f = new File(getFilesDir(), "last-run");
                LastEnd old;
                synchronized (now) {
                    old = LastEnd.read(f);
                    now.boots = android.provider.Settings.Global.getInt(getContentResolver(), android.provider.Settings.Global.BOOT_COUNT, 0);
                    now.update = getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime;
                    if (old != null) now.before = old.before;
                    now.write(f);      // from here on note() writes too: not before the old note was read
                }
                if (old == null) {
                    Log.i(LOG, "last-end: no note of a run before");
                    return;
                }
                java.util.List<LastEnd.Kept> kept = new java.util.ArrayList<>();
                for (android.app.ApplicationExitInfo e : getSystemService(android.app.ActivityManager.class)
                        .getHistoricalProcessExitReasons(getPackageName(), 0, 0)) {
                    String d = e.getDescription();
                    kept.add(new LastEnd.Kept(e.getPid(), e.getReason(), e.getTimestamp(), d != null && d.contains("remove task")));
                }
                synchronized (now) {
                    Log.i(LOG, old.line(kept, now) + " memory_told=" + android.app.ActivityManager.isLowMemoryKillReportSupported());
                    now.write(f);
                }
            } catch (java.io.IOException | RuntimeException | android.content.pm.PackageManager.NameNotFoundException e) {
                Log.w(LOG, "last-end: not known: " + e);
            }
        }, "LastEnd").start();
    }

    private void note(String state) {
        LastEnd r = run;
        if (r == null || r.state.equals(state)) return;      // nearly always so at a start, which must not wait for the thread above
        synchronized (r) {
            try {
                if (r.is(state, System.currentTimeMillis()) && r.update != 0) r.write(new File(getFilesDir(), "last-run"));
            } catch (java.io.IOException e) {
                Log.w(LOG, "last-end: no note: " + e);
            }
        }
    }

    /** Untethered: the files a boot needs (guest.sh, policy, stand-in rc files, rhapexd.jar, rh-power, the guest
     *  manifest, ...) ship in the APK as assets/rt/ and are installed into files/ when rt/MANIFEST differs from
     *  files/rt.stamp, so the launcher icon alone boots the guest. */
    private void installRuntime() {
        File files = getFilesDir();
        try {
            String manifest = readAsset("rt/MANIFEST");
            File stamp = new File(files, "rt.stamp");
            if (stamp.exists() && manifest.equals(new String(java.nio.file.Files.readAllBytes(stamp.toPath()),
                    StandardCharsets.UTF_8))) {
                return;
            }
            long t0 = android.os.SystemClock.elapsedRealtime();
            int n = 0;
            for (String line : manifest.split("\n")) {
                int sp = line.indexOf("  ");
                if (sp < 0) continue;
                String name = line.substring(sp + 2).trim();
                File dest = "uidump.jar".equals(name)
                        ? new File(files, "guestroot/data/local/tmp/uidump.jar") : new File(files, name);
                if ("uidump.jar".equals(name) && !new File(files, "guestroot").isDirectory()) continue;
                dest.getParentFile().mkdirs();
                File tmp = new File(dest.getPath() + ".rt-tmp");
                try (java.io.InputStream in = getAssets().open("rt/" + name);
                     java.io.OutputStream o = new java.io.FileOutputStream(tmp)) {
                    byte[] buf = new byte[1 << 16];
                    for (int r; (r = in.read(buf)) > 0; ) o.write(buf, 0, r);
                }
                if (name.endsWith(".sh") || "rh-power".equals(name) || "rh-health".equals(name)) tmp.setExecutable(true, false);
                tmp.setReadable(true, false);
                if (!tmp.renameTo(dest)) throw new java.io.IOException("rename " + tmp);
                n++;
            }
            java.nio.file.Files.write(stamp.toPath(), manifest.getBytes(StandardCharsets.UTF_8));
            Log.i(LOG, "runtime installed from the APK: " + n + " files in "
                    + (android.os.SystemClock.elapsedRealtime() - t0) + " ms");
        } catch (java.io.IOException e) {
            Log.e(LOG, "runtime install from the APK failed (files/ kept as they are)", e);
        }
    }

    /** The table the binder broker decides by (ImagePolicy). Without a good one the guest does not start: the broker would
     *  refuse everything, or allow what it should not. */
    private boolean policyReady() {
        try {
            Log.i(LOG, "broker table: " + ImagePolicy.ensure(getFilesDir(), () -> readAsset("rt/sha-guest.txt"),
                    readAsset("rt/own-policy.cil"), readAsset("rt/own-policy.table")));
            return true;
        } catch (java.io.IOException e) {
            Log.e(LOG, "broker table: none, the guest does not start", e);
            new android.app.AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle("The desktop cannot start").setMessage(e.getMessage()).setCancelable(false)
                    .setNegativeButton("Close", (d, w) -> finishAndRemoveTask()).show();
            return false;
        }
    }

    /** Pairs of KeyMint programs tried with each other's keys, both ways (two sha256 each). None yet, so a renewal
     *  that would change KeyMint is refused. */
    private static final String[][] KEYMINT_PAIRS = {};

    private OverlayRenew overlayRenewal() {
        return new OverlayRenew(name -> getAssets().open("import/" + name), getFilesDir(), KEYMINT_PAIRS);
    }

    /** Before the guest starts, with `left` processes of an old one (ro.rh.overlay_renew=1, off). False: our files in
     *  the guest are half replaced and could not be completed, so it must not start. */
    private boolean renewOverlay(int left) {
        File cutOff = new File(getFilesDir(), "overlay/apply"), reached = desktopReached();
        // The switch only decides whether a new renewal starts: an open apply, the end of a trial and a way back that
        // is due are carried out without it.
        boolean on = SlotService.tuneOn(getFilesDir(), "ro.rh.overlay_renew");
        String why = "";
        boolean read = false;
        try {
            OverlayRenew renew = overlayRenewal();
            if (reached.isFile()) renew.desktopReached();  // only files/overlay: fine beside old processes
            read = true;
            if (cutOff.isFile() || on || renew.wayBackDue()) {
                if (left != 0) throw new java.io.IOException("processes of the desktop are still running (" + left + ")");
                Log.i(LOG, "overlay renewal: " + renew.beforeStart(on));
            }
        } catch (java.io.IOException | RuntimeException e) {
            Log.e(LOG, "overlay renewal: " + e.getMessage(), e);
            why = String.valueOf(e.getMessage());
        }
        if (read) reached.delete();  // this start has not reached it yet
        if (!cutOff.isFile()) return true;
        Log.e(LOG, "overlay renewal: cut off and not completed, the guest does not start");
        String details = why;
        runOnUiThread(() -> {
            if (isFinishing() || isDestroyed()) return;
            new android.app.AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("The desktop was not started")
                .setMessage("The app was updated, and changing the desktop's files to match it could not be finished. "
                        + "Your files and settings in the desktop have not been touched.\n\n"
                        + "Free some storage space on this tablet, restart the tablet, and open the app again. "
                        + "It will then finish the change.\n\nDetails: " + details)
                .setCancelable(false).setNegativeButton("Close", (dialog, w) -> finishAndRemoveTask()).show();
        });
        return false;
    }

    private boolean onTrial() { return new File(getFilesDir(), "overlay/trial").isFile(); }

    /** Why the slot process of a vanished service ended. Android's record can come a little late: up to 2 s. */
    private boolean slotProcessFailed(String service, String slot) {
        File dropbox = new File(getFilesDir(), "guestroot/data/system/dropbox");
        String process = getPackageName() + ":" + slot;
        android.app.ActivityManager am = getSystemService(android.app.ActivityManager.class);
        boolean systemServer = "rh_system_server".equals(service);
        android.app.ApplicationExitInfo last = null;
        for (int i = 0; i < 20; i++) {
            if (systemServer && GuestExit.systemServerRecorded(dropbox, guestStartedWall)) {
                Log.w(LOG, service + ": the guest recorded that it crashed or hung");
                return true;
            }
            for (android.app.ApplicationExitInfo e : am.getHistoricalProcessExitReasons(getPackageName(), 0, 32)) {
                if (!process.equals(e.getProcessName()) || e.getTimestamp() < guestStartedWall) continue;
                last = e;  // the newest comes first
                break;
            }
            if (last != null && !GuestExit.unsettled(last.getReason(), last.getStatus())) break;
            android.os.SystemClock.sleep(100);
        }
        if (last == null) {
            Log.i(LOG, service + ": Android has no record of :" + slot + " ending");
            return false;
        }
        boolean reported = android.app.ActivityManager.isLowMemoryKillReportSupported();
        Log.i(LOG, service + ": :" + slot + " ended, reason " + last.getReason() + " status " + last.getStatus()
                + ", low memory kills reported " + reported);
        return GuestExit.slotFailed(last.getReason(), last.getStatus())
                || GuestExit.killedItself(last.getReason(), last.getStatus(), systemServer, reported);
    }

    private File desktopReached() { return new File(getFilesDir(), "guestroot/data/rh/desktop-reached"); }

    /** The guest ended, or hung, before its desktop: two such starts of a renewed set take it back. */
    private void noteStartFailed() {
        if (desktopReached().isFile() || !new File(getFilesDir(), "overlay/trial").isFile()) return;
        try {
            overlayRenewal().startFailed();
        } catch (java.io.IOException e) {
            Log.e(LOG, "overlay renewal: the failed start is not recorded", e);
        }
    }

    /** The app was updated and brings other files of ours than the guest was made with: only said in the log for now. */
    private void noteOverlay() {
        try {
            String app = readAsset("import/overlay.list");
            File f = new File(getFilesDir(), "guestroot/overlay.list");
            if (!f.isFile()) {
                Log.w(LOG, "overlay: the guest has no list of our files, so it was not made by this app's import");
                return;
            }
            java.util.List<String> d = ImportJob.overlayDiff(app,
                    new String(java.nio.file.Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8));
            if (d.isEmpty()) Log.i(LOG, "overlay: the guest has this app's files");
            else Log.w(LOG, "overlay: " + d.size() + " files are not this app's, first: " + d.get(0) + "; kept as they are");
        } catch (java.io.IOException e) {
            // an app without the importer has no list
        }
    }

    /** The switches that together keep the app under Android's limit of 32 child processes. One line in the log when one of
     *  them is off: with all four off and the limit on, Android ended the guest's init 4 s after a boot. */
    private void warnChildLimit() {
        StringBuilder off = new StringBuilder();
        for (String key : new String[] {"ro.rh.slot_exit", "ro.rh.standins_one", "ro.rh.slot_daemons", "ro.rh.term_proc"})
            if (!SlotService.tuneOn(getFilesDir(), key)) off.append(' ').append(key);
        if (off.length() > 0) Log.w(LOG, "child process limit: off in files/tune.prop:" + off + "; Android's limit can end the guest");
    }

    /** Android's global setting for its limit on child processes, as it stands now. It is set only by a computer (adb), and it wins over
     *  what the developer options write, which guest.sh reads itself. "none" = not set; an answer that did not come = "unread". */
    private String childLimitSetting() {
        try {
            String v = android.provider.Settings.Global.getString(getContentResolver(), "settings_enable_monitor_phantom_procs");
            return v == null || v.isEmpty() ? "none" : v;
        } catch (RuntimeException e) {
            Log.w(LOG, "child process limit: the global setting cannot be read: " + e);
            return "unread";
        }
    }

    /** The app's own list of switches for this start (TuneSeed.java). */
    private void seedTuneDefault() {
        String def;
        try { def = readAsset("rt/tune.default"); } catch (java.io.IOException e) { def = ""; }
        for (String line : TuneSeed.seed(getFilesDir(), def)) Log.i(LOG, line);
    }

    private String readAsset(String name) throws java.io.IOException {
        try (java.io.InputStream in = getAssets().open(name)) {
            return new String(in.readAllBytes(), StandardCharsets.UTF_8);
        }
    }

    /** The manifest lists every config change (build_r12.py), so dark mode, locale, font scale or density never
     *  recreate this activity: a relaunch drops every slot binding made with the activity context, the host then
     *  unbinds and destroys every slot service, and the whole guest dies (AVD: a uiMode toggle killed all slots).
     *  If the activity is destroyed anyway, slots stopped by the guest freezer (ro.rh.freezer=1) run again first,
     *  so the host's unbind/destroy calls into them cannot time out into a background ANR. */
    @Override
    public void onConfigurationChanged(android.content.res.Configuration c) {
        super.onConfigurationChanged(c);
        if (kbdMirror != null) kbdMirror.apply();  // a Book Cover folded / unfolded (hardKeyboardHidden)
    }

    @Override
    protected void onStop() {
        super.onStop();
        if (isChangingConfigurations()) return;
        note("away");
        if (soundLoaded && !SlotService.tuneOn(getFilesDir(), "ro.rh.keep")) {
            soundHold(true);
            hold.stopped();
            hold.due();
            holdSend();
        }
        if (bgRest() != BG_REST_SLEEP) return;
        rest.stopped();
        restHandler.removeCallbacks(restDue);
        restHandler.postDelayed(restDue, RestPolicy.DELAY_MS);
    }

    @Override
    protected void onStart() {
        super.onStart();
        note("front");
        restHandler.removeCallbacks(restDue);
        rest.started();
        restSend();  // nothing to send unless the guest was put to sleep
        if (soundLoaded) soundHold(false);
        hold.started();
        holdSend();
    }

    private void holdSend() {
        restHandler.removeCallbacks(holdRetry);
        int what = hold.next();
        if (what == RestPolicy.NOTHING) return;
        if (presentRest(what | HOLD)) hold.taken(what);
        else restHandler.postDelayed(holdRetry, RestPolicy.RETRY_MS);
    }

    private void netWatch() {
        netWord = new android.net.ConnectivityManager.NetworkCallback() {
            @Override
            public void onBlockedStatusChanged(android.net.Network network, boolean blocked) {
                net.word(network, blocked);
                netSend();
            }
        };
        getSystemService(android.net.ConnectivityManager.class).registerDefaultNetworkCallback(netWord, restHandler);
    }

    private void netSend() {
        restHandler.removeCallbacks(netRetry);
        int what = net.next();
        if (what == NetPolicy.NOTHING) return;
        if (presentRest(what | NET)) {
            net.taken(what);
            Log.i(LOG, "net-renew: " + (what == NetPolicy.GONE ? "gone" : "new") + " sent");
        } else {
            restHandler.postDelayed(netRetry, RestPolicy.RETRY_MS);
        }
    }

    // ro.rh.keep=1: behind another app the guest goes on while something the user started runs (KeepPolicy).
    private final KeepPolicy keep = new KeepPolicy();
    private final Runnable keepLook = this::keepLook;
    private int keepShown;
    private volatile boolean guestDownload;

    @Override
    protected void onPause() {
        super.onPause();
        if (mouse != null) {
            mouse.end(android.os.SystemClock.uptimeMillis(), true);
            touches = 0;            // an end that is never told must not keep the mouse out
            mouse.touch(0, false);
        }
        if (isChangingConfigurations() || !SlotService.tuneOn(getFilesDir(), "ro.rh.keep")) return;
        keep.left();
        restHandler.removeCallbacks(keepLook);
        restHandler.postDelayed(keepLook, keep.delay());
    }

    @Override
    protected void onResume() {
        super.onResume();
        keepEnd("in front again");
        if (refused != null) refusedAgain();
    }

    private void keepLook() {
        int work = keepWork(), what = keep.next(work);
        if (what == KeepPolicy.STOP) keepEnd("no work any more");
        if (what == KeepPolicy.STOP || what == KeepPolicy.DONE) return;
        if (what == KeepPolicy.START || work != 0 && work != keepShown) {
            if (!KeepService.show(this, work) && what == KeepPolicy.START) {
                keep.back();
                return;
            }
            keepShown = work;
            Log.i(LOG, "keep: " + KeepPolicy.words(work));
        }
        restHandler.postDelayed(keepLook, keep.delay());
    }

    private void keepEnd(String why) {
        restHandler.removeCallbacks(keepLook);
        keep.back();
        if (keepShown == 0) return;
        keepShown = 0;
        KeepService.end(this);
        Log.i(LOG, "keep: ended, " + why);
    }

    private int keepWork() {
        int work = (soundLoaded && soundPlaying() ? KeepPolicy.SOUND : 0) | (guestDownload ? KeepPolicy.DOWNLOAD : 0);
        String[] pids = new File("/proc").list((d, n) -> Character.isDigit(n.charAt(0)));   // only this app's are listed
        for (String pid : pids == null ? new String[0] : pids) {
            try {
                if (KeepPolicy.isJob(new String(java.nio.file.Files.readAllBytes(new File("/proc/" + pid + "/stat").toPath()),
                        StandardCharsets.ISO_8859_1))) return work | KeepPolicy.JOB;
            } catch (java.io.IOException ignored) {}    // it ended
        }
        return work;
    }

    private static native boolean soundPlaying();   // rhsound_host.cpp

    private int bgRest() {
        return SlotService.tuneInt(getFilesDir(), "ro.rh.bg_rest");
    }

    private void restSend() {
        restHandler.removeCallbacks(restRetry);
        int what = rest.next();
        if (what == RestPolicy.NOTHING) return;
        if (presentRest(what)) {
            rest.taken(what);
            Log.i(LOG, "bg-rest: guest " + (what == RestPolicy.SLEEP ? "sleep" : "wake") + " sent");
        } else {
            restHandler.postDelayed(restRetry, RestPolicy.RETRY_MS);
        }
    }

    @Override
    protected void onDestroy() {
        if (!isChangingConfigurations()) note(isFinishing() ? "closed" : "dropped");
        restHandler.removeCallbacks(restDue);
        restHandler.removeCallbacks(restRetry);
        keepEnd("the app closes");
        restHandler.removeCallbacks(holdRetry);
        if (netWord != null) getSystemService(android.net.ConnectivityManager.class).unregisterNetworkCallback(netWord);
        restHandler.removeCallbacks(netRetry);
        for (Integer pid : pidToSlot.keySet()) Process.sendSignal(pid, 18 /* SIGCONT */);
        boolean loading = ImportService.running && ImportService.back;      // the guest is down already, and the loading goes on without this activity
        if (!isChangingConfigurations() && !loading && SlotService.slotExitOn(getFilesDir())) {
            synchronized (guestRestarts) {
                guestDown = true;  // an intended stop: the dying services must not ask for a restart
                guestStopping = true;
            }
            stopGuest(0);
        }
        Log.i(LOG, "onDestroy (finishing=" + isFinishing() + ", config=" + isChangingConfigurations() + "): "
                + pidToSlot.size() + " slots continued");
        super.onDestroy();
        // The presenter, the key server and the slot manager start once per process and belong to this activity: opened
        // again in this process, the app would meet the old slot manager, which refuses every BIND (guestStopping).
        if (loading) {
            ImportService.endProcess = true;
            ImportService.endIfLeft();
        } else if (guestDown && !isChangingConfigurations()) {
            new android.os.Handler(android.os.Looper.getMainLooper()).post(() -> Process.killProcess(Process.myPid()));
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus && mouse != null) mouse.end(android.os.SystemClock.uptimeMillis(), false);
        if (!hasFocus || refusalShown) return;  // no full screen for a refusal: Android's one-time "Viewing full
                                                // screen" panel would cover the reason on a never-used device
        WindowInsetsController controller = getWindow().getInsetsController();
        if (controller != null) {
            controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            controller.hide(WindowInsets.Type.systemBars());
        }
    }

    /** Keyboard input (hardware keyboard, host `input keyevent/text`) goes to the guest like touches do; the
     *  host keeps volume, power and its own system keys. */
    @Override
    public boolean dispatchKeyEvent(android.view.KeyEvent event) {
        switch (event.getKeyCode()) {
            case android.view.KeyEvent.KEYCODE_VOLUME_UP:
            case android.view.KeyEvent.KEYCODE_VOLUME_DOWN:
            case android.view.KeyEvent.KEYCODE_VOLUME_MUTE:
            case android.view.KeyEvent.KEYCODE_POWER:
                return super.dispatchKeyEvent(event);
            default:
                break;
        }
        if (event.getAction() == android.view.KeyEvent.ACTION_MULTIPLE) return super.dispatchKeyEvent(event);
        if (event.getKeyCode() == android.view.KeyEvent.KEYCODE_ENTER
                && event.getAction() == android.view.KeyEvent.ACTION_DOWN) {
            // The logged Enter of the display-based page timer (round hw_keys; frametime uses CLOCK_REALTIME).
            long ageMs = android.os.SystemClock.uptimeMillis() - event.getEventTime();
            Log.i(LOG, "key ENTER down realtime_ns=" + (System.currentTimeMillis() - ageMs) * 1_000_000L);
            // Display-timer marker (round hw_keys, only while files/enter-marker exists): a magenta square in the
            // presenter's layer tree from the dispatched Enter, so a screen recording carries the Enter time itself.
            if (presentReady && new File(getFilesDir(), "enter-marker").exists()) {
                presentEnterMarker(true);
                new android.os.Handler(android.os.Looper.getMainLooper()).postDelayed(
                        () -> presentEnterMarker(false), 1500);
            }
        }
        boolean sent = presentKey(event.getEventTime(), event.getDownTime(), event.getAction(), event.getKeyCode(),
                event.getRepeatCount(), event.getMetaState(), event.getScanCode(), event.getFlags());
        return sent || super.dispatchKeyEvent(event);
    }

    // ro.rh.mouse=1 (default off): the wheel, the buttons and moves without a press of a mouse reach the guest as a mouse's
    // (MouseJoin, MouseInjector). Without it they stay here, and every press is a finger's.
    private MouseJoin mouse;            // null: off
    private boolean mousePress;         // the press under way is a mouse's
    private int touches;                // under way: 1 a finger's or a pen's, 2 one of the mouse that goes as a finger's
    private boolean mouseFrame;
    private final android.view.Choreographer.FrameCallback mouseNext = time -> {
        mouseFrame = false;
        mouse.frame();
        mouseWait();
    };

    private void mouseWait() {
        if (mouseFrame || !mouse.wantsFrame()) return;
        mouseFrame = true;
        android.view.Choreographer.getInstance().postFrameCallback(mouseNext);
    }

    private boolean mouse(MotionEvent e) {
        if (mouse == null) return false;
        int action = e.getActionMasked();
        boolean own = e.isFromSource(android.view.InputDevice.SOURCE_MOUSE);
        // Two fingers on a touchpad come as a mouse without a button: they scroll as fingers do, over the way of the touches.
        if (own && action == MotionEvent.ACTION_DOWN)
            mousePress = e.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE || e.getButtonState() != 0;
        if (!own || action <= MotionEvent.ACTION_POINTER_UP && !mousePress) {
            touches(e, own ? 2 : 1);
            return false;
        }
        mouse.event(e.getEventTime(), action, e.getButtonState(), e.getActionButton(), e.getMetaState(), e.getX(), e.getY(),
                e.getAxisValue(MotionEvent.AXIS_VSCROLL), e.getAxisValue(MotionEvent.AXIS_HSCROLL));
        mouseWait();
        // Nobody there to take it (the injector connects a little after a start, and again a second after its end), or a touch is
        // under way: the whole press goes the way of the touches, as without the switch.
        if (action == MotionEvent.ACTION_DOWN && !(mousePress = mouse.pressed())) touches(e, 2);
        return action > MotionEvent.ACTION_POINTER_UP || mousePress;
    }

    private void touches(MotionEvent e, int whose) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) touches |= whose;
        else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
            touches &= ~whose;
            Log.i(LOG, "mouse: touch " + whose + " ended with action " + action + " at " + e.getEventTime() + ", kept " + mouse.kept);
        } else return;
        mouse.touch(e.getEventTime(), touches != 0);
        mouseWait();
    }

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent event) {
        return mouse(event) || super.dispatchGenericMotionEvent(event);
    }

    @Override
    public boolean dispatchTouchEvent(MotionEvent event) {
        if (mouse(event)) return true;
        int action = event.getActionMasked();
        boolean all = action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_CANCEL;
        int first = all ? 0 : event.getActionIndex();
        int limit = all ? event.getPointerCount() : first + 1;
        boolean sent = false;
        int count = event.getPointerCount();
        for (int i = first; i < limit; i++) {
            // R17: pack id | index << 8 | count << 16 so the guest MotionInjector can rebuild multi-pointer events
            int packed = event.getPointerId(i) | (i << 8) | (count << 16);
            sent |= presentMotion(event.getEventTime(), action, event.getSource(),
                    packed, event.getButtonState(),
                    event.getX(i), event.getY(i), event.getPressure(i));
        }
        return sent || super.dispatchTouchEvent(event);
    }

    private static final int NO_SHAPE = Integer.MIN_VALUE;
    private final java.util.concurrent.atomic.AtomicInteger shape = new java.util.concurrent.atomic.AtomicInteger(NO_SHAPE);

    /** One of Android's shapes (0: none), else the arrow. Every program of the guest has our uid, so the number is checked here too. */
    static int shapeOf(int n) { return n == 0 || n >= 1000 && n <= 1022 ? n : 1000; }

    /** ro.rh.mouse_shape=1: the guest's apps ask for the pointer's shape (rhshim_binder.shlib.c tells it), the tablet draws it. */
    private void mouseShapes(android.view.View view) {
        try (LocalServerSocket server = new LocalServerSocket("dev.iml1s.googlebook.rehostboot.pointer")) {
            for (;;) {
                LocalSocket client = server.accept();                       // fails: no second try, the arrow stays
                try (LocalSocket socket = client) {
                    if (socket.getPeerCredentials().getUid() != Process.myUid()) continue;
                    java.io.DataInputStream in = new java.io.DataInputStream(socket.getInputStream());
                    for (;;) {
                        int type = shapeOf(Integer.reverseBytes(in.readInt()));
                        if (shape.getAndSet(type) == NO_SHAPE) view.post(() -> {     // one waits at most, the newest counts
                            int now = shape.getAndSet(NO_SHAPE);
                            Log.i(LOG, "mouse: shape " + now);
                            view.setPointerIcon(android.view.PointerIcon.getSystemIcon(this, now));
                        });
                    }
                } catch (java.io.IOException e) {
                    view.post(() -> view.setPointerIcon(null));             // the guest has ended
                }
            }
        } catch (java.io.IOException e) {
            Log.w(LOG, "the pointer keeps its arrow: " + e);
        }
    }

    @Override
    public void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        action(intent);
    }

    /** R17 item 3 test hook: synthesize a 2-finger pinch-out through dispatchTouchEvent (same path as a real finger). */
    private boolean maybeTouchSelfTest(Intent intent) {
        if (intent == null || !"pinch".equals(intent.getStringExtra("touch_selftest"))) return false;
        final float cx = intent.getIntExtra("cx", 540), cy = intent.getIntExtra("cy", 1200);
        final android.os.Handler h = new android.os.Handler(getMainLooper());
        final long down = android.os.SystemClock.uptimeMillis();
        final int steps = 24;
        final float d0 = 60f, d1 = 260f;
        h.post(() -> sendPinch(down, MotionEvent.ACTION_DOWN, 1, cx, cy, d0));
        h.postDelayed(() -> sendPinch(down, MotionEvent.ACTION_POINTER_DOWN | (1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT), 2, cx, cy, d0), 16);
        for (int k = 1; k <= steps; k++) {
            final float d = d0 + (d1 - d0) * k / steps;
            h.postDelayed(() -> sendPinch(down, MotionEvent.ACTION_MOVE, 2, cx, cy, d), 16 + 16L * k);
        }
        h.postDelayed(() -> sendPinch(down, MotionEvent.ACTION_POINTER_UP | (1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT), 2, cx, cy, d1), 32 + 16L * steps);
        h.postDelayed(() -> sendPinch(down, MotionEvent.ACTION_UP, 1, cx, cy, d1), 48 + 16L * steps);
        Log.i(LOG, "touch_selftest pinch at " + cx + "," + cy);
        return true;
    }

    private void sendPinch(long down, int action, int n, float cx, float cy, float d) {
        MotionEvent.PointerProperties[] pp = new MotionEvent.PointerProperties[n];
        MotionEvent.PointerCoords[] pc = new MotionEvent.PointerCoords[n];
        for (int i = 0; i < n; i++) {
            pp[i] = new MotionEvent.PointerProperties();
            pp[i].id = i;
            pp[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
            pc[i] = new MotionEvent.PointerCoords();
            pc[i].x = i == 0 ? cx - d : cx + d;
            pc[i].y = cy;
            pc[i].pressure = 1f;
            pc[i].size = 1f;
        }
        MotionEvent ev = MotionEvent.obtain(down, android.os.SystemClock.uptimeMillis(), action, n, pp, pc,
                0, 0, 1f, 1f, 0, 0, android.view.InputDevice.SOURCE_TOUCHSCREEN, 0);
        dispatchTouchEvent(ev);
        ev.recycle();
    }

    private void startSlotManager() {
        if (managerStarted) return;
        managerStarted = true;
        new Thread(() -> {
            String mgrName = getPackageName() + ".slotmgr";
            try (LocalServerSocket server = new LocalServerSocket(mgrName)) {
                Log.i(LOG, "slotmgr listening on @" + mgrName);
                for (;;) {
                    LocalSocket client = server.accept();
                    new Thread(() -> handleMgrClient(client), "SlotMgrClient").start();
                }
            } catch (Throwable t) {
                Log.e(LOG, "slotmgr failed", t);
            }
        }, "SlotMgr").start();
    }

    // ---- slotmgr caller allowlist: host uid is shared by every guest process, so ask the binder broker's PID-bound
    // identity. The broker prefix is read from <pkg>.rhbroker, bound by the sys_broker slot; a guest app cannot bind it
    // after boot. uid < 10000 (init/zygote/system/shell) and host-side tools without a broker identity (parent exists)
    // are privileged; an app uid is only allowed UNBIND of its own slot, NET and WORK DOWNLOAD.
    private static byte[] mgrReadN(InputStream in, int n) throws java.io.IOException {
        byte[] b = new byte[n];
        int got = 0;
        while (got < n) {
            int r = in.read(b, got, n - got);
            if (r <= 0) return null;
            got += r;
        }
        return b;
    }

    private static String mgrBrokerPrefix(String pkg) {
        try (LocalSocket s = new LocalSocket()) {
            s.connect(new LocalSocketAddress(pkg + ".rhbroker", LocalSocketAddress.Namespace.ABSTRACT));
            InputStream in = s.getInputStream();
            byte[] b = new byte[128];
            int n = 0;
            while (n < b.length - 1) {
                int r = in.read(b, n, b.length - 1 - n);
                if (r <= 0) break;
                n += r;
                if (b[n - 1] == '\n') break;
            }
            int end = 0;
            while (end < n && b[end] != 0 && b[end] != '\n' && b[end] != '\r') end++;
            return end > 0 ? new String(b, 0, end, StandardCharsets.UTF_8) : null;
        } catch (Throwable t) {
            return null;
        }
    }

    private static String mgrBrokerPidcon(String pkg, long pid) {
        String prefix = mgrBrokerPrefix(pkg);
        if (prefix == null) return null;
        try (LocalSocket s = new LocalSocket()) {
            s.connect(new LocalSocketAddress(prefix + "-binder", LocalSocketAddress.Namespace.ABSTRACT));
            OutputStream os = s.getOutputStream();
            os.write(ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN).putInt(107).putInt(4).putInt((int) pid).array());
            os.flush();
            InputStream in = s.getInputStream();
            byte[] hdr = mgrReadN(in, 8);
            if (hdr == null || ByteBuffer.wrap(hdr).order(ByteOrder.LITTLE_ENDIAN).getInt(4) != 104) return null;
            byte[] id = mgrReadN(in, 104);
            if (id == null) return null;
            ByteBuffer bb = ByteBuffer.wrap(id).order(ByteOrder.LITTLE_ENDIAN);
            int status = bb.getInt(0);
            if (status != 0) return null;
            int vuid = bb.getInt(4);
            int n = 8;
            while (n < 104 && id[n] != 0) n++;
            return vuid + ":" + new String(id, 8, n - 8, StandardCharsets.UTF_8);
        } catch (Throwable t) {
            return null;
        }
    }

    private static int mgrPpid(long pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/stat")) {
            byte[] b = new byte[512];
            int n = in.read(b);
            if (n <= 0) return -1;
            String st = new String(b, 0, n, StandardCharsets.ISO_8859_1);
            int r = st.lastIndexOf(')');
            if (r < 0) return -1;
            String[] f = st.substring(r + 2).trim().split(" ");
            return f.length >= 2 ? Integer.parseInt(f[1]) : -1;
        } catch (Throwable t) {
            return -1;
        }
    }

    private static int mgrPeerLevel(String pkg, long pid) {
        if (pid <= 0) return 0;
        String id = mgrBrokerPidcon(pkg, pid);
        if (id != null) {
            int c = id.indexOf(':');
            int vuid = c > 0 ? Integer.parseInt(id.substring(0, c)) : -1;
            return vuid >= 0 && vuid < 10000 ? 2 : 1;   // uid < 10000: system uid; else a guest app/slot
        }
        return pid > 1 && mgrPpid(pid) > 1 ? 2 : 0;      // host-side tool without a broker identity
    }

    private void handleMgrClient(LocalSocket client) {
        try (LocalSocket c = client) {
            if (c.getPeerCredentials().getUid() != Process.myUid()) return;
            long peerPid = c.getPeerCredentials().getPid();
            int level = mgrPeerLevel(getPackageName(), peerPid);
            if (level == 0) return;
            BufferedReader br = new BufferedReader(new InputStreamReader(c.getInputStream(), StandardCharsets.UTF_8));
            String line = br.readLine();
            if (line == null) return;
            String[] parts = line.trim().split("\\s+");
            if (parts.length == 2 && "WATCH".equals(parts[0])) {
                if (level < 2) return;
                // A sys_* slot (ro.rh.slot_exit=1) keeps this open and exits when this process dies: never reply.
                while (br.read() >= 0) { }
            } else if (parts.length == 2 && "RESTART_GUEST".equals(parts[0])) {
                if (level < 2) { c.getOutputStream().write("ERR\n".getBytes(StandardCharsets.UTF_8)); return; }
                boolean on = SlotService.slotExitOn(getFilesDir());
                c.getOutputStream().write((on ? "OK\n" : "ERR\n").getBytes(StandardCharsets.UTF_8));
                if (on) restartGuest(parts[1]);
            } else if (parts.length == 2 && "KILL".equals(parts[0])) {
                if (level < 2) { c.getOutputStream().write("NONE\n".getBytes(StandardCharsets.UTF_8)); return; }
                // A sys_* slot that did not leave on EXIT_SLOT (ro.rh.slot_exit=1): only a process of this app.
                String res = "NONE";
                try {
                    int pid = Integer.parseInt(parts[1]);
                    if (SlotService.slotExitOn(getFilesDir()) && (ownAppProcess(pid) || listedPids().contains(pid))) {
                        Process.sendSignal(pid, 9);
                        res = "OK";
                    }
                } catch (NumberFormatException ignored) {}
                c.getOutputStream().write((res + "\n").getBytes(StandardCharsets.UTF_8));
            } else if (parts.length == 2 && "BIND".equals(parts[0])) {
                if (level < 2) { c.getOutputStream().write("ERR\n".getBytes(StandardCharsets.UTF_8)); return; }
                boolean ok = !guestStopping && ensureBound(parts[1], 10000);
                c.getOutputStream().write((ok ? "OK\n" : "ERR\n").getBytes(StandardCharsets.UTF_8));
            } else if (parts.length == 2 && "UNBIND".equals(parts[0])) {
                if (level < 2) {
                    Integer owner = slotToPid.get(parts[1]);
                    if (owner == null || owner.intValue() != peerPid) { c.getOutputStream().write("ERR\n".getBytes(StandardCharsets.UTF_8)); return; }
                }
                unbindSlot(parts[1]);
                try { Thread.sleep(60); } catch (InterruptedException ignored) {}
                c.getOutputStream().write("OK\n".getBytes(StandardCharsets.UTF_8));
            } else if (parts.length == 3 && "REGPID".equals(parts[0])) {
                if (level < 2) { c.getOutputStream().write("ERR\n".getBytes(StandardCharsets.UTF_8)); return; }
                try {
                    int pid = Integer.parseInt(parts[2]);
                    Integer prev = slotToPid.put(parts[1], pid);
                    if (prev != null && !prev.equals(pid)) pidToSlot.remove(prev, parts[1]);
                    pidToSlot.put(pid, parts[1]);
                    c.getOutputStream().write("OK\n".getBytes(StandardCharsets.UTF_8));
                } catch (NumberFormatException e) {
                    c.getOutputStream().write("ERR\n".getBytes(StandardCharsets.UTF_8));
                }
            } else if (parts.length == 3 && "SIGNAL".equals(parts[0])) {
                if (level < 2) { c.getOutputStream().write("NONE\n".getBytes(StandardCharsets.UTF_8)); return; }
                // Freezer checks: stop / continue a registered slot from the app's own process (19 / 18 only).
                String res = "NONE";
                try {
                    int pid = Integer.parseInt(parts[1]), sig = Integer.parseInt(parts[2]);
                    if (pidToSlot.containsKey(pid) && (sig == 18 || sig == 19)) { Process.sendSignal(pid, sig); res = "OK"; }
                } catch (NumberFormatException ignored) {}
                c.getOutputStream().write((res + "\n").getBytes(StandardCharsets.UTF_8));
            } else if ((parts.length == 3 || parts.length == 4) && "GROUP".equals(parts[0])) {
                if (level < 2) return;
                // No reply: the guest closes right after sending (it never waits on the host).
                try {
                    String slot = pidToSlot.get(Integer.parseInt(parts[1]));
                    long stamp = parts.length == 4 ? Long.parseLong(parts[3]) : 0;
                    if (slot != null && slot.startsWith("slot")) {
                        String res = setSlotGroup(slot, "bg".equals(parts[2]), stamp);
                        if (!"SAME".equals(res) && !"OLD".equals(res)) Log.i(LOG, "GROUP " + parts[1] + " " + parts[2] + " " + slot + ": " + res);
                    }
                } catch (NumberFormatException ignored) {}
            } else if (parts.length == 3 && "WORK".equals(parts[0]) && "DOWNLOAD".equals(parts[1])) {
                if (level < 1) return;
                guestDownload = "1".equals(parts[2]);   // WorkWatch.java in the guest; no reply
                Log.i(LOG, "keep: the guest " + (guestDownload ? "downloads" : "downloads nothing"));
            } else if (parts.length == 1 && "NET".equals(parts[0])) {     // TermWifi.java in the guest, while the Terminal is being installed
                if (level < 1) return;
                android.net.ConnectivityManager cm = getSystemService(android.net.ConnectivityManager.class);
                boolean free = cm.getActiveNetwork() != null && !cm.isActiveNetworkMetered();
                c.getOutputStream().write((free ? "UNMETERED\n" : "METERED\n").getBytes(StandardCharsets.UTF_8));
            } else if (parts.length == 2 && "UNBIND_PID".equals(parts[0])) {
                if (level < 2) { c.getOutputStream().write("NONE\n".getBytes(StandardCharsets.UTF_8)); return; }
                String slot = null;
                try {
                    int pid = Integer.parseInt(parts[1]);
                    slot = pidToSlot.remove(pid);
                } catch (NumberFormatException ignored) {}
                if (slot != null && slot.startsWith("slot")) {
                    unbindSlot(slot);
                    try { Thread.sleep(60); } catch (InterruptedException ignored) {}
                    c.getOutputStream().write(("OK " + slot + "\n").getBytes(StandardCharsets.UTF_8));
                } else {
                    c.getOutputStream().write("NONE\n".getBytes(StandardCharsets.UTF_8));
                }
            } else {
                c.getOutputStream().write("ERR\n".getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable t) {
            Log.e(LOG, "slotmgr client error", t);
        }
    }

    private static final String BOOT_STUCK = "the guest did not finish starting";

    private void restartGuest(String why) {
        synchronized (guestRestarts) {
            if (guestStopping || guestDown || guestRun == null) return;
            guestStopping = true;
        }
        String name = why;
        boolean failed = why.startsWith("boot_watchdog") || why.startsWith("crashed:");
        if (why.startsWith("crashed:")) {
            name = why.substring("crashed:".length());
        } else if (why.startsWith("vanished:") && why.indexOf('@') > 0) {
            name = why.substring("vanished:".length(), why.indexOf('@'));
            failed = onTrial() && slotProcessFailed(name, why.substring(why.indexOf('@') + 1));
        }
        if (failed) noteStartFailed();
        if ("boot_watchdog_again".equals(why)) {
            Log.e(LOG, "boot watchdog: the guest did not finish starting, twice");
            // A renewed set that hung twice: start once more, which takes it back.
            boolean goBack = !wayBackTried && overlayRenewal().wayBackDue();
            wayBackTried |= goBack;
            startAgainOrStop(goBack, BOOT_STUCK);
            return;
        }
        boolean again = guestRestarts.allow(android.os.SystemClock.elapsedRealtime());
        Log.w(LOG, "guest restart: service " + why + " died, ending every slot");
        startAgainOrStop(again, "service " + name + " died");
    }

    /** The guest script ended. Nothing to do if the app ended it (destroy, restart); else close or start again. */
    private void guestEnded(int gen, File exitRecord, int rc, long ranMs) {
        String record = null;
        try {
            record = new String(java.nio.file.Files.readAllBytes(exitRecord.toPath()), StandardCharsets.UTF_8);
        } catch (java.io.IOException ignored) {  // no request: a crash
        }
        synchronized (guestRestarts) {
            if (gen != guestGen || guestStopping || guestDown) return;
            guestStopping = true;
        }
        int what = GuestExit.decide(record, ranMs);
        String why = GuestExit.describe(record, rc);
        if (GuestExit.failedStart(record, rc)) noteStartFailed();
        Log.w(LOG, "guest exit: " + why + " -> " + (what == GuestExit.CLOSE ? "closing" : what == GuestExit.RESTART
                ? "restarting, not counted" : "restarting, counted"));
        if (what == GuestExit.CLOSE) {
            note("off");
            synchronized (guestRestarts) { guestDown = true; }
            stopGuest(3000);
            runOnUiThread(this::finishAndRemoveTask);
            return;
        }
        String files = null;
        try {
            files = GuestExit.originals(rc, new String(java.nio.file.Files.readAllBytes(new File(getFilesDir(), "slot-out/sha.result").toPath()),
                    StandardCharsets.UTF_8));
        } catch (java.io.IOException ignored) {  // the script did not come that far
        }
        boolean again = files == null && (what == GuestExit.RESTART || guestRestarts.allow(android.os.SystemClock.elapsedRealtime()));
        startAgainOrStop(again, files != null ? files : why);
    }

    /** Caller has set guestStopping. */
    private void startAgainOrStop(boolean again, String why) {
        stopGuest(3000);
        synchronized (guestRestarts) {
            if (!again) {
                guestDown = true;
                Log.e(LOG, "the guest is stopped, not restarting (restart limit: 3 in 10 minutes; boot watchdog: 1). "
                        + "Last cause: " + why);
                runOnUiThread(() -> offerRestart(why));
                return;
            }
            if (guestDown) return;
            guestGen++;  // the stopped script's exit may only be seen now
            guestStopping = false;
            Log.i(LOG, "guest restart: starting the guest again");
            new Thread(guestRun, "GuestRunner").start();
        }
    }

    private String refused;      // files of the image are gone or changed, and the window has said so: this activity starts no guest any more
    private android.app.AlertDialog filesWindow;

    private void loadAgain() { startActivity(new Intent(this, ImportActivity.class).putExtra("back", true)); }

    /** Back at a guest that was refused, from the page that loads its files or by the icon: that page while it has something to say, else the window. */
    private void refusedAgain() {
        if (ImportService.back && (ImportService.running || ImportService.loaded)) loadAgain(); else offerRestart(refused);
    }

    /** The restart limit: say so instead of leaving a dead picture, and let the user try again. */
    private void offerRestart(String why) {
        if (isFinishing() || isDestroyed()) return;
        if (why.equals("files_missing") || why.equals("files_changed")) {      // GuestExit.originals: no restart helps
            refused = why;
            if (filesWindow != null && filesWindow.isShowing()) return;
            boolean load = why.equals("files_missing") && ImportService.canLoad(this);
            android.app.AlertDialog.Builder b = new android.app.AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                    .setTitle(str(this, "files_title")).setCancelable(false)
                    .setMessage(load ? str(this, "files_load", ImportService.NEED_BYTES / 1e9) : str(this, why) + "\n\n" + str(this, "files_again"))
                    .setNegativeButton(str(this, "files_close"), (d, w) -> finishAndRemoveTask());
            if (load) b.setPositiveButton(str(this, "files_load_button"), (d, w) -> loadAgain());
            filesWindow = b.show();
            return;
        }
        new android.app.AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("The guest stopped")
                .setMessage(BOOT_STUCK.equals(why) ? "It did not finish starting, also after a restart."
                        : "It failed again after 3 restarts in 10 minutes.\n\nLast cause: " + why)
                .setCancelable(false)
                .setPositiveButton("Restart", (d, w) -> {
                    Log.i(LOG, "guest restart: asked for by the user");
                    guestRestarts.clear();
                    synchronized (guestRestarts) {
                        guestGen++;
                        guestDown = false;
                        guestStopping = false;
                    }
                    new Thread(guestRun, "GuestRunner").start();
                })
                .setNegativeButton("Close", (d, w) -> finishAndRemoveTask())
                .show();
    }

    /** Unbind every slot and kill every other process of this app's uid (the guest's processes and their shell loops).
     *  Repeats for up to waitMs until none is left. */
    private int stopGuest(long waitMs) {
        long deadline = android.os.SystemClock.uptimeMillis() + waitMs;
        int left;
        for (;;) {
            java.util.HashSet<String> slots = new java.util.HashSet<>(boundConns.keySet());
            slots.addAll(bgConns.keySet());
            slots.addAll(parkedPrimary.keySet());
            for (String slot : slots) unbindSlot(slot);
            left = killOtherProcesses();
            if (left == 0 || android.os.SystemClock.uptimeMillis() >= deadline) {
                Log.i(LOG, "guest stopped: " + slots.size() + " slots unbound, " + left + " processes signalled last");
                break;
            }
            android.os.SystemClock.sleep(200);
        }
        pidToSlot.clear();
        slotToPid.clear();
        if (waitMs > 0) awaitForgotten(5000);     // 0: the app itself ends (onDestroy)
        return left;
    }

    /** The processes are gone, but ActivityManager hears of each death a little later. A service bound again before that
     *  goes to the dead process's record, counts as crashed and waits for a restart delay (12-23: 10 to 100 s; the
     *  guest never came back). So wait until it lists no process of ours but this one. */
    private void awaitForgotten(long waitMs) {
        long t0 = android.os.SystemClock.uptimeMillis();
        for (;;) {
            int listed = listedPids().size();
            long ms = android.os.SystemClock.uptimeMillis() - t0;
            if (listed == 0 || ms >= waitMs) {
                if (ms > 0) Log.i(LOG, "guest stopped: ActivityManager still lists " + listed + " after " + ms + " ms");
                return;
            }
            android.os.SystemClock.sleep(20);
        }
    }

    /** The other processes ActivityManager lists for this app. In a build that is not debuggable /proc hides the slots
     *  from this process, so only this finds them; /proc finds what they started. */
    private java.util.Set<Integer> listedPids() {
        java.util.HashSet<Integer> pids = new java.util.HashSet<>();
        java.util.List<android.app.ActivityManager.RunningAppProcessInfo> all =
                getSystemService(android.app.ActivityManager.class).getRunningAppProcesses();
        if (all != null) for (android.app.ActivityManager.RunningAppProcessInfo p : all) if (p.pid != Process.myPid()) pids.add(p.pid);
        return pids;
    }

    /** A live process of this app other than this one. ActivityManager's per-app cgroup tells the app's own processes
     *  from a test's `run-as` shell, which has our uid too but adbd's cgroup. */
    private static boolean ownAppProcess(int pid) {
        try {
            if (pid == Process.myPid() || android.system.Os.stat("/proc/" + pid).st_uid != Process.myUid()) return false;
            try (BufferedReader r = new BufferedReader(new java.io.FileReader("/proc/" + pid + "/stat"))) {
                String stat = r.readLine();
                if (stat == null || stat.startsWith(") Z", stat.lastIndexOf(')'))) return false;
            }
            return new String(java.nio.file.Files.readAllBytes(new File("/proc/" + pid + "/cgroup").toPath()),
                    StandardCharsets.UTF_8).contains("/uid_" + Process.myUid() + "/pid_");
        } catch (android.system.ErrnoException | java.io.IOException e) {
            return false;
        }
    }

    private int killOtherProcesses() {
        java.util.Set<Integer> pids = listedPids();
        String[] names = new File("/proc").list();
        if (names != null) for (String name : names) {
            try {
                int pid = Integer.parseInt(name);
                if (ownAppProcess(pid)) pids.add(pid);
            } catch (NumberFormatException ignored) {
            }
        }
        int n = 0;
        for (int pid : pids) {
            try {
                android.system.Os.kill(pid, 9);
                n++;
            } catch (android.system.ErrnoException gone) {   // ActivityManager lists a dead process a little longer
            }
        }
        return n;
    }

    private synchronized void unbindSlot(String slot) {
        Integer pid = slotToPid.remove(slot);
        if (pid != null) pidToSlot.remove(pid, slot);
        // Guest freezer (ro.rh.freezer=1) stops slots with SIGSTOP. A host stop-service call into a stopped process
        // could time out into a host ANR, so a slot always runs again before the host is told to let it go.
        if (pid != null) Process.sendSignal(pid, 18 /* SIGCONT */);
        ServiceConnection conn = boundConns.remove(slot);
        bindFutures.remove(slot);
        if (conn != null) {
            try { unbindService(conn); } catch (Throwable ignored) {}
        }
        parkedPrimary.remove(slot);
        groupStamp.remove(slot);
        ServiceConnection bg = bgConns.remove(slot);
        if (bg != null) {
            try { unbindService(bg); } catch (Throwable ignored) {}
        }
    }

    /** Move an app slot between the host's foreground (primary BIND_IMPORTANT binding: top-app while SlotMain is
     *  in front) and background scheduling (BG_FLAGS binding). The new binding is made before the old one is
     *  dropped, so the service and its process stay up. */
    private final ConcurrentHashMap<String, Long> groupStamp = new ConcurrentHashMap<>();

    private synchronized String setSlotGroup(String slot, boolean bg, long stamp) {
        Long last = groupStamp.get(slot);
        if (stamp != 0 && last != null && stamp < last) return "OLD";   // a newer GROUP for this slot came first
        if (stamp != 0) groupStamp.put(slot, stamp);
        if (bg == bgConns.containsKey(slot)) return "SAME";
        String cls = SlotService.classNameForSlot(slot);
        if (cls == null || !boundConns.containsKey(slot) && !bgConns.containsKey(slot)) return "NONE";
        Intent i = new Intent().setClassName(getPackageName(), cls);
        if (bg) {
            ServiceConnection conn = new ServiceConnection() {
                @Override public void onServiceConnected(ComponentName name, IBinder service) {}
                @Override public void onServiceDisconnected(ComponentName name) { dropBg(slot, this); }
                @Override public void onBindingDied(ComponentName name) { dropBg(slot, this); }
                @Override public void onNullBinding(ComponentName name) { dropBg(slot, this); }
            };
            ServiceConnection primary = boundConns.get(slot);
            if (primary == null) return "NONE";
            if (!bindService(i, conn, BG_FLAGS)) return "ERR";
            bgConns.put(slot, conn);
            boundConns.remove(slot, primary);
            try { unbindService(primary); } catch (Throwable ignored) {}
            parkedPrimary.put(slot, primary);
            Log.i(LOG, "slot " + slot + " -> host background scheduling");
            return "BG";
        }
        ServiceConnection primary = parkedPrimary.get(slot);
        if (primary == null || !bindService(i, primary, Context.BIND_AUTO_CREATE | Context.BIND_IMPORTANT)) return "ERR";
        parkedPrimary.remove(slot, primary);
        boundConns.put(slot, primary);
        ServiceConnection old = bgConns.remove(slot);
        if (old != null) {
            try { unbindService(old); } catch (Throwable ignored) {}
        }
        Log.i(LOG, "slot " + slot + " -> host foreground scheduling");
        return "FG";
    }

    /** The primary connection objects of slots held in background (rebound with the same object, so its
     *  death handling keeps working). */
    private final ConcurrentHashMap<String, ServiceConnection> parkedPrimary = new ConcurrentHashMap<>();

    private synchronized void dropBg(String slot, ServiceConnection conn) {
        if (!bgConns.remove(slot, conn)) return;   // unbindSlot or a move back to fg came first: nothing of ours left
        try { unbindService(conn); } catch (Throwable ignored) {}
        parkedPrimary.remove(slot);
        groupStamp.remove(slot);
        bindFutures.remove(slot);
        Integer p = slotToPid.remove(slot);
        if (p != null) pidToSlot.remove(p, slot);
        Log.w(LOG, "slot disconnected while in background scheduling: " + slot);
    }

    /** Option C (files/term-proc, read when guest.sh binds :sys_term): the binding that sets the Terminal process's
     *  oom adj while SlotMain is in front. Every guest slot is bound BIND_IMPORTANT (adj 0, like SlotMain itself);
     *  "visible" (the default word) is a plain binding (VISIBLE_APP_ADJ 100, foreground sched group), "low" adds
     *  BIND_NOT_PERCEPTIBLE (PERCEPTIBLE_LOW_APP_ADJ 250), "important" is the control (own process, guest's adj). */
    private int termBindFlags() {
        String word = "visible";
        try {
            String s = new String(java.nio.file.Files.readAllBytes(new File(getFilesDir(), "term-proc").toPath()),
                    StandardCharsets.UTF_8).trim();
            if (!s.isEmpty()) word = s.split("\\s+")[0];
        } catch (java.io.IOException ignored) {}
        int flags = Context.BIND_AUTO_CREATE;
        if ("important".equals(word)) flags |= Context.BIND_IMPORTANT;
        else if ("low".equals(word)) flags |= Context.BIND_NOT_PERCEPTIBLE;
        else word = "visible";
        Log.i(LOG, "term-proc: binding :sys_term as " + word + " (flags 0x" + Integer.toHexString(flags) + ")");
        return flags;
    }

    /** ro.rh.slot_daemons=1: the slot processes a boot needs (guest.sh's SLOTD list, and the four slots every such boot
     *  has) start together while guest.sh still prepares. rhinit asks for them one after the other, and a process start
     *  plus bind takes 150-240 ms; a slot already bound answers BIND at once. */
    private static final String[] DAEMON_SLOTS = {"sys_broker", "sys_sm", "sys_logd", "sys_suspend", "sys_gfx", "sys_sf",
            "sys_installd", "sys_health", "sys_power", "sys_gpu", "sys_standins", "sys_ss"};

    private void prebindDaemonSlots() {
        if (!SlotService.tuneOn(getFilesDir(), "ro.rh.slot_daemons")) return;
        long t0 = android.os.SystemClock.elapsedRealtime();
        for (String slot : DAEMON_SLOTS) {
            new Thread(() -> {
                boolean ok = ensureBound(slot, 10000);
                Log.i(LOG, "slot-daemons: " + slot + (ok ? " bound " : " NOT bound ")
                        + (android.os.SystemClock.elapsedRealtime() - t0) + " ms after the start");
            }, "SlotPrebind").start();
        }
    }

    /** ro.rh.term_proc=1: no rhinit service stands behind :sys_term, so its restart is here: 1 s after it died, five
     *  times, and the count starts again after 60 s of life. The open Terminal is lost, the next one works. */
    private int termDeaths;
    private long termBoundAt;

    private void termDied() {
        if (guestStopping || guestDown || !SlotService.tuneOn(getFilesDir(), "ro.rh.term_proc")) return;
        long now = android.os.SystemClock.elapsedRealtime();
        if (now - termBoundAt > 60000) termDeaths = 0;
        if (++termDeaths > 5) {
            Log.e(LOG, "term-proc: :sys_term died " + termDeaths + " times within a minute each: not started again");
            return;
        }
        new Thread(() -> {
            android.os.SystemClock.sleep(1000);
            if (guestStopping || guestDown) return;
            termBoundAt = android.os.SystemClock.elapsedRealtime();
            Log.i(LOG, "term-proc: :sys_term started again: " + ensureBound("sys_term", 10000));
        }, "TermRebind").start();
    }

    private boolean ensureBound(String slot, long timeoutMs) {
        String cls = SlotService.classNameForSlot(slot);
        if (cls == null) {
            Log.e(LOG, "unknown slot: " + slot);
            return false;
        }
        CompletableFuture<Boolean> fut = bindFutures.computeIfAbsent(slot, k -> {
            CompletableFuture<Boolean> f = new CompletableFuture<>();
            ServiceConnection conn = new ServiceConnection() {
                @Override public void onServiceConnected(ComponentName name, IBinder service) {
                    f.complete(Boolean.TRUE);
                }
                @Override public void onServiceDisconnected(ComponentName name) {
                    Log.w(LOG, "slot disconnected: " + slot);
                    if ("sys_term".equals(slot)) termDied();
                    f.complete(Boolean.FALSE);
                    bindFutures.remove(slot, f);
                    if (boundConns.remove(slot, this)) {
                        try { unbindService(this); } catch (Throwable ignored) {}
                    }
                    Integer p = slotToPid.remove(slot);
                    if (p != null) pidToSlot.remove(p, slot);
                }
                @Override public void onBindingDied(ComponentName name) {
                    Log.w(LOG, "slot binding died: " + slot);
                    f.complete(Boolean.FALSE);
                    bindFutures.remove(slot, f);
                    if (boundConns.remove(slot, this)) {
                        try { unbindService(this); } catch (Throwable ignored) {}
                    }
                    Integer p = slotToPid.remove(slot);
                    if (p != null) pidToSlot.remove(p, slot);
                }
                @Override public void onNullBinding(ComponentName name) {
                    Log.w(LOG, "slot null binding: " + slot);
                    f.complete(Boolean.FALSE);
                    bindFutures.remove(slot, f);
                    boundConns.remove(slot, this);
                }
            };
            Intent i = new Intent().setClassName(getPackageName(), cls);
            int flags = "sys_term".equals(slot) ? termBindFlags() : Context.BIND_AUTO_CREATE | Context.BIND_IMPORTANT;
            boolean issued = bindService(i, conn, flags);
            if (!issued) {
                f.complete(Boolean.FALSE);
            } else {
                boundConns.put(slot, conn);
            }
            return f;
        });
        try {
            if (!Boolean.TRUE.equals(fut.get(timeoutMs, TimeUnit.MILLISECONDS))) {
                bindFutures.remove(slot, fut);
                unbindSlot(slot);
                return false;
            }
        } catch (Throwable t) {
            Log.e(LOG, "bind timeout for slot " + slot, t);
            bindFutures.remove(slot, fut);
            unbindSlot(slot);
            return false;
        }
        // Wait until slot's native abstract listener is connectable
        String sockName = getPackageName() + ".slot." + slot;
        long deadline = System.currentTimeMillis() + 3000;
        while (System.currentTimeMillis() < deadline) {
            try (LocalSocket probe = new LocalSocket()) {
                probe.connect(new LocalSocketAddress(sockName, LocalSocketAddress.Namespace.ABSTRACT));
                return true;
            } catch (Throwable ignored) {
                try { Thread.sleep(5); } catch (InterruptedException ignored2) { break; }
            }
        }
        Log.e(LOG, "slot socket never appeared: @" + sockName);
        bindFutures.remove(slot, fut);
        unbindSlot(slot);
        return false;
    }

    /** Test hook for the round's osk_typing in host mode (rh live): text as the host IME commits it (ime_commit),
     *  then the IME's own key (ime_key, e.g. 66 = Enter/Go) on the same ordered channel. Reached by the broadcast
     *  below (no activity pause: an `am start` paused SlotMain, the guest editor lost its input and the text went
     *  nowhere, AVD 12-20). Never by an activity intent: SlotMain is exported, so any installed app could type into
     *  the guest; the broadcast needs DUMP, which adb's shell has and ordinary apps do not. */
    private boolean imeTest(Intent intent) {
        String imeCommit = intent.getStringExtra("ime_commit");
        int imeKey = intent.getIntExtra("ime_key", 0);
        if ((imeCommit == null && imeKey <= 0) || imeBridge == null) return false;
        boolean ok = true;
        if (imeCommit != null) ok = imeBridge.send('C', imeCommit);
        if (imeKey > 0) {
            ok &= imeBridge.sendKey(android.view.KeyEvent.ACTION_DOWN, imeKey, 0);
            ok &= imeBridge.sendKey(android.view.KeyEvent.ACTION_UP, imeKey, 0);
        }
        Log.i(LOG, "ime bridge: test commit " + (imeCommit != null ? imeCommit.length() : 0) + " chars, key "
                + imeKey + " -> " + ok);
        return true;
    }

    private android.view.View compatRoot;
    private boolean refusalShown;

    /** Device check (Googlebook OS Anywhere): whether this host can run the rehost and why, as a
     *  screen over the (black) host surface, files/compat.txt (check=level detail) and logcat ("compat: ..."). */
    private void showCompat() {
        java.util.List<DeviceCheck.Row> rows = DeviceCheck.check(hostFacts(this, true));
        refusalShown = DeviceCheck.refusal(rows) != null;
        String kv = DeviceCheck.keyValues(rows);
        String text = DeviceCheck.screen(rows, new File(getFilesDir(), "guestroot/system/build.prop").isFile());
        try {
            java.nio.file.Files.write(new File(getFilesDir(), "compat.txt").toPath(),
                    kv.getBytes(StandardCharsets.UTF_8));
        } catch (java.io.IOException e) {
            Log.w(LOG, "compat.txt not written", e);
        }
        for (String line : kv.split("\n")) Log.i(LOG, "compat: " + line);
        android.widget.TextView tv;
        if (compatRoot == null) {
            tv = new android.widget.TextView(this);
            tv.setTextColor(0xffe8eaed);
            tv.setTextSize(android.util.TypedValue.COMPLEX_UNIT_SP, 15);
            tv.setTypeface(android.graphics.Typeface.MONOSPACE);
            int pad = (int) (24 * getResources().getDisplayMetrics().density);
            tv.setPadding(pad, pad, pad, pad);
            android.widget.ScrollView sv = new android.widget.ScrollView(this);
            sv.setBackgroundColor(0xff202124);
            sv.addView(tv);
            addContentView(sv, new android.view.ViewGroup.LayoutParams(-1, -1));
            compatRoot = sv;
        } else {
            tv = (android.widget.TextView) ((android.widget.ScrollView) compatRoot).getChildAt(0);
            compatRoot.setVisibility(android.view.View.VISIBLE);
        }
        tv.setText(text + "\n\n" + noLock(this));
    }

    /** Settings in the guest takes a PIN and goes on, but nothing is set: the guest has no gatekeeper. So the app says it. */
    static String noLock(Context c) {
        return str(c, "no_lock");
    }

    /** A text of res/values*; the build has no R class. */
    static String str(Context c, String name, Object... args) {
        return c.getString(c.getResources().getIdentifier(name, "string", c.getPackageName()), args);
    }

    /** What DeviceCheck's rules need to know about this host. `full` adds the slower facts (storage, GPU, Vulkan) for the
     *  device-check screen; a guest launch reads only what can refuse it: page size, memory, CPU and the vendor's mapper. */
    static DeviceCheck.Facts hostFacts(Context c, boolean full) {
        DeviceCheck.Facts f = new DeviceCheck.Facts();
        // The APK ships arm64 code only: an empty list is a system that does not say, not one without arm64.
        f.arm64 = android.os.Build.SUPPORTED_64_BIT_ABIS.length == 0 && android.os.Build.SUPPORTED_ABIS.length == 0
                || java.util.Arrays.asList(android.os.Build.SUPPORTED_64_BIT_ABIS).contains("arm64-v8a");
        f.abis = String.join(", ", android.os.Build.SUPPORTED_ABIS);
        f.sdk = android.os.Build.VERSION.SDK_INT;
        f.release = android.os.Build.VERSION.RELEASE;
        f.pageSize = android.system.Os.sysconf(android.system.OsConstants._SC_PAGESIZE);
        android.app.ActivityManager.MemoryInfo mi = new android.app.ActivityManager.MemoryInfo();
        c.getSystemService(android.app.ActivityManager.class).getMemoryInfo(mi);
        f.memTotal = mi.totalMem;
        f.vendorHw = new File("/vendor/lib64/hw").list();
        f.staged = new File(c.getFilesDir(), "guestroot/system/build.prop").isFile();
        f.full = full;
        f.fetches = !f.staged && ImportService.available(c);
        if (!full) return f;
        try {
            f.storageFree = new android.os.StatFs(c.getFilesDir().getPath()).getAvailableBytes();
        } catch (RuntimeException e) {
            f.storageFree = -1;
        }
        f.gpu = new File("/dev/kgsl-3d0").exists() ? "kgsl"
                : new File("/dev/goldfish_pipe").exists() || new File("/dev/goldfish_pipe_dprctd").exists() ? "goldfish"
                : new File("/dev/mali0").exists() ? "mali" : "";
        f.vulkan11 = c.getPackageManager().hasSystemFeature(
                android.content.pm.PackageManager.FEATURE_VULKAN_HARDWARE_VERSION, 0x401000);
        return f;
    }

    /** A host that is known not to work gets the reason on the screen instead of a guest that dies later. Every start
     *  logs the verdict, what is unknown or untested, and what the check cost. A check that fails itself refuses nothing.
     *  For tests: `--ez ignore_device_check true` boots without it. */
    private boolean refuseHost(Intent intent) {
        if (intent.getBooleanExtra("ignore_device_check", false)) {
            Log.w(LOG, "device check: skipped (ignore_device_check)");
            return false;
        }
        long t0 = System.nanoTime();
        DeviceCheck.Row r;
        String why;
        try {
            java.util.List<DeviceCheck.Row> rows = DeviceCheck.check(hostFacts(this, false));
            r = DeviceCheck.refusal(rows);
            why = DeviceCheck.summary(rows);
        } catch (RuntimeException e) {
            Log.w(LOG, "device check: failed, starting anyway", e);
            return false;
        }
        Log.i(LOG, String.format(java.util.Locale.ROOT, "device check: %s; %.1f ms", why, (System.nanoTime() - t0) / 1e6));
        if (r == null) return false;
        Log.w(LOG, "device check: refused " + r.code + " " + r.name + ": " + r.reason);
        showCompat();
        return true;
    }

    /** A string extra only if it has exactly the expected shape, else null (logged without its content). */
    private static String checkedExtra(Intent intent, String name, String shape) {
        String v = intent.getStringExtra(name);
        if (v == null || v.matches(shape)) return v;
        Log.w(LOG, "intent extra " + name + " ignored: unexpected form, " + v.length() + " chars");
        return null;
    }

    private void action(Intent intent) {
        if (guestStarted || refused != null) return;  // no start covers a running guest or boots a second one, and none is made of a refused one
        if (ImportService.back && (ImportService.running || ImportService.loaded)) {      // its files are on their way, or back: the next start is one of a new process
            refused = "files_missing";      // onResume opens the page that loads them
            return;
        }
        // SlotMain itself needs DUMP (adb's shell has it). The launcher icon's alias is open to every installed app, so
        // a start through it counts as the bare icon, whatever it carries.
        ComponentName by = intent.getComponent();
        if (by == null || !SlotMain.class.getName().equals(by.getClassName())) intent = new Intent(Intent.ACTION_MAIN);
        String probe = intent.getStringExtra("probe");
        // The launcher icon (no extras): boot the guest when a staged root is installed.
        if (probe == null && Intent.ACTION_MAIN.equals(intent.getAction())
                && new File(getFilesDir(), "guestroot/system").isDirectory()) {
            probe = "guest";
        }
        // The device check (DeviceCheck) on `--es probe compat`, and instead of a black screen when the
        // launcher opens the app with no staged root. Read-only; a staged launcher start or probe=guest boots the guest
        // unless this host is known not to work (refuseHost).
        if ("compat".equals(probe) || (probe == null && Intent.ACTION_MAIN.equals(intent.getAction()))) {
            // No system yet and an app that can fetch it: ask and fetch (ImportActivity), unless the host is refused.
            if (probe == null && !ImportJob.done(getFilesDir()) && ImportService.available(this)
                    && DeviceCheck.refusal(DeviceCheck.check(hostFacts(this, false))) == null) {
                startActivity(new Intent(this, ImportActivity.class));
                return;
            }
            showCompat();
            return;
        }
        if (!"guest".equals(probe)) return;
        if (refuseHost(intent)) return;
        refusalShown = false;
        if (compatRoot != null) compatRoot.setVisibility(android.view.View.GONE);
        String orient = intent.getStringExtra("orientation");
        if ("landscape".equals(orient)) {
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE);
        }
        // Exact shapes only: they reach a sed program and the environment of guest.sh, which runs with the app's own
        // rights.
        String displayOverride = checkedExtra(intent, "display", "[0-9]{2,5}x[0-9]{2,5}(@[0-9]{1,3})?");
        String lcdDensity = checkedExtra(intent, "lcd_density", "[0-9]{2,4}");
        String mode = checkedExtra(intent, "mode", "[a-z0-9_]{1,24}");
        if (mode == null || mode.isEmpty()) mode = "angle_kgsl";
        String guestMode = mode;
        seedTuneDefault();  // before the guest boot: every tune.prop reader (slots, broker, guest.sh, rhshim) starts from it
        warnChildLimit();
        noteOverlay();
        if (!policyReady()) return;
        ImportJob.sweep(getFilesDir());
        SlotService.showInProc(getFilesDir());
        guestStarted = true;
        if (!presentReady) presentReady = startPresenter();
        // Loading it starts the guest's sound player (rhsound_host.cpp); the switch off: not even loaded.
        if (SlotService.tuneOn(getFilesDir(), "ro.rh.sound")) {
            System.loadLibrary("rhsound");
            soundLoaded = true;
        }
        if (mouse == null && SlotService.tuneOn(getFilesDir(), "ro.rh.mouse")) {
            mouse = new MouseJoin(SlotMain::presentMouse);
            if (SlotService.tuneOn(getFilesDir(), "ro.rh.mouse_shape")) {
                Thread t = new Thread(() -> mouseShapes(getWindow().getDecorView()), "RhPointer");
                t.setDaemon(true);
                t.start();
            }
        }
        if (netWord == null && SlotService.tuneOn(getFilesDir(), "ro.rh.net_renew")) netWatch();
        if (kbdMirror == null) kbdMirror = new KbdMirror(getApplicationContext(), getFilesDir());
        tellBattery(getApplicationContext(), getFilesDir());
        if (!presentReady) {
            Log.e(LOG, "guest script failed to bind presenter");
            return;
        }
        if (launchMarkerObs == null) {
            final android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());
            launchMarkerObs = new android.os.FileObserver(getFilesDir(), android.os.FileObserver.CREATE) {
                @Override
                public void onEvent(int event, String path) {
                    if (!"launch-marker".equals(path)) return;
                    presentEnterMarker(true);  // native, locks the presenter: no wait for a busy main thread
                    Log.i(LOG, "launch-marker on realtime_ns=" + System.currentTimeMillis() * 1_000_000L);
                    main.postDelayed(() -> presentEnterMarker(false), 1500);
                }
            };
            launchMarkerObs.startWatching();
        }
        Display display = getDisplay();
        guestRun = () -> {
            // ro.rh.slot_exit=1: never start a guest beside what is left of an old one. Before the first slot is bound:
            // this ends every other process of the app.
            int left = SlotService.slotExitOn(getFilesDir()) ? stopGuest(3000) : -1;  // -1: cannot be known
            if (!renewOverlay(left)) return;
            prebindDaemonSlots();
            long deadline = android.os.SystemClock.uptimeMillis() + 3000;
            Size size = surfaceSize;
            while (size == null && android.os.SystemClock.uptimeMillis() < deadline) {
                try {
                    Thread.sleep(50);
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    return;
                }
                size = surfaceSize;
            }
            if (size == null) {
                Log.e(LOG, "No host surface for guest boot");
                return;
            }
            try {
                File script = new File(getFilesDir(), "guest.sh");
                ProcessBuilder builder = new ProcessBuilder("/system/bin/sh", script.getPath());
                builder.environment().put("FILES", getFilesDir().getPath());
                builder.environment().put("NATIVE", getApplicationInfo().nativeLibraryDir);
                builder.environment().put("PKG", getPackageName());
                builder.environment().put("HOST_SDK", Integer.toString(android.os.Build.VERSION.SDK_INT));
                if (SlotService.tuneOn(getFilesDir(), "ro.rh.chrome_javaless_ask")) {
                    builder.environment().put("RH_CHILD_SETTING", childLimitSetting());
                }
                builder.environment().put("MODE", guestMode);
                String guestDisplay = displayOverride;
                if (guestDisplay == null || guestDisplay.isEmpty()) {
                    float rate = display.getRefreshRate();
                    for (Display.Mode supportedMode : display.getSupportedModes()) {
                        if (Math.max(supportedMode.getPhysicalWidth(), supportedMode.getPhysicalHeight()) == size.getWidth()
                                && Math.min(supportedMode.getPhysicalWidth(), supportedMode.getPhysicalHeight()) == size.getHeight()) {
                            rate = Math.max(rate, supportedMode.getRefreshRate());
                        }
                    }
                    guestDisplay = size + "@" + Math.round(rate);
                }
                Log.i(LOG, "guest display " + guestDisplay + " on host surface " + size);
                builder.environment().put("RH_DISPLAY_OVERRIDE", guestDisplay);
                if (lcdDensity != null && !lcdDensity.isEmpty()) {
                    builder.environment().put("RH_LCD_DENSITY", lcdDensity);
                }
                builder.environment().put("DISPLAY_W", Integer.toString(size.getWidth()));
                builder.environment().put("DISPLAY_H", Integer.toString(size.getHeight()));
                builder.redirectErrorStream(true);
                builder.redirectOutput(new File(getFilesDir(), "guest.log"));
                File exitRecord = new File(getFilesDir(), "guestroot/data/rh/guest-exit");
                exitRecord.delete();
                if (SlotService.slotExitOn(getFilesDir())) {  // a restart must not overwrite why the last run ended
                    for (String log : new String[] {"guest.log", "slot-out/rhinit.log"}) {
                        new File(getFilesDir(), log).renameTo(new File(getFilesDir(), log + ".1"));
                    }
                }
                int gen;
                synchronized (guestRestarts) { gen = ++guestGen; }
                long started = android.os.SystemClock.elapsedRealtime();
                guestStartedWall = System.currentTimeMillis();
                java.lang.Process p = builder.start();
                int rc = p.waitFor();
                Log.i(LOG, "guest script exit=" + rc);
                if (SlotService.slotExitOn(getFilesDir())) guestEnded(gen, exitRecord, rc, android.os.SystemClock.elapsedRealtime() - started);
            } catch (Throwable t) {
                Log.e(LOG, "guest script failed", t);
            }
        };
        new Thread(guestRun, "GuestRunner").start();
    }
}
