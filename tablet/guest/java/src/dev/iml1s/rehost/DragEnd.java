package dev.iml1s.rehost;

import android.app.ActivityManager.RunningTaskInfo;
import android.app.IActivityTaskManager;
import android.app.TaskInfo;
import android.graphics.Rect;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.util.Log;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;

/**
 * switch ro.rh.drag_end=1: a full-size window that is pulled down and put back where it was taken stays on the screen.
 *
 * Android's window shell (SystemUI, MultiDisplayVeiledResizeTaskPositioner) gives such a window its smaller size at the first step of the drag, moves
 * a copy with the finger and puts the window itself outside the screen. Only the change of its place, asked for when it is let go, brings it back.
 * Let go in the same column and not lower there is no change, because the top edge cannot go above the status bar: Android drops the request and the
 * window stays outside. The shell is Google's file, so the end of such a drag is told a little beside its place.
 * A finger's drag that the tablet takes back (ACTION_CANCEL) ends for the shell just as one that is let go.
 * A stroke inside a full-size app that ends where it began is not touched: its window still has its full size.
 */
final class DragEnd {
    static final DragEnd finger = new DragEnd(), mouse = new DragEnd();

    private static final int BESIDE = 3;    // pixels to the right: seen on an emulator, let go there the window was on the screen 3 of 3 times
    private static final int BARS = 200;    // status bar and title bar of a full-size window end at 123, at Android's largest display size at 185
    private static final int FAR = 8;       // a drag begins for the shell at 8 dp, for the mouse too; that is more than 8 pixels at every display size
    private static final boolean ON = "1".equals(value("ro.rh.drag_end"));
    static final int ASK_MS = askMs(value("ro.rh.drag_end_ask_ms"));    // Android can be busy when it is asked, and touch, mouse and keys wait here meanwhile

    private float x0, y0;
    private boolean bar, drag;

    private static String value(String name) {
        try {
            return (String) Class.forName("android.os.SystemProperties").getMethod("get", String.class).invoke(null, name);
        } catch (ReflectiveOperationException e) {
            return "";
        }
    }

    /** 1 to 500 ms; anything else is 100. */
    private static int askMs(String v) { return v.matches("[1-9][0-9]{0,2}") && Integer.parseInt(v) <= 500 ? Integer.parseInt(v) : 100; }

    void taken(float x, float y) {
        x0 = x;
        y0 = y;
        bar = ON && y < BARS;
        drag = false;
    }

    void moved(float x, float y) { drag |= Math.hypot(x - x0, y - y0) > FAR; }

    /** A second finger came: no window is pulled. */
    void never() { bar = false; }

    /** Let go or taken back at x, y: the x to tell. */
    float letGo(float x, float y) {
        boolean gone = bar && drag && Math.abs(x - x0) < 1 && y - y0 < 1;
        bar = false;
        if (!gone) return x;
        boolean wide = false;
        long t = SystemClock.uptimeMillis();
        try {
            FutureTask<Boolean> ask = new FutureTask<>(DragEnd::wide);
            new Thread(ask, "rh-drag-end").start();
            wide = ask.get(ASK_MS, TimeUnit.MILLISECONDS);
        } catch (Exception e) {
            Log.w("RhMotion", "the window in front was not read", e);
        }
        Log.i("RhMotion", "a drag ended where it began: " + (wide ? "the window has its full size, not touched" : "told " + BESIDE + " px beside it")
                + ", asked for " + (SystemClock.uptimeMillis() - t) + " ms");
        return wide ? x : x0 + BESIDE;
    }

    /** Whether the window in front, the one that was touched, is as wide as the screen. One that was pulled out of full size is smaller since the first step. */
    private static boolean wide() throws Exception {
        RunningTaskInfo t = IActivityTaskManager.Stub.asInterface(ServiceManager.checkService("activity_task")).getTasks(1, false, false, 0).get(0);
        Object config = TaskInfo.class.getField("configuration").get(t);
        Object window = config.getClass().getField("windowConfiguration").get(config);
        return width(window, "getBounds") >= width(window, "getMaxBounds");
    }

    private static int width(Object window, String of) throws ReflectiveOperationException {
        return ((Rect) window.getClass().getMethod(of).invoke(window)).width();
    }
}
