package dev.iml1s.rehost;

import java.util.ArrayList;
import java.util.List;

/** ro.rh.sound=1: which media sessions are paused when the host activity is left, and which of them go on when it is back:
 *  those that played, never one the user had paused. Pure decisions; T is a session's token. */
final class HeldSessions<T> {
    interface Step<S> {
        /** true: this session was told. */
        boolean tell(S session) throws ReflectiveOperationException;
    }

    static final int QUIET = 12;
    private int quiet;
    private final List<T> paused = new ArrayList<>();
    Exception failed;   // of the last one that could not be told

    /** One try for each session: one that has just died must not keep the ones after it from being told. How many were told. */
    <S> int each(List<S> sessions, Step<S> step) {
        int told = 0;
        failed = null;
        for (S s : sessions) {
            try {
                if (step.tell(s)) told++;
            } catch (ReflectiveOperationException | RuntimeException e) {
                failed = e;
            }
        }
        return told;
    }

    /** A new hold looks its full number of times, also when the one before it was not followed by a return. */
    void begin() {
        quiet = 0;
    }

    /** true: pause it now. A session that plays again after it was paused stands for the browser's next tab: paused again. */
    boolean hold(T session, boolean plays) {
        if (plays && !paused.contains(session)) paused.add(session);
        return plays;
    }

    /** Whether to look again: after this many looks in a row in which nothing played, nothing will. */
    boolean settled(int told) {
        quiet = told == 0 ? quiet + 1 : 0;
        return quiet >= QUIET;
    }

    /** Those that may go on, each told once. The caller leaves out one that was stopped meanwhile. */
    List<T> back() {
        List<T> all = new ArrayList<>(paused);
        paused.clear();
        return all;
    }
}
