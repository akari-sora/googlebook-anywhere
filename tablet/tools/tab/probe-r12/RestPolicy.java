package dev.iml1s.googlebook.rehostboot;

/** ro.rh.bg_rest=1: when the guest should sleep or wake, from the host activity's stop and start. Pure decisions, the
 *  caller owns the clock and the sending: after stopped() call due() DELAY_MS later, then send next() until it is taken. */
final class RestPolicy {
    static final long DELAY_MS = 1000;  // a rotation or a quick app switch is over before this
    static final long RETRY_MS = 500;   // the injector is not connected (still starting, or restarting)
    static final int WAKE = 0, SLEEP = 1, NOTHING = -1;

    private boolean hostStopped, wantSleep;
    private boolean sentSleep;          // what the guest was last told
    private boolean wakeOwed;           // told to sleep since the last wake it took

    void stopped() { hostStopped = true; }

    void due() { if (hostStopped) wantSleep = true; }

    void started() { hostStopped = false; wantSleep = false; }

    /** SLEEP, WAKE or NOTHING to send now. */
    int next() {
        if (wantSleep) return sentSleep ? NOTHING : SLEEP;
        return wakeOwed ? WAKE : NOTHING;
    }

    void taken(int what) {
        sentSleep = what == SLEEP;
        wakeOwed = what == SLEEP;
    }
}
