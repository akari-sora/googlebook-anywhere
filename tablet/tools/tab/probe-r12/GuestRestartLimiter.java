package dev.iml1s.googlebook.rehostboot;

import java.util.ArrayDeque;

/** At most {@code max} guest restarts in any {@code windowMs}: a service that keeps dying must not loop for ever. */
final class GuestRestartLimiter {
    private final int max;
    private final long windowMs;
    private final ArrayDeque<Long> at = new ArrayDeque<>();

    GuestRestartLimiter(int max, long windowMs) {
        this.max = max;
        this.windowMs = windowMs;
    }

    /** The user asked for another try. */
    synchronized void clear() {
        at.clear();
    }

    synchronized boolean allow(long nowMs) {
        while (!at.isEmpty() && nowMs - at.peekFirst() >= windowMs) at.removeFirst();
        if (at.size() >= max) return false;
        at.addLast(nowMs);
        return true;
    }
}
