import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.graphics.Rect;
import android.os.SystemClock;
import android.view.accessibility.AccessibilityNodeInfo;
import android.view.accessibility.AccessibilityWindowInfo;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Persistent UiAutomation watcher for Chrome first-paint and URL-bar lookup.
 * Never writes files or dumps arbitrary page text; prints only JSON status/coords.
 *
 * What it finds it says at once. "Not found" it says only after one more reading of a whole screen (UiWhole), over a cleared copy of the tree: a list of
 * windows that is not complete yet, and a copy that stayed behind, both look like "it is not there". No whole reading in time = "not_whole" with the
 * reason, and exit code 4.
 */
public final class UiWait {
    private static final int MAX_NODES = 4000;
    private static final int MAX_DEPTH = 256;

    private static String esc(String s) {
        if (s == null) return "";
        return s.replace("\\", "\\\\").replace("\"", "\\\"").replace("\r", "\\r").replace("\n", "\\n");
    }

    private static List<AccessibilityNodeInfo> collectRoots(UiAutomation ua) {
        List<AccessibilityNodeInfo> roots = new ArrayList<>();
        try {
            List<AccessibilityWindowInfo> wins = ua.getWindows();
            if (wins != null) {
                for (AccessibilityWindowInfo w : wins) {
                    AccessibilityNodeInfo root = w.getRoot();
                    if (root != null) roots.add(root);
                }
            }
        } catch (Throwable ignored) {}
        if (roots.isEmpty()) {
            AccessibilityNodeInfo active = ua.getRootInActiveWindow();
            if (active != null) roots.add(active);
        }
        return roots;
    }

    /** Center of the last matched node (screen coordinates), for callers that tap it. */
    private static int matchX = -1, matchY = -1;

    private static String hit(AccessibilityNodeInfo node, String needle) {
        Rect r = new Rect();
        node.getBoundsInScreen(r);
        matchX = (r.left + r.right) / 2;
        matchY = (r.top + r.bottom) / 2;
        return needle;
    }

    private static String findTextMatch(AccessibilityNodeInfo node, String[] needlesLower, String[] needlesOrig, int depth, int[] count) {
        if (node == null || depth > MAX_DEPTH || count[0] >= MAX_NODES) return null;
        count[0]++;
        CharSequence t = node.getText();
        CharSequence d = node.getContentDescription();
        if (t != null) {
            String tl = t.toString().toLowerCase(Locale.US);
            for (int i = 0; i < needlesLower.length; i++) {
                if (tl.contains(needlesLower[i])) return hit(node, needlesOrig[i]);
            }
        }
        if (d != null) {
            String dl = d.toString().toLowerCase(Locale.US);
            for (int i = 0; i < needlesLower.length; i++) {
                if (dl.contains(needlesLower[i])) return hit(node, needlesOrig[i]);
            }
        }
        int childCount = node.getChildCount();
        for (int i = 0; i < childCount && count[0] < MAX_NODES; i++) {
            AccessibilityNodeInfo child = node.getChild(i);
            if (child != null) {
                String hit = findTextMatch(child, needlesLower, needlesOrig, depth + 1, count);
                if (hit != null) return hit;
            }
        }
        return null;
    }

