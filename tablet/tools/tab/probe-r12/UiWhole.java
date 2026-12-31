/**
 * When is a reading of the screen whole? Nothing of Android in here, so test_ui_whole.py tests it on a plain JVM.
 *
 * Android fills the window list step by step after a reader has connected, and a window can stand in it before it gives its
 * content. So one list says nothing about what is missing: it has to come twice, stay the same for a while, and every
 * window in it that has content has to give it. If that does not happen in time, there is no answer, and the caller is told so.
 */
final class UiWhole {
    /** How long the list has to stay the same. Measured on an emulator with ten windows: a list that was not complete yet stood for 89 ms at most. */
    static final long STILL_MS = 300;
    /** The same without any application window in the list: a login screen looks like that, and so does a list that is not complete yet. */
    static final long STILL_NO_APP_MS = 1000;
    static final long LIMIT_MS = 6000;

    private final long begin, limit;
    private String last;
    private long since, until;
    private int same;
    /** How many different lists were seen, and the longest time that one of them stood before another one came. */
    int lists;
    long stood;
    /** What was missing at the last look; empty when nothing was. */
    String missing = "no look at the window list";

    UiWhole(long begin, long limit) {
        this.begin = begin;
        this.limit = limit;
    }

    /** The same without a program that has to be there. */
    boolean look(String list, int windows, int empty, boolean app, long now) {
        return look(list, windows, empty, app, true, now);
    }

    /** One look: the list as text, how many windows it has, how many of them gave no content although they should, whether an application's window is among them, whether a window
     *  of the program that was asked for is (true if none was); now = when Android gave the list. */
    boolean look(String list, int windows, int empty, boolean app, boolean asked, long now) {
        begins(list, now);
        same++;
        if (windows == 0) missing = "no window in the list";
        else if (empty > 0) missing = empty + " of " + windows + " windows gave no content";
        else if (same < 2 || now - since < (app ? STILL_MS : STILL_NO_APP_MS)) missing = app ? "the window list did not stay the same" : "no application window in the list";
        else if (!asked) missing = "no window of the program that was asked for";
        else missing = "";
        return missing.isEmpty();
    }

    private void begins(String list, long now) {
        if (!list.equals(last)) {
            if (last != null) stood = Math.max(stood, until - since);
            last = list;
            since = now;
            same = 0;
            lists++;
        }
        until = now;
    }

    /** Time from the begin until the list of now came. */
    long settled() {
        return since - begin;
    }

    /** After the content was read: is the list still the one it was read from? If not, the count begins again. */
    boolean still(String list, long now) {
        boolean same0 = list.equals(last);
        begins(list, now);
        if (same0) return true;
        same = 1;
        missing = "the window list changed while the content was read";
        return false;
    }

    boolean over(long now) {
        return now - begin >= limit;
    }
}
