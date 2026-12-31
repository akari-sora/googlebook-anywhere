package dev.iml1s.rehost;

import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Choreographer;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

/**
 * switch ro.rh.frame_step=1: SystemUI gets no two frames with the same time.
 *
 * The size animations of the quick settings stop for good when nothing changed since the frame before, also while they still move.
 * If that happens while the panel closes, it is gone, but its window stays, covers the desktop and takes every click. Android gives two
 * frames the same time in two ways:
 *
 * 1. A frame that starts more than a period late gets the time of the vsync it slipped to, and the next frame can be the one of that
 *    very vsync. The Choreographer drops a frame whose time lies before the last one and asks for the next vsync. So the last time is
 *    moved 1 ms ahead at the end of every frame, and a second frame with the same time is dropped as well. The work is put into the
 *    queue for the end of a frame without asking for a frame, so an idle screen stays idle.
 * 2. After a long wait for a buffer this Android gives the animations the time of one period before, but compares the real one,
 *    so 1. does not see the pair. guest_slot_r12.sh switches that off with Android's own property, for the whole guest: one process
 *    cannot, the field is a constant.
 */
final class FrameStep implements Runnable {
    private static final long AHEAD_NS = 1_000_000;

    private final Choreographer clock;
    private final Field last;
    private final Object lock, endOfFrame;
    private final Method add;

    /** Called before SystemUI's own main(), which makes the main looper; so a thread waits for that. */
    static void install() {
        Thread t = new Thread(() -> {
            try {
                while (Looper.getMainLooper() == null) Thread.sleep(5);
                new Handler(Looper.getMainLooper()).post(() -> {
                    try {
                        new FrameStep(Choreographer.getInstance()).again();
                        Log.i("RhFrameStep", "on");
                    } catch (ReflectiveOperationException | RuntimeException e) {
                        Log.w("RhFrameStep", "off, this Choreographer is another one: " + e);
                    }
                });
            } catch (InterruptedException ignored) {
            }
        }, "rh-frame-step");
        t.setDaemon(true);
        t.start();
    }

    FrameStep(Choreographer clock) throws ReflectiveOperationException {
        this.clock = clock;
        last = field("mLastFrameTimeNanos");
        lock = field("mLock").get(clock);
        Object[] queues = (Object[]) field("mCallbackQueues").get(clock);
        endOfFrame = queues[queues.length - 1];
        add = endOfFrame.getClass().getDeclaredMethod("addCallbackLocked", long.class, Object.class, Object.class);
        add.setAccessible(true);
    }

    private static Field field(String name) throws ReflectiveOperationException {
        Field f = Choreographer.class.getDeclaredField(name);
        f.setAccessible(true);
        return f;
    }

    void again() throws ReflectiveOperationException {
        synchronized (lock) {
            add.invoke(endOfFrame, 0L, this, null);
        }
    }

    @Override public void run() {
        try {
            last.setLong(clock, last.getLong(clock) + AHEAD_NS);
            again();
        } catch (ReflectiveOperationException e) {
            Log.w("RhFrameStep", "stopped: " + e);
        }
    }
}
