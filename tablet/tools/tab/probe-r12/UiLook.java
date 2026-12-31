import android.app.UiAutomation;
import android.graphics.Rect;
import android.os.SystemClock;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import java.util.ArrayList;
import java.util.List;

/** One look at the windows for the readers of the screen (UiDump, UiWait): which there are, and their contents' first nodes. UiWhole says what a look is worth. */
final class UiLook {
    final List<AccessibilityNodeInfo> roots = new ArrayList<>();
    final StringBuilder list = new StringBuilder(), types = new StringBuilder();
    int windows, empty;     // empty = gives no content although it should
    boolean app, asked;
    final long at;             // when Android gave the list; the contents may take longer

    /** pkg = the program whose window has to be there, or null. */
    UiLook(UiAutomation ua, String pkg) {
        ua.clearCache();     // else the second look may be answered from what the first one left here
        List<AccessibilityWindowInfo> wins = ua.getWindows();
        at = SystemClock.uptimeMillis();
        asked = pkg == null;
        if (wins == null) return;
        Rect r = new Rect();
        for (AccessibilityWindowInfo w : wins) {
            AccessibilityNodeInfo root = w.getRoot();
            windows++;
            if (root != null) roots.add(root);
            // The caption bar of a window in desktop mode is in the list as a window of its own and never gives content:
            // in 36 watches of 2.5 to 4 s each it did not once (emulator). It is named in the list, not waited for.
            else if (w.getType() != AccessibilityWindowInfo.TYPE_WINDOW_CONTROL) empty++;
            app |= w.getType() == AccessibilityWindowInfo.TYPE_APPLICATION;
            asked |= root != null && root.getPackageName() != null && pkg != null && pkg.contentEquals(root.getPackageName());
            types.append(w.getType());
            w.getBoundsInScreen(r);
            list.append(' ').append(w.getId()).append('/').append(w.getType()).append('/')
                    .append(root == null ? "no-content" : root.getPackageName()).append('/').append(r.toShortString());
        }
    }

    boolean whole(UiWhole rule) {
        return rule.look(list.toString(), windows, empty, app, asked, at);
    }
}
