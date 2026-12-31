package dev.iml1s.rehost;

import android.os.SystemClock;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import java.io.DataInputStream;
import java.io.EOFException;
import java.io.File;
import java.io.InputStream;
import java.lang.reflect.Method;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * Persistent guest-side touch injector (rehost R17 item 3).
 *
 * Spawned ONCE by rh-graphics (guest/hal/graphics/bridge.cpp) with a socket on stdin. Each host MotionEvent
 * pointer arrives as a fixed 32-byte little-endian record:
 *   int32 action (masked), int32 pointer (id | index << 8 | count << 16), float x, float y, float pressure,
 *   int32 source, int64 eventTimeNs (host CLOCK_MONOTONIC == guest uptime clock, same kernel).
 * DOWN / POINTER_DOWN / POINTER_UP / UP carry only the action pointer; MOVE / CANCEL carry every pointer and are
 * flushed after the record whose index == count - 1. We keep the pointer set and rebuild full multi-pointer
 * MotionEvents, injected with INJECT_INPUT_EVENT_MODE_ASYNC (no per-event process spawn, no wait for the app).
 */
public final class MotionInjector {
    private static final String TAG = "RhMotion";
    private static final int MAX_POINTERS = 10;
    private static final int REC = 32;

    private static Method getManager;
    private static Method inject;
    private static Method checkService;
    private static Method eventId;
    private static volatile Object inputManager;
    // The guest "input" service the manager was resolved against. A guest system_server restart registers a new
    // one; InputManagerGlobal keeps its singleton (with the dead binder) for the life of this process, so every
    // later inject failed and host keys stopped (rehost-term, 12-19). Death or a failed inject drops the singleton.
    private static volatile android.os.IBinder inputBinder;
    private static volatile boolean resetGlobal;

    private static final int[] ids = new int[MAX_POINTERS];
    private static final float[] xs = new float[MAX_POINTERS];
    private static final float[] ys = new float[MAX_POINTERS];
    private static final float[] ps = new float[MAX_POINTERS];
    private static int count;
    private static long downTimeMs;
    private static long injected, failed;

    private static void prepareMethods() throws ReflectiveOperationException {
        ClassLoader loader = MotionInjector.class.getClassLoader();
        checkService = Class.forName("android.os.ServiceManager", false, loader)
                .getMethod("checkService", String.class);
        try {
            eventId = MotionEvent.class.getMethod("getId");
        } catch (NoSuchMethodException | SecurityException e) {
            Log.d(TAG, "MotionEvent id unavailable for frame correlation");
        }
        String[] classes = {"android.hardware.input.InputManagerGlobal", "android.hardware.input.InputManager"};
        for (String name : classes) {
            try {
                Class<?> type = Class.forName(name, false, loader);
                Method factory = type.getMethod("getInstance");
                inject = type.getMethod("injectInputEvent", android.view.InputEvent.class, int.class);
                getManager = factory;
                return;
            } catch (ClassNotFoundException | NoSuchMethodException e) {
                Log.d(TAG, name + " is unavailable");
            }
        }
        throw new NoSuchMethodException("No guest input manager");
    }

    private static synchronized Object resolve() throws ReflectiveOperationException {
        if (inputManager != null) return inputManager;
        Object service = checkService.invoke(null, "input");
        if (!(service instanceof android.os.IBinder) || !((android.os.IBinder) service).isBinderAlive()) return null;
        android.os.IBinder binder = (android.os.IBinder) service;
        if (resetGlobal || (inputBinder != null && binder != inputBinder)) clearGlobal();
        resetGlobal = false;
        inputManager = getManager.invoke(null);
        if (inputManager != null) {
            inputBinder = binder;
            try {
                binder.linkToDeath(() -> {
                    Log.i(TAG, "guest input service died; re-arming on the next event");
                    inputManager = null;
                    resetGlobal = true;
                }, 0);
            } catch (android.os.RemoteException e) {
                inputManager = null;
                resetGlobal = true;
                return null;
            }
            Log.i(TAG, "injector ready via " + getManager.getDeclaringClass().getName());
        }
        return inputManager;
    }

