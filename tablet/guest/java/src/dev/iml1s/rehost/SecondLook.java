package dev.iml1s.rehost;

import java.util.HashMap;
import java.util.Map;
import java.util.function.Consumer;

/**
 * In a removal Android asks vold last for the user's storage to go, and that starts our clean-up (tune ro.rh.user_folders=1). It does not ask when
 * its own deletion before that fails, and one program of the user that still writes is enough for it: his folders then stayed until the next
 * start. What it always does first is to have his storage keys thrown away. So from then on we look a few times ourselves until the clean-up is
 * through; if it never is, the next start goes on.
 *
 * One lock for these looks and for the clean-up that Android asks for: when somebody new is made with the number, Android's first call for him
 * waits here until a deletion has ended, and ends the looks. test_second_look.py runs this without Android.
 */
final class SecondLook {
    interface CleanUp {
        /** Asks first whether the user is gone, then deletes. Returns whether all is done. */
        boolean done(int user);
    }

    private final Map<Integer, Object> due = new HashMap<>();

    /** The user's storage keys go. When all looks were in vain, that is said once. */
    synchronized void start(int user, int times, long apart, CleanUp cleanUp, Consumer<String> say) {
        Object mine = new Object();
        due.put(user, mine);
        Thread looks = new Thread(() -> {
            int i = 0;
            while (i < times && look(user, mine, cleanUp, apart)) i++;
            if (i == times) say.accept("user " + user + ": not through after " + times + " looks, the next start goes on");
        }, "rh-user-" + user);
        looks.setDaemon(true);
        looks.start();
    }

    /** Returns whether one more look is wanted. */
    private boolean look(int user, Object mine, CleanUp cleanUp, long apart) {
        try {
            Thread.sleep(apart);
        } catch (InterruptedException e) {
            return false;
        }
        synchronized (this) {
            return due.get(user) == mine && !cleanUp.done(user);
        }
    }

    /** All of his storage is gone, or somebody new is made with this number. */
    synchronized void end(int user) {
        due.remove(user);
    }
}
