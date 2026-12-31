package dev.iml1s.rehost;

import android.util.Log;
import android.view.InputDevice;
import android.view.MotionEvent;
import java.lang.reflect.Method;

/**
 * ro.rh.mouse=1: the tablet's mouse in the guest, told as the framework's own mouse driver tells it: source and tool "mouse", the
 * buttons that are held, the one that was pressed or released, both axes of the wheel, and moves without a press.
 *
 * It comes over the key socket (MotionInjector.keysMain) as a 32-byte record of its own type, little-endian, written by
 * presentMouse in sf_present_r12.cpp: int32 0x3000 | action; int32 the held buttons | the button of a press or release << 8 | the
 * wheel's horizontal axis in 1/256 notches << 16 (signed); float x, float y, float the wheel's vertical axis; int32 the keyboard's meta
 * state; int64 event time in ns. The app sends at most one move and one turn of the wheel in a frame (MouseJoin).
 */
final class MouseInjector {
    private static final String TAG = "RhMotion";
    static final int RECORD = 0x3000;

    private static final MotionEvent.PointerProperties[] who = {new MotionEvent.PointerProperties()};
    private static final MotionEvent.PointerCoords[] where = {new MotionEvent.PointerCoords()};
    private static Method setActionButton;
    private static boolean pressed, hovering;   // what the guest was told last
    private static int held;
    private static long downMs;
    private static final long NONE = Long.MIN_VALUE, LATE_MS = 100;
    private static long touchMs = NONE;         // a finger's touch is under way since then

    /** Right before the first event of a finger's touch, on its thread. The app has told the mouse to leave, but that comes over another
     *  socket and thread: behind the touch's first event Android takes it for the touch's end, and the finger does nothing (seen, 4 of 45
     *  touches). So the mouse leaves here, and what the app sent before the touch and comes behind this is dropped. No longer than LATE_MS:
     *  a touch whose end got lost must not keep the mouse out. */
    static synchronized void touch(long t) {
        if (pressed || hovering) Log.i(TAG, "mouse: left at a finger's touch");     // the app's own word was not here yet
        gone(t);
        touchMs = t;
    }

    static synchronized void touchOver() { touchMs = NONE; }

    static synchronized void handle(int action, int packed, float x, float y, float v, int meta, long timeNs) {
        int buttons = packed & 0x1f, button = packed >> 8 & 0x1f;       // the five a mouse has, one at a time for a press or release
        if (Integer.bitCount(button) > 1) button = 0;
        v = Float.isFinite(v) ? Math.max(-128f, Math.min(128f, v)) : 0;
        long now = android.os.SystemClock.uptimeMillis(), t = timeNs / 1_000_000L;
        if (t <= touchMs + LATE_MS) return;
        if (t <= 0 || Math.abs(now - t) > 1000) t = now;
        if (Float.isFinite(x) && Float.isFinite(y)) {
            where[0].x = x;
            where[0].y = y;
        } else if (action == MotionEvent.ACTION_DOWN) return;       // all others at the last place: a release has to arrive
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                cancel(t, meta);
                pressed = true;
                hovering = false;
                downMs = t;
                DragEnd.mouse.taken(x, y);
                pressed = emit(t, action, buttons, 0, meta, 0, 0);     // refused: it was no press, so the next one is a whole one
                break;
            case MotionEvent.ACTION_BUTTON_PRESS:
                if (!pressed || button == 0 || (held & button) != 0) break;
                held |= button;
                emit(t, action, buttons, button, meta, 0, 0);
                break;
            case MotionEvent.ACTION_BUTTON_RELEASE:
                if ((held & button) == 0) break;
                held &= ~button;
                emit(t, action, buttons, button, meta, 0, 0);
                break;
            case MotionEvent.ACTION_MOVE:
                if (!pressed) break;
                DragEnd.mouse.moved(where[0].x, where[0].y);
                emit(t, action, buttons, 0, meta, 0, 0);
                break;
            case MotionEvent.ACTION_CANCEL:
                cancel(t, meta);
                break;
            case MotionEvent.ACTION_UP:
                if (!pressed) break;
                where[0].x = DragEnd.mouse.letGo(where[0].x, where[0].y);
                letGo(t, meta);
                pressed = false;
                emit(t, action, 0, 0, meta, 0, 0);
                break;
            case MotionEvent.ACTION_HOVER_MOVE:
                if (pressed) break;
                if (emit(t, action, buttons, 0, meta, 0, 0)) hovering = true;
                break;
            case MotionEvent.ACTION_HOVER_EXIT:
                if (!hovering) break;
                hovering = false;
                emit(t, action, 0, 0, meta, 0, 0);
                break;
            case MotionEvent.ACTION_SCROLL:
                emit(t, action, buttons, 0, meta, v, (packed >> 16) / 256f);
                break;
            default:
                break;
        }
    }

    /** The app has ended or closed the socket: a press is taken back, so nothing is clicked or dropped by it. */
    static synchronized void gone() { gone(android.os.SystemClock.uptimeMillis()); }

    private static void gone(long t) {
        cancel(t, 0);
        if (hovering) emit(t, MotionEvent.ACTION_HOVER_EXIT, 0, 0, 0, 0, 0);
        hovering = false;
    }

    private static void cancel(long t, int meta) {
        if (!pressed) return;
        pressed = false;
        held = 0;        // no release of the buttons: Chrome clicks at it, whatever comes behind it
        emit(t, MotionEvent.ACTION_CANCEL, 0, 0, meta, 0, 0);
    }

    private static void letGo(long t, int meta) {
        while (held != 0) {
            int button = Integer.lowestOneBit(held);
            held &= ~button;
            emit(t, MotionEvent.ACTION_BUTTON_RELEASE, held, button, meta, 0, 0);
        }
    }

    private static boolean emit(long t, int action, int buttons, int button, int meta, float v, float h) {
        who[0].id = 0;
        who[0].toolType = MotionEvent.TOOL_TYPE_MOUSE;
        where[0].pressure = pressed ? 1 : 0;
        where[0].setAxisValue(MotionEvent.AXIS_VSCROLL, v);
        where[0].setAxisValue(MotionEvent.AXIS_HSCROLL, h);
        boolean ofPress = pressed || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL;
        boolean accepted = false;
        try {
            MotionEvent ev = MotionEvent.obtain(ofPress ? downMs : t, t, action, 1, who, where, meta, buttons, 1, 1,
                    0 /* deviceId */, 0, InputDevice.SOURCE_MOUSE, 0);
            if (button != 0) {
                if (setActionButton == null) setActionButton = MotionEvent.class.getMethod("setActionButton", int.class);
                setActionButton.invoke(ev, button);
            }
            accepted = MotionInjector.injectOther(ev);
            ev.recycle();
            // Never the place, and no line for a move: only that a press came and went.
            if (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL)
                Log.i(TAG, "mouse action " + action + " buttons " + buttons + " accepted=" + accepted);
        } catch (ReflectiveOperationException | RuntimeException e) {     // the keyboard comes over the same thread and goes on
            Log.w(TAG, "a mouse event could not be made", e);
        }
        return accepted;
    }

    private MouseInjector() {}
}
