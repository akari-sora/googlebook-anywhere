package dev.iml1s.rehost.ime;

import android.inputmethodservice.InputMethodService;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.KeyEvent;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;

/**
 * Pass-through guest IME (rehost-term; guest switch ro.rh.ime=rh, default off).
 *
 * Gboard sits in front of every key in every guest app (ViewRootImpl hands each key to the bound IME first); when it
 * is slow or stopped each key waits up to 2.5 s (AVD: 20 keys -> 20.7 s), and its self-raise on the first key moves
 * the window. This IME has no view and never handles a key: the IME round trip becomes one idle main-thread hop.
 * Text the user types on the HOST (the host's own IME: on-screen keyboard, CJK composition, voice) comes from the
 * host app (SlotMain ImeBridge) over the abstract socket "dev.iml1s.googlebook.rehostboot.ime" and is committed into
 * the current guest editor; show / hide requests go back so the host raises or drops its own keyboard.
 * Host -> guest records: u8 op, u32 length (big-endian), payload. 'C' commit text, 'P' composing text,
 * 'F' finish composing, 'D' delete surrounding (payload: u32 before, u32 after), 'K' key event from the host IME
 * (u32 action, keycode, meta; ordered after the text). Guest -> host: u8 'S' show / 'H' hide.
 */
public final class RhIme extends InputMethodService {
    private static final String TAG = "RhIme";
    private static final String HOST = "dev.iml1s.googlebook.rehostboot.ime";
    private final Handler main = new Handler(Looper.getMainLooper());
    private volatile OutputStream toHost;
    private volatile boolean running = true;

    @Override public void onCreate() {
        super.onCreate();
        Thread t = new Thread(this::hostLoop, "RhImeHost");
        t.setDaemon(true);
        t.start();
        Log.i(TAG, "rehost IME up");
    }

    @Override public void onDestroy() {
        running = false;
        super.onDestroy();
    }

    // No UI at all: nothing to inflate, nothing to move.
    @Override public boolean onEvaluateInputViewShown() { return false; }
    @Override public boolean onEvaluateFullscreenMode() { return false; }

    // Every key goes back to the app untouched, at once.
    @Override public boolean onKeyDown(int keyCode, KeyEvent event) { return false; }
    @Override public boolean onKeyUp(int keyCode, KeyEvent event) { return false; }
    @Override public boolean onKeyLongPress(int keyCode, KeyEvent event) { return false; }
    @Override public boolean onKeyMultiple(int keyCode, int count, KeyEvent event) { return false; }

    // The guest wants a keyboard (a tap in an editor): ask the host to raise its own; never show ours.
    // With a guest hardware keyboard (ro.rh.term_hwkbd) nothing is raised unless forced, like a laptop.
    @Override public boolean onShowInputRequested(int flags, boolean configChange) {
        EditorInfo info = getCurrentInputEditorInfo();
        android.content.res.Configuration c = getResources().getConfiguration();
        boolean hardware = c.keyboard != android.content.res.Configuration.KEYBOARD_NOKEYS
                && c.hardKeyboardHidden != android.content.res.Configuration.HARDKEYBOARDHIDDEN_YES;
        boolean forced = (flags & android.view.inputmethod.InputMethod.SHOW_FORCED) != 0;
        if (info != null && info.inputType != EditorInfo.TYPE_NULL && (!hardware || forced)) send('S');
        return false;
    }

    @Override public void hideWindow() {
        send('H');
        super.hideWindow();
    }

    @Override public void onFinishInput() {
        super.onFinishInput();
        send('H');
    }

    @Override public void requestHideSelf(int flags) {
        send('H');
        super.requestHideSelf(flags);
    }

    private void send(int op) {
        OutputStream out = toHost;
        if (out == null) return;
        try {
            synchronized (this) { out.write(op); out.flush(); }
        } catch (IOException e) {
            toHost = null;
        }
    }

    private void apply(int op, byte[] payload) {
        InputConnection ic = getCurrentInputConnection();
        if (ic == null) return;
        switch (op) {
            case 'C': ic.commitText(new String(payload, StandardCharsets.UTF_8), 1); break;
            case 'P': ic.setComposingText(new String(payload, StandardCharsets.UTF_8), 1); break;
            case 'F': ic.finishComposingText(); break;
            case 'K':
                if (payload.length == 12) {
                    int action = ((payload[0] & 0xff) << 24) | ((payload[1] & 0xff) << 16) | ((payload[2] & 0xff) << 8) | (payload[3] & 0xff);
                    int code = ((payload[4] & 0xff) << 24) | ((payload[5] & 0xff) << 16) | ((payload[6] & 0xff) << 8) | (payload[7] & 0xff);
                    int meta = ((payload[8] & 0xff) << 24) | ((payload[9] & 0xff) << 16) | ((payload[10] & 0xff) << 8) | (payload[11] & 0xff);
                    long now = android.os.SystemClock.uptimeMillis();
                    ic.sendKeyEvent(new KeyEvent(now, now, action, code, 0, meta, android.view.KeyCharacterMap.VIRTUAL_KEYBOARD, 0,
                            KeyEvent.FLAG_SOFT_KEYBOARD | KeyEvent.FLAG_KEEP_TOUCH_MODE));
                }
                break;
            case 'D':
                if (payload.length == 8) {
                    int before = ((payload[0] & 0xff) << 24) | ((payload[1] & 0xff) << 16) | ((payload[2] & 0xff) << 8) | (payload[3] & 0xff);
                    int after = ((payload[4] & 0xff) << 24) | ((payload[5] & 0xff) << 16) | ((payload[6] & 0xff) << 8) | (payload[7] & 0xff);
                    ic.deleteSurroundingText(before, after);
                }
                break;
            default: break;
        }
    }

    private void hostLoop() {
        while (running) {
            LocalSocket socket = new LocalSocket();
            try {
                socket.connect(new LocalSocketAddress(HOST, LocalSocketAddress.Namespace.ABSTRACT));
                toHost = socket.getOutputStream();
                Log.i(TAG, "host text channel connected");
                DataInputStream in = new DataInputStream(socket.getInputStream());
                for (;;) {
                    int op = in.readUnsignedByte();
                    int n = in.readInt();
                    if (n < 0 || n > (1 << 20)) throw new IOException("bad length " + n);
                    byte[] payload = new byte[n];
                    in.readFully(payload);
                    main.post(() -> apply(op, payload));
                }
            } catch (IOException e) {
                toHost = null;
            } finally {
                try { socket.close(); } catch (IOException ignored) { }
            }
            try { Thread.sleep(2000); } catch (InterruptedException e) { return; }
        }
    }
}
