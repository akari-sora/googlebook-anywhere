package dev.iml1s.rehost;

import java.util.HashMap;

/** Is a keyboard on its way? Follows the lines of the framework's ImeTracker ("pkg:token: onRequestShow at ORIGIN_CLIENT reason ...", then
 *  onShown, onFailed, onCancelled, onHidden or onTimeout with the same token). MotionInjector.imeWatch passes the answer to the host, which
 *  keeps typed keys back in the meantime (key hold, sf_present_r12.cpp). */
final class ImeShows {
    /** With the keyboard up only the field changes. The keyboard has the new one after 0.1 s at most, but the request (ATTACH_NEW_INPUT) mostly
     *  ends only when the keyboard goes away. */
    static final long NEW_FIELD_MS = 300;
    private final long capMs;
    /** After an 'H': how long to keep keys back at most. */
    long holdMs;
    private final HashMap<String, Long> open = new HashMap<>();
    private boolean holding, shown;

    ImeShows(long capMs) { this.capMs = capMs; }

    /** One line of the log. 'H': keep keys back, 'R': let them go, 0: nothing to say. Requests older than the cap do not count any more. */
    char line(String line, long nowMs) {
        int c = line.indexOf(": ");
        if (c <= 0) return 0;
        String token = line.substring(0, c), event = line.substring(c + 2);
        open.values().removeIf(t -> nowMs - t > capMs);
        if (event.startsWith("onRequestShow")) {
            // The window manager logs this one whenever it hands out the control of the keyboard, also for a mere `dumpsys window`, and mostly
            // nothing ever ends it. With the keyboard up nothing is on its way.
            if (shown && event.contains("reason CONTROLS_CHANGED")) return 0;
            open.put(token, nowMs);
            holdMs = shown ? Math.min(capMs, NEW_FIELD_MS) : capMs;
            holding = true;
            return 'H';
        }
        if (event.startsWith("onShown")) {
            shown = true;
            open.clear();       // it is up, whoever else asked for it: some of those requests never end
        } else if (event.startsWith("onRequestHide")) {
            shown = false;      // from here on it may be gone: not every hide says onHidden
        } else if (event.startsWith("onHidden") || event.startsWith("onFailed") || event.startsWith("onCancelled") || event.startsWith("onTimeout")) {
            open.remove(token);
        }
        if (!holding || !open.isEmpty()) return 0;
        holding = false;
        return 'R';
    }
}