    /** Drop InputManagerGlobal's cached singleton so getInstance() binds the current input service. */
    private static void clearGlobal() {
        Class<?> type = getManager.getDeclaringClass();
        try {
            type.getMethod("clearInstance").invoke(null);
            Log.i(TAG, "input manager singleton cleared (clearInstance)");
            return;
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.d(TAG, "clearInstance unavailable: " + e);
        }
        try {
            java.lang.reflect.Field f = type.getDeclaredField("sInstance");
            f.setAccessible(true);
            f.set(null, null);
            Log.i(TAG, "input manager singleton cleared (sInstance)");
        } catch (ReflectiveOperationException | RuntimeException e) {
            if (merged) {
                Log.e(TAG, "cannot clear the input manager singleton; input stays off until the stand-ins restart", e);
                return;
            }
            Log.w(TAG, "cannot clear the input manager singleton; exiting so the slot restarts the injector", e);
            System.exit(3);
        }
    }

    private static void warmOnDesktop() {
        File desktopReady = new File("/data/rh/log/desktop-input-ready");
        while (inputManager == null && !desktopReady.exists()) SystemClock.sleep(500);
        if (inputManager != null) return;
        try {
            if (resolve() != null) Log.i(TAG, "input manager warmed on desktop");
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "desktop input warmup failed; will retry on touch", e);
        }
    }

    private static int indexOf(int id) {
        for (int i = 0; i < count; i++) if (ids[i] == id) return i;
        return -1;
    }

    private static int traceEventId(MotionEvent ev) {
        if (eventId == null) return 0;
        try {
            return (int) eventId.invoke(ev);
        } catch (ReflectiveOperationException | RuntimeException e) {
            eventId = null;
            return 0;
        }
    }

    private static void emit(int action, int actionIndex, long eventTimeMs, int source) {
        if (count <= 0) return;
        boolean trace = action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL;
        long buildNs = trace ? System.nanoTime() : 0;
        MotionEvent.PointerProperties[] pp = new MotionEvent.PointerProperties[count];
        MotionEvent.PointerCoords[] pc = new MotionEvent.PointerCoords[count];
        for (int i = 0; i < count; i++) {
            pp[i] = new MotionEvent.PointerProperties();
            pp[i].id = ids[i];
            pp[i].toolType = MotionEvent.TOOL_TYPE_FINGER;
            pc[i] = new MotionEvent.PointerCoords();
            pc[i].x = xs[i];
            pc[i].y = ys[i];
            pc[i].pressure = ps[i] > 0 ? ps[i] : 1.0f;
            pc[i].size = 1.0f;
        }
        int a = action;
        if (action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_POINTER_UP) {
            a = action | (actionIndex << MotionEvent.ACTION_POINTER_INDEX_SHIFT);
        }
        MotionEvent ev = MotionEvent.obtain(downTimeMs, eventTimeMs, a, count, pp, pc, 0, 0, 1.0f, 1.0f,
                0 /* deviceId */, 0, source != 0 ? source : InputDevice.SOURCE_TOUCHSCREEN, 0);
        try {
            Object manager = inputManager;
            if (manager == null) manager = resolve();
            long injectNs = trace ? System.nanoTime() : 0;
            boolean accepted = manager != null && Boolean.TRUE.equals(
                    inject.invoke(manager, ev, 0 /* INJECT_INPUT_EVENT_MODE_ASYNC */));
            if (trace) {
                long doneNs = System.nanoTime();
                Log.i(TAG, "inject action " + action + " event_ns=" + (eventTimeMs * 1_000_000L) +
                        " build_ns=" + buildNs + " call_ns=" + injectNs + " done_ns=" + doneNs +
                        " input_id=" + traceEventId(ev) + " accepted=" + accepted);
            }
            if (accepted) {
                injected++;
            } else {
                failed++;
            }
        } catch (ReflectiveOperationException | RuntimeException e) {
            failed++;
            if (failed < 20 || failed % 500 == 0) Log.w(TAG, "inject failed (" + failed + ")", e);
            inputManager = null;
            resetGlobal = true;
        } finally {
            ev.recycle();
        }
    }

    /** An event that another class has built (MouseInjector). */
    static boolean injectOther(android.view.InputEvent ev) {
        boolean accepted = false;
        try {
            Object manager = inputManager;
            if (manager == null) manager = resolve();
            accepted = manager != null && Boolean.TRUE.equals(
                    inject.invoke(manager, ev, 0 /* INJECT_INPUT_EVENT_MODE_ASYNC */));
            if (accepted) injected++; else failed++;
        } catch (ReflectiveOperationException | RuntimeException e) {
            failed++;
            if (failed < 20 || failed % 500 == 0) Log.w(TAG, "inject failed (" + failed + ")", e);
            inputManager = null;
            resetGlobal = true;
        }
        return accepted;
    }

    private static final int KEY_RECORD = 0x1000;
    private static final long[] keyDownMs = new long[512];

    /** Keyboard record from the host (bridge.cpp injectKey): inject one KeyEvent from the virtual keyboard. */
    private static void handleKey(int keyAction, int keyCode, int repeat, int scanCode, int flags, int meta, long tNs) {
        long now = SystemClock.uptimeMillis();
        long t = tNs / 1_000_000L;
        if (t <= 0 || Math.abs(now - t) > 1000) t = now;
        int slot = keyCode & 511;
        if (keyAction == KeyEvent.ACTION_DOWN && repeat == 0) keyDownMs[slot] = t;
        long down = keyDownMs[slot] != 0 ? keyDownMs[slot] : t;
        KeyEvent ev = new KeyEvent(down, t, keyAction, keyCode, repeat, meta, KeyCharacterMap.VIRTUAL_KEYBOARD,
                scanCode, flags | KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD);
        try {
            Object manager = inputManager;
            if (manager == null) manager = resolve();
            boolean accepted = manager != null && Boolean.TRUE.equals(
                    inject.invoke(manager, ev, 0 /* INJECT_INPUT_EVENT_MODE_ASYNC */));
            if (accepted) injected++; else failed++;
            // Never the key itself (typed passwords): zeros keep the line's form, which the harness counts.
            if (keyAction == KeyEvent.ACTION_DOWN) Log.i(TAG, "key 0 meta 0 accepted=" + accepted);
        } catch (ReflectiveOperationException | RuntimeException e) {
            failed++;
            if (failed < 20 || failed % 500 == 0) Log.w(TAG, "key inject failed (" + failed + ")", e);
            inputManager = null;
            resetGlobal = true;
        }
    }

    private static void handle(int action, int packed, float x, float y, float p, int source, long tNs) {
        int id = packed & 0xff, index = (packed >> 8) & 0xff, total = (packed >> 16) & 0xff;
        long now = SystemClock.uptimeMillis();
        long t = tNs / 1_000_000L;
        if (t <= 0 || Math.abs(now - t) > 1000) t = now;
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                count = 0;
                downTimeMs = t;
                ids[0] = id; xs[0] = x; ys[0] = y; ps[0] = p; count = 1;
                MouseInjector.touch(t);
                DragEnd.finger.taken(x, y);
                emit(MotionEvent.ACTION_DOWN, 0, t, source);
                break;
            case MotionEvent.ACTION_POINTER_DOWN: {
                if (count == 0 || count >= MAX_POINTERS || indexOf(id) >= 0) break;
                DragEnd.finger.never();
                int pos = count;  // Keep a stable order even if the host reorders the pointer IDs.
                for (int i = 0; i < count; i++) if (ids[i] > id) { pos = i; break; }
                for (int i = count; i > pos; i--) { ids[i] = ids[i - 1]; xs[i] = xs[i - 1]; ys[i] = ys[i - 1]; ps[i] = ps[i - 1]; }
                ids[pos] = id; xs[pos] = x; ys[pos] = y; ps[pos] = p; count++;
                emit(MotionEvent.ACTION_POINTER_DOWN, pos, t, source);
                break;
            }
            case MotionEvent.ACTION_MOVE: {
                int i = indexOf(id);
                if (i >= 0) { xs[i] = x; ys[i] = y; ps[i] = p; }
                if (i == 0) DragEnd.finger.moved(x, y);
                if (index + 1 >= total) emit(MotionEvent.ACTION_MOVE, 0, t, source);
                break;
            }
            case MotionEvent.ACTION_POINTER_UP: {
                int i = indexOf(id);
                if (i < 0) break;
                xs[i] = x; ys[i] = y;
                emit(MotionEvent.ACTION_POINTER_UP, i, t, source);
                for (int k = i; k < count - 1; k++) { ids[k] = ids[k + 1]; xs[k] = xs[k + 1]; ys[k] = ys[k + 1]; ps[k] = ps[k + 1]; }
                count--;
                break;
            }
            case MotionEvent.ACTION_UP: {
                int i = indexOf(id);
                if (i >= 0) { xs[i] = x; ys[i] = y; }
                xs[0] = DragEnd.finger.letGo(xs[0], ys[0]);
                if (count > 0) emit(MotionEvent.ACTION_UP, 0, t, source);
                count = 0;
                MouseInjector.touchOver();
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                if (index + 1 < total) break;
                xs[0] = DragEnd.finger.letGo(xs[0], ys[0]);
                emit(MotionEvent.ACTION_CANCEL, 0, t, source);
                count = 0;
                MouseInjector.touchOver();
                break;
            default:
                break;
        }
    }

    private static final int REST_RECORD = 0x2000;
    private static final int GO_TO_SLEEP_REASON_TIMEOUT = 2, WAKE_REASON_APPLICATION = 2;

    private static Object service(String name, String stub) throws ReflectiveOperationException {
        Object b = checkService.invoke(null, name);
        if (b == null) throw new IllegalStateException("no " + name + " service");
        return Class.forName(stub + "$Stub").getMethod("asInterface", android.os.IBinder.class).invoke(null, b);
    }

    /** ro.rh.bg_rest=1: the host activity was stopped or came back. Sleep with the "screen timeout" reason, so the
     *  guest's lock-after grace applies as on a tablet left alone; after waking, a keyguard without a PIN is dismissed
     *  and a secure one stays. */
    private static void handleRest(boolean sleep) {
        try {
            Object power = service("power", "android.os.IPowerManager");
            long now = SystemClock.uptimeMillis();
            if (sleep) {
                power.getClass().getMethod("goToSleep", long.class, int.class, int.class)
                        .invoke(power, now, GO_TO_SLEEP_REASON_TIMEOUT, 0);
            } else {
                power.getClass().getMethod("wakeUp", long.class, int.class, String.class, String.class)
                        .invoke(power, now, WAKE_REASON_APPLICATION, "bg-rest", "com.android.shell");
                Object wm = service("window", "android.view.IWindowManager");
                int user = (Integer) android.app.ActivityManager.class.getMethod("getCurrentUser").invoke(null);
                boolean secure = (Boolean) wm.getClass().getMethod("isKeyguardSecure", int.class).invoke(wm, user);
                if (!secure) {
                    Class<?> cb = Class.forName("com.android.internal.policy.IKeyguardDismissCallback");
                    wm.getClass().getMethod("dismissKeyguard", cb, CharSequence.class).invoke(wm, null, null);
                }
                Log.i(TAG, "rest: keyguard secure=" + secure);
            }
            Log.i(TAG, "rest: " + (sleep ? "sleep" : "wake") + " done in " + (SystemClock.uptimeMillis() - now) + " ms");
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "rest: " + (sleep ? "sleep" : "wake") + " failed: " + e
                    + (e.getCause() != null ? " cause " + e.getCause() : ""));
        }
    }

    private static final String HOLD_ID = "rh-sound-hold";
    private static final android.os.Binder holdToken = new android.os.Binder();   // the focus ends with this process

    private static final HeldSessions<android.media.session.MediaSession.Token> heldSessions = new HeldSessions<>();

    /** ro.rh.sound=1: the media sessions that play are paused while the app is not on the screen. The audio focus alone is not enough: Google's
     *  audio service keeps one focus owner per app, so a second tab of the browser is never told. Returns how many were told. */
    private static int tellSessions(boolean hold) {
        int told = 0;
        Exception failed;
        try {
            java.util.List<?> all;
            if (hold) {
                Object sessions = service("media_session", "android.media.session.ISessionManager");
                all = (java.util.List<?>) sessions.getClass().getMethod("getSessions", android.content.ComponentName.class, int.class, String.class)
                        .invoke(sessions, null, -1 /* every user */, null);
            } else {
                all = heldSessions.back();
            }
            told = heldSessions.each(all, o -> {
                android.media.session.MediaSession.Token token = (android.media.session.MediaSession.Token) o;
                Object control = token.getClass().getMethod("getBinder").invoke(token);
                android.media.session.PlaybackState now = (android.media.session.PlaybackState)
                        control.getClass().getMethod("getPlaybackState").invoke(control);
                boolean plays = now != null && now.isActive();
                if (hold ? !heldSessions.hold(token, plays)
                        : !plays && (now == null || now.getState() != android.media.session.PlaybackState.STATE_PAUSED)) return false;
                control.getClass().getMethod(hold ? "pause" : "play", String.class).invoke(control, "android");
                return true;
            });
            failed = heldSessions.failed;
        } catch (ReflectiveOperationException | RuntimeException e) {
            failed = e;
        }
        if (failed != null) Log.w(TAG, "sound: media sessions: " + failed + (failed.getCause() != null ? " cause " + failed.getCause() : ""));
        return told;
    }

    private static final int FIRST_LOOK_MS = 100, LOOK_MS = 150, LOOKS = 40;
    private static int holds;   // guarded by heldSessions; a look of an earlier hold does nothing

    /** The browser has one media session for all its tabs. It stands for the tab that last reported something, and one that just plays on reports
     *  nothing. But when the app is left the sound falters and every playing tab reports it, 0.4 to 0.6 s later; the session shows each for half
     *  a second. So it is looked at early and often, until nothing played for almost 2 s, at most 6 s. The first look comes a little after the
     *  audio focus: a tab that the focus has paused goes on by itself, of those that were told to pause only the last one can be told to go on. */
    private static void lookOn(int mine) {
        int told = 0, looks = 0;
        while (looks < LOOKS) {
            android.os.SystemClock.sleep(looks == 0 ? FIRST_LOOK_MS : LOOK_MS);
            synchronized (heldSessions) {
                if (mine != holds) break;
                looks++;
                int n = tellSessions(true);
                told += n;
                if (heldSessions.settled(n)) break;
            }
        }
        Log.i(TAG, "sound: hold: told media sessions " + told + " times in " + looks + " looks");
    }

    /** ro.rh.sound=1: the host activity was left (hold) or came back. As for a phone call the audio focus is taken for a
     *  while: players pause, and those that were playing go on when it is given back. */
    private static void handleHold(boolean hold) {
        synchronized (heldSessions) {
            int mine = ++holds;
            holdFocus(hold);
            if (hold) {
                heldSessions.begin();
                Thread t = new Thread(() -> lookOn(mine), "rh-hold");
                t.setDaemon(true);
                t.start();
            } else {
                Log.i(TAG, "sound: go on: told media sessions " + tellSessions(false));
            }
        }
    }

    private static void holdFocus(boolean hold) {
        try {
            Object audio = service("audio", "android.media.IAudioService");
            Object media = new android.media.AudioAttributes.Builder().setUsage(android.media.AudioAttributes.USAGE_MEDIA).build();
            String self = android.os.Process.myUid() == 0 ? "root" : "com.android.shell";
            Class<?> b = android.os.IBinder.class, s = String.class, a = android.media.AudioAttributes.class;
            Class<?> listener = Class.forName("android.media.IAudioFocusDispatcher");
            Object r = hold
                    ? audio.getClass().getMethod("requestAudioFocus", a, int.class, b, listener, s, s, s, int.class,
                            Class.forName("android.media.audiopolicy.IAudioPolicyCallback"), int.class, b)
                            .invoke(audio, media, android.media.AudioManager.AUDIOFOCUS_GAIN_TRANSIENT, holdToken, null,
                                    HOLD_ID, self, null, 0, null, android.os.Build.VERSION.SDK_INT, null)
                    : audio.getClass().getMethod("abandonAudioFocus", listener, s, a, s, b)
                            .invoke(audio, null, HOLD_ID, media, self, null);
            Log.i(TAG, "sound: " + (hold ? "hold" : "go on") + " answered " + r);   // 1: granted
        } catch (ReflectiveOperationException | RuntimeException e) {
            Log.w(TAG, "sound: " + (hold ? "hold" : "go on") + " failed: " + e
                    + (e.getCause() != null ? " cause " + e.getCause() : ""));
        }
    }

    /** `--keys NAME`: read key records from the host app's abstract socket NAME (reconnecting) and inject them. */
    private static void keysMain(String name) throws Exception {
        byte[] rec = new byte[REC];
        ByteBuffer bb = ByteBuffer.wrap(rec).order(ByteOrder.LITTLE_ENDIAN);
        for (;;) {
            android.net.LocalSocket sock = new android.net.LocalSocket();
            try {
                sock.connect(new android.net.LocalSocketAddress(name, android.net.LocalSocketAddress.Namespace.ABSTRACT));
                Log.i(TAG, "key injector connected to @" + name);
                DataInputStream din = new DataInputStream(sock.getInputStream());
                for (;;) {
                    din.readFully(rec);
                    bb.rewind();
                    int action = bb.getInt();
                    int keyCode = bb.getInt();
                    float repeat = bb.getFloat(), scan = bb.getFloat(), flags = bb.getFloat();
                    int meta = bb.getInt();
                    long tNs = bb.getLong();
                    if ((action & ~0xff) == KEY_RECORD)
                        handleKey(action & 0xff, keyCode, (int) repeat, (int) scan, (int) flags, meta, tNs);
                    else if ((action & ~0xff) == MouseInjector.RECORD)
                        MouseInjector.handle(action & 0xff, keyCode, repeat, scan, flags, meta, tNs);
                    else if ((action & ~0xff) == REST_RECORD)
                        if ((action & 4) != 0) RhNetAgent.network((action & 1) == 0);
                        else if ((action & 2) != 0) handleHold((action & 1) != 0); else handleRest((action & 0xff) == 1);
                }
            } catch (java.io.IOException e) {
                Log.i(TAG, "key socket @" + name + ": " + e.getMessage() + "; retrying");
            } finally {
                MouseInjector.gone();
                try { sock.close(); } catch (java.io.IOException ignored) { }
            }
            Thread.sleep(1000);
        }
    }

    /**
     * `--imewatch NAME CAPMS` (key hold, ro.rh.key_hold): follow the framework's ImeTracker log (every app and
     * system_server log one line per IME show/hide phase, keyed by "pkg:token") and tell the host key server NAME to
     * hold host keys while the keyboard is on its way (ImeShows): 'H' + u32 cap ms (little endian) for a request to show it, 'R'
     * when none is open any more. The host also releases at the cap on its own.
     */
    private static void imeWatch(String name, long capMs, boolean stdin) throws Exception {
        for (;;) {
            android.net.LocalSocket sock = new android.net.LocalSocket();
            Process logcat = null;
            LogdReader logd = null;
            try {
                sock.connect(new android.net.LocalSocketAddress(name, android.net.LocalSocketAddress.Namespace.ABSTRACT));
                java.io.OutputStream out = sock.getOutputStream();
                Log.i(TAG, "ime watcher connected to @" + name + " cap " + capMs + " ms");
                // Test seam: `-` reads ImeTracker lines (raw format) from stdin instead of the log.
                java.io.BufferedReader in = null;
                if (merged) {
                    logd = new LogdReader("ImeTracker");
                } else {
                    if (!stdin) logcat = new ProcessBuilder("logcat", "-T", "1", "-v", "raw", "-s", "ImeTracker:I").start();
                    in = new java.io.BufferedReader(new java.io.InputStreamReader(
                            stdin ? System.in : logcat.getInputStream()));
                }
                ImeShows shows = new ImeShows(capMs);
                boolean holding = false;
                byte[] h = new byte[5];
                h[0] = 'H';
                for (String line; (line = logd != null ? logd.next() : in.readLine()) != null; ) {
                    char what = shows.line(line, SystemClock.uptimeMillis());
                    if (what == 0) continue;
                    ByteBuffer.wrap(h, 1, 4).order(ByteOrder.LITTLE_ENDIAN).putInt((int) shows.holdMs);
                    if (what == 'H') out.write(h); else out.write('R');
                    out.flush();
                    if (holding != (what == 'H')) Log.i(TAG, "ime watcher: " + (what == 'H' ? "hold for " : "release after ") + line);
                    holding = what == 'H';
                }
                if (stdin) return;
            } catch (java.io.IOException e) {
                Log.i(TAG, "ime watcher @" + name + ": " + e.getMessage() + "; retrying");
            } finally {
                if (logcat != null) logcat.destroy();
                if (logd != null) logd.close();
                try { sock.close(); } catch (java.io.IOException ignored) { }
            }
            Thread.sleep(1000);
        }
    }

    /** What `logcat -T 1 -v raw -s TAG:I` does, without the process: read logd's reader socket (main, system, crash). */
    private static final class LogdReader {
        private final android.net.LocalSocket sock =
                new android.net.LocalSocket(android.net.LocalSocket.SOCKET_SEQPACKET);
        private final InputStream in;
        private final byte[] tag;
        private final byte[] buf = new byte[8192];  // one packet = one entry, at most 5 KB (LOGGER_ENTRY_MAX_LEN)

        LogdReader(String name) throws java.io.IOException {
            tag = (name + "\0").getBytes(java.nio.charset.StandardCharsets.US_ASCII);
            sock.connect(new android.net.LocalSocketAddress("logdr", android.net.LocalSocketAddress.Namespace.RESERVED));
            sock.getOutputStream().write("stream lids=0,3,4 tail=1".getBytes(java.nio.charset.StandardCharsets.US_ASCII));
            in = sock.getInputStream();
        }

        /** The next message of the tag at level I or above; null when logd is gone. */
        String next() throws java.io.IOException {
            for (int n; (n = in.read(buf, 0, buf.length)) > 0; ) {
                // struct logger_entry: u16 len, u16 hdr_size, ...; then priority, tag\\0, message\\0
                int p = n < 4 ? n : (buf[2] & 0xff) | (buf[3] & 0xff) << 8;
                if (n < p + 1 + tag.length || buf[p] < Log.INFO) continue;
                int i = 0;
                while (i < tag.length && buf[p + 1 + i] == tag[i]) i++;
                if (i < tag.length) continue;
                int from = p + 1 + i, to = from;
                while (to < n && buf[to] != 0) to++;
                return new String(buf, from, to - from, java.nio.charset.StandardCharsets.UTF_8);
            }
            return null;
        }

        void close() {
            try { sock.close(); } catch (java.io.IOException ignored) { }
        }
    }

    /** True in the stand-ins process (ro.rh.standins_one=1): no child processes and no exit from here. */
    private static boolean merged;
    private static android.os.ParcelFileDescriptor touchListener;  // kept: a collected one closes the socket

    private interface Job { void run() throws Exception; }

    private static void thread(String name, boolean afterBoot, Job job) {
        Thread t = new Thread(() -> {
            try {
                while (afterBoot && !"1".equals(sysprop("sys.boot_completed"))) SystemClock.sleep(250);
                job.run();
                Log.e(TAG, name + " ended");
            } catch (Throwable e) {
                Log.e(TAG, name + " failed", e);
                System.err.println("rhstandins: " + name + " failed: " + e);
            }
        }, name);
        t.setDaemon(true);
        t.start();
    }

    private static String sysprop(String key) {
        try {
            return (String) Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, key);
        } catch (ReflectiveOperationException e) {
            return "";
        }
    }

    /**
     * CombinedStandins --one: the three input helpers as threads of the stand-ins process instead of three processes
     * (and the logcat child of the third). Touch records arrive on the init socket `rhtouch` from rh-graphics
     * (bridge.cpp connectInjectorLocked); keys and the IME watcher connect to the host app as before, after boot.
     */
    static void startThreads() throws Exception {
        merged = true;
        prepareMethods();
        thread("RhTouch", false, MotionInjector::serveTouch);
        thread("RhInputWarmup", false, MotionInjector::warmOnDesktop);
        thread("RhKeys", true, () -> keysMain("dev.iml1s.googlebook.rehostboot.keys"));
        String cap = System.getenv("RH_KEYHOLD");
        if (cap != null && !"0".equals(cap)) {
            thread("RhImeWatch", true, () -> imeWatch("dev.iml1s.googlebook.rehostboot.keyhold", Long.parseLong(cap), false));
        }
        System.err.println("rhstandins: input threads started, key hold cap " + cap);
    }

    private static void serveTouch() throws Exception {
        touchListener = android.os.ParcelFileDescriptor.adoptFd(Integer.parseInt(System.getenv("ANDROID_SOCKET_rhtouch")));
        android.net.LocalServerSocket server = new android.net.LocalServerSocket(touchListener.getFileDescriptor());
        for (;;) {
            try (android.net.LocalSocket s = server.accept()) {
                // Input injected here is trusted by the guest: only its own system uids may send it.
                int uid = s.getPeerCredentials().getUid();
                if (uid != 0 && uid != android.os.Process.SYSTEM_UID) {
                    Log.e(TAG, "touch socket: refused uid " + uid);
                    continue;
                }
                Log.i(TAG, "MotionInjector serving uid " + uid + " in pid " + android.os.Process.myPid());
                count = 0;
                pumpTouch(s.getInputStream());
            } catch (java.io.IOException e) {
                Log.w(TAG, "touch socket: " + e);
            }
        }
    }

    public static void main(String[] args) throws Exception {
        if ((args.length == 3 || args.length == 4) && "--imewatch".equals(args[0])) {
            imeWatch(args[1], Long.parseLong(args[2]), args.length == 4 && "-".equals(args[3]));
            return;
        }
        if (args.length == 2 && "--keys".equals(args[0])) {
            Log.i(TAG, "key injector started pid=" + android.os.Process.myPid());
            prepareMethods();
            keysMain(args[1]);
            return;
        }
        Log.i(TAG, "MotionInjector started pid=" + android.os.Process.myPid());
        // Wait for desktop focus before looking up the guest input service ahead of a touch.
        prepareMethods();
        Thread warmup = new Thread(MotionInjector::warmOnDesktop, "RhInputWarmup");
        warmup.setDaemon(true);
        warmup.start();
        pumpTouch(System.in);
    }

    private static void pumpTouch(InputStream in) throws java.io.IOException {
        DataInputStream din = new DataInputStream(in);
        byte[] rec = new byte[REC];
        ByteBuffer bb = ByteBuffer.wrap(rec).order(ByteOrder.LITTLE_ENDIAN);
        try {
            for (;;) {
                din.readFully(rec);
                bb.rewind();
                int action = bb.getInt();
                int packed = bb.getInt();
                float x = bb.getFloat(), y = bb.getFloat(), p = bb.getFloat();
                int source = bb.getInt();
                long tNs = bb.getLong();
                if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_UP) {
                    Log.i(TAG, "read action " + action + " event_ns=" + tNs + " read_ns=" + System.nanoTime());
                }
                handle(action, packed, x, y, p, source, tNs);
            }
        } catch (EOFException eof) {
            Log.i(TAG, "stdin closed; injected=" + injected + " failed=" + failed);
        }
    }
}