    private static int[] findUrlBarCenter(AccessibilityNodeInfo node, int depth, int[] count) {
        if (node == null || depth > MAX_DEPTH || count[0] >= MAX_NODES) return null;
        count[0]++;
        String rid = node.getViewIdResourceName();
        CharSequence t = node.getText();
        CharSequence d = node.getContentDescription();
        boolean isUrlBar = "com.android.chrome:id/url_bar".equals(rid)
                || "com.android.chrome:id/search_box_text".equals(rid)
                || (t != null && t.toString().toLowerCase(Locale.US).contains("search or type web address"))
                || (d != null && d.toString().toLowerCase(Locale.US).contains("search or type web address"));
        if (isUrlBar) {
            Rect r = new Rect();
            node.getBoundsInScreen(r);
            if (r.right > r.left && r.bottom > r.top) {
                return new int[]{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
            }
        }
        int childCount = node.getChildCount();
        for (int i = 0; i < childCount && count[0] < MAX_NODES; i++) {
            AccessibilityNodeInfo child = node.getChild(i);
            if (child != null) {
                int[] hit = findUrlBarCenter(child, depth + 1, count);
                if (hit != null) return hit;
            }
        }
        return null;
    }

    private interface Search<T> {
        T in(AccessibilityNodeInfo root, int[] count);
    }

    /** What the last reading of the whole screen gave, asked only when nothing was found in time. */
    private static final class Last<T> {
        T hit;
        String missing;     // null = the screen was whole, and it is not on it
        final int[] count = new int[1];

        Last(UiAutomation ua, Search<T> search) throws InterruptedException {
            UiWhole whole = new UiWhole(SystemClock.uptimeMillis(), UiWhole.LIMIT_MS);
            while (true) {
                UiLook l = new UiLook(ua, null);
                boolean stood = l.whole(whole);
                count[0] = 0;
                for (AccessibilityNodeInfo root : l.roots) {
                    hit = search.in(root, count);
                    if (hit != null) return;
                }
                if (stood) {
                    UiLook after = new UiLook(ua, null);
                    if (whole.still(after.list.toString(), after.at)) {
                        missing = count[0] >= MAX_NODES ? "cut at " + MAX_NODES + " nodes" : null;
                        return;
                    }
                }
                missing = whole.missing;
                if (whole.over(SystemClock.uptimeMillis())) return;
                Thread.sleep(50);
            }
        }

        String said() {
            return missing == null ? ",\"whole\":true" : ",\"not_whole\":\"" + esc(missing) + "\"";
        }
    }

    public static void main(String[] args) {
        if (args.length < 2) {
            System.err.println("usage: UiWait wait-text <timeout_ms> <needle...> | find-urlbar <timeout_ms>");
            System.exit(2);
        }
        String mode = args[0];
        long timeoutMs = Long.parseLong(args[1]);
        Object wrapper = null;
        Class<?> wCls = null;
        int exitCode = 1;
        long t0 = System.nanoTime();
        try {
            wCls = Class.forName("com.android.uiautomator.core.UiAutomationShellWrapper");
            wrapper = wCls.getDeclaredConstructor().newInstance();
            wCls.getMethod("connect").invoke(wrapper);
            UiAutomation ua = (UiAutomation) wCls.getMethod("getUiAutomation").invoke(wrapper);
            AccessibilityServiceInfo info = ua.getServiceInfo();
            if (info != null) {
                info.flags |= AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS
                        | AccessibilityServiceInfo.FLAG_INCLUDE_NOT_IMPORTANT_VIEWS
                        | AccessibilityServiceInfo.FLAG_REQUEST_ENHANCED_WEB_ACCESSIBILITY;
                ua.setServiceInfo(info);
            }

            long deadlineNs = t0 + timeoutMs * 1_000_000L;
            if ("wait-text".equals(mode)) {
                if (args.length < 3) throw new IllegalArgumentException("needles required");
                String[] needlesOrig = new String[args.length - 2];
                String[] needlesLower = new String[args.length - 2];
                for (int i = 2; i < args.length; i++) {
                    needlesOrig[i - 2] = args[i];
                    needlesLower[i - 2] = args[i].toLowerCase(Locale.US);
                }
                int polls = 0;
                int maxNodes = 0;
                String matched = null;
                int matchedNodes = 0;
                while (true) {
                    polls++;
                    List<AccessibilityNodeInfo> roots = collectRoots(ua);
                    int[] count = new int[1];
                    for (AccessibilityNodeInfo root : roots) {
                        matched = findTextMatch(root, needlesLower, needlesOrig, 0, count);
                        if (matched != null) break;
                    }
                    if (count[0] > maxNodes) maxNodes = count[0];
                    if (matched != null) {
                        matchedNodes = count[0];
                        break;
                    }
                    if (System.nanoTime() >= deadlineNs) break;
                    Thread.sleep(50);
                }
                Last<String> last = null;
                if (matched == null) {
                    last = new Last<>(ua, (root, n) -> findTextMatch(root, needlesLower, needlesOrig, 0, n));
                    matched = last.hit;
                    matchedNodes = last.count[0];
                    maxNodes = Math.max(maxNodes, last.count[0]);
                }
                double elapsedMs = Math.round(((System.nanoTime() - t0) / 1_000_000.0) * 10.0) / 10.0;
                if (matched != null) {
                    System.out.printf(Locale.US,
                            "{\"found\":true,\"match\":\"%s\",\"elapsed_ms\":%.1f,\"polls\":%d,\"nodes\":%d,\"x\":%d,\"y\":%d}%n",
                            esc(matched), elapsedMs, polls, matchedNodes, matchX, matchY);
                    exitCode = 0;
                } else {
                    System.out.printf(Locale.US,
                            "{\"found\":false,\"elapsed_ms\":%.1f,\"polls\":%d,\"max_nodes\":%d%s}%n",
                            elapsedMs, polls, maxNodes, last.said());
                    exitCode = last.missing == null ? 1 : 4;
                }
            } else if ("find-urlbar".equals(mode)) {
                int polls = 0;
                int[] xy = null;
                while (true) {
                    polls++;
                    List<AccessibilityNodeInfo> roots = collectRoots(ua);
                    int[] count = new int[1];
                    for (AccessibilityNodeInfo root : roots) {
                        xy = findUrlBarCenter(root, 0, count);
                        if (xy != null) break;
                    }
                    if (xy != null || System.nanoTime() >= deadlineNs) break;
                    Thread.sleep(50);
                }
                Last<int[]> last = null;
                if (xy == null) {
                    last = new Last<>(ua, (root, n) -> findUrlBarCenter(root, 0, n));
                    xy = last.hit;
                }
                double elapsedMs = Math.round(((System.nanoTime() - t0) / 1_000_000.0) * 10.0) / 10.0;
                if (xy != null) {
                    System.out.printf(Locale.US,
                            "{\"found\":true,\"cx\":%d,\"cy\":%d,\"elapsed_ms\":%.1f,\"polls\":%d}%n",
                            xy[0], xy[1], elapsedMs, polls);
                    exitCode = 0;
                } else {
                    System.out.printf(Locale.US,
                            "{\"found\":false,\"elapsed_ms\":%.1f,\"polls\":%d%s}%n",
                            elapsedMs, polls, last.said());
                    exitCode = last.missing == null ? 1 : 4;
                }
            } else {
                System.err.println("Unknown mode: " + mode);
                exitCode = 2;
            }
        } catch (Throwable t) {
            double elapsedMs = Math.round(((System.nanoTime() - t0) / 1_000_000.0) * 10.0) / 10.0;
            System.out.printf(Locale.US, "{\"found\":false,\"elapsed_ms\":%.1f,\"error\":\"%s\"}%n",
                    elapsedMs, esc(t.toString()));
            exitCode = 1;
        } finally {
            if (wrapper != null && wCls != null) {
                try {
                    wCls.getMethod("disconnect").invoke(wrapper);
                } catch (Throwable ignored) {}
            }
        }
        System.out.flush();
        System.exit(exitCode);
    }
}
