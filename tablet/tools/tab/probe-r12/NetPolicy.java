package dev.iml1s.googlebook.rehostboot;

/** ro.rh.net_renew=1: what the guest should hear about its network. Behind another app Android ends this app's connections after
 *  some seconds and lets no new one out, and it says so (onBlockedStatusChanged). Pure decisions; the caller sends next() until it
 *  is taken. Not from the time away: a connection that Android has not touched must not be cut. */
final class NetPolicy {
    static final int NEW = 0, GONE = 1, NOTHING = -1;
    private boolean blocked;
    private Object network;     // the last one that let the guest out
    private int owed = NOTHING;

    /** Android's word about the network in use: said for the first one, with every change, and for another one that took its place. */
    void word(Object now, boolean isBlocked) {
        if (isBlocked) {
            if (!blocked) owed = GONE;
        } else {
            if (blocked || network != null && !network.equals(now)) owed = NEW;     // also when the GONE before it never got out
            network = now;
        }
        blocked = isBlocked;
    }

    int next() { return owed; }

    void taken(int what) { if (owed == what) owed = NOTHING; }
}
