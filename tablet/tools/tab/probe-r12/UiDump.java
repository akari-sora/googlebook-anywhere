import android.accessibilityservice.AccessibilityServiceInfo;
import android.app.UiAutomation;
import android.graphics.Rect;
import android.os.SystemClock;
import android.view.accessibility.AccessibilityNodeInfo;

import java.io.File;
import java.io.FileOutputStream;
import java.io.StringWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

/**
 * Lightweight uiautomator dumper without UiAutomation.waitForIdle stalls. UiDump OUT [LIMIT_MS [PACKAGE]]
 *
 * It answers only with a whole screen (UiWhole says when it is). Else it prints "UIDUMP NOT WHOLE" with what was missing, ends
 * with 4, and there is no file: a part of the screen looks like an answer, and "it is not on the screen" would then be wrong.
 * With PACKAGE a window of that program has to be there too.
 *
 * Every window is written first, what stands inside a web page last, so that a long page cannot hide a window. A dump that was cut at the limits says
 * so, in the file (&lt;cut windows= pages=/&gt;: which ones were not read to their end) and on stdout. Who looks for something and does not find it in such
 * a dump knows nothing.
 */
public final class UiDump {
    private static final int MAX_NODES = 4000;
    private static final int MAX_DEPTH = 256;
    private static final String PAGE = "android.webkit.WebView";

    private static String xmlEscape(CharSequence cs) {
        if (cs == null) return "";
        String s = cs.toString();
        StringBuilder sb = new StringBuilder(s.length());
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') continue;
            switch (c) {
                case '&': sb.append("&amp;"); break;
                case '<': sb.append("&lt;"); break;
                case '>': sb.append("&gt;"); break;
                case '"': sb.append("&quot;"); break;
                case '\'': sb.append("&apos;"); break;
                default: sb.append(c); break;
            }
        }
        return sb.toString();
    }

    /** count = {nodes written, children that a node named and did not give, parts left out at the limits}. pages: web pages met on the way, whose content is left for later; null = write it here. */
    private static void dumpNode(AccessibilityNodeInfo node, Writer out, int index, int depth, int[] count, List<AccessibilityNodeInfo> pages) throws Exception {
        if (depth > MAX_DEPTH || count[0] >= MAX_NODES) {
            count[2]++;
            return;
        }
        count[0]++;
        Rect r = new Rect();
        node.getBoundsInScreen(r);
        out.write("<node index=\"");
        out.write(Integer.toString(index));
        out.write("\" text=\"");
        out.write(xmlEscape(node.getText()));
        out.write("\" resource-id=\"");
        out.write(xmlEscape(node.getViewIdResourceName()));
        out.write("\" class=\"");
        out.write(xmlEscape(node.getClassName()));
        out.write("\" package=\"");
        out.write(xmlEscape(node.getPackageName()));
        out.write("\" content-desc=\"");
        out.write(xmlEscape(node.getContentDescription()));
        out.write("\" checkable=\"");
        out.write(Boolean.toString(node.isCheckable()));
        out.write("\" checked=\"");
        out.write(Boolean.toString(node.isChecked()));
        out.write("\" clickable=\"");
        out.write(Boolean.toString(node.isClickable()));
        out.write("\" enabled=\"");
        out.write(Boolean.toString(node.isEnabled()));
        out.write("\" focusable=\"");
        out.write(Boolean.toString(node.isFocusable()));
        out.write("\" focused=\"");
        out.write(Boolean.toString(node.isFocused()));
        out.write("\" scrollable=\"");
        out.write(Boolean.toString(node.isScrollable()));
        out.write("\" selected=\"");
        out.write(Boolean.toString(node.isSelected()));
        out.write("\" bounds=\"[");
        out.write(Integer.toString(r.left));
        out.write(",");
        out.write(Integer.toString(r.top));
        out.write("][");
        out.write(Integer.toString(r.right));
        out.write(",");
        out.write(Integer.toString(r.bottom));
        out.write("]\">");

        if (pages != null && node.getClassName() != null && PAGE.contentEquals(node.getClassName())) pages.add(node);
        else dumpChildren(node, out, depth, count, pages);
        out.write("</node>");
    }

    private static void dumpChildren(AccessibilityNodeInfo node, Writer out, int depth, int[] count, List<AccessibilityNodeInfo> pages) throws Exception {
        int childCount = node.getChildCount();
        for (int i = 0; i < childCount; i++) {
            if (count[0] >= MAX_NODES) {     // the rest is left out, not missing: it is not asked for and counts once
                count[2]++;
                return;
            }
            AccessibilityNodeInfo child = node.getChild(i);
            if (child != null) dumpNode(child, out, i, depth + 1, count, pages);
            else count[1]++;
        }
    }

    public static void main(String[] args) {
        String outPath = args.length > 0 ? args[0] : "/data/local/tmp/ui.xml";
        Object wrapper = null;
        Class<?> wCls = null;
        int exitCode = 1;
        new File(outPath).delete();     // an older reading is no answer either
        try {
            wCls = Class.forName("com.android.uiautomator.core.UiAutomationShellWrapper");
            wrapper = wCls.getDeclaredConstructor().newInstance();
            wCls.getMethod("connect").invoke(wrapper);
            UiAutomation ua = (UiAutomation) wCls.getMethod("getUiAutomation").invoke(wrapper);
            AccessibilityServiceInfo info = ua.getServiceInfo();
            if (info != null) {
                info.flags |= AccessibilityServiceInfo.FLAG_RETRIEVE_INTERACTIVE_WINDOWS;
                ua.setServiceInfo(info);
            }

            long t0 = SystemClock.uptimeMillis();
            UiWhole whole = new UiWhole(t0, args.length > 1 ? Long.parseLong(args[1]) : UiWhole.LIMIT_MS);
            String pkg = args.length > 2 ? args[2] : null;
            int[] count = new int[3];
            StringBuilder cutWindows = new StringBuilder(), cutPages = new StringBuilder();
            StringWriter xml = new StringWriter();
            int looks = 0, reads = 0;
            boolean ok = false;
            UiLook l;
            while (true) {
                l = new UiLook(ua, pkg);
                looks++;
                if (l.whole(whole)) {
                    xml.getBuffer().setLength(0);
                    cutWindows.setLength(0);
                    cutPages.setLength(0);
                    count[0] = count[1] = count[2] = 0;
                    reads++;
                    xml.write("<?xml version='1.0' encoding='UTF-8' standalone='yes' ?>\n<hierarchy rotation=\"0\">");
                    List<AccessibilityNodeInfo> pages = new ArrayList<>();
                    for (int i = 0; i < l.roots.size(); i++) {
                        int before = count[2];
                        dumpNode(l.roots.get(i), xml, i, 0, count, pages);
                        if (count[2] > before) cutWindows.append(l.roots.get(i).getPackageName()).append(';');
                    }
                    for (AccessibilityNodeInfo page : pages) {
                        int before = count[2];
                        dumpChildren(page, xml, 1, count, null);
                        if (count[2] > before) cutPages.append(page.getPackageName()).append(';');
                    }
                    if (cutWindows.length() + cutPages.length() > 0) {
                        xml.write("<cut windows=\"" + xmlEscape(cutWindows) + "\" pages=\"" + xmlEscape(cutPages) + "\"/>");
                    }
                    xml.write("</hierarchy>\n");
                    looks++;
                    UiLook after = new UiLook(ua, null);
                    ok = whole.still(after.list.toString(), after.at);
                }
                if (ok || whole.over(SystemClock.uptimeMillis())) break;
                Thread.sleep(50);
            }
            String said = " roots=" + l.roots.size() + " window_polls=" + looks + " window_ms=" + (SystemClock.uptimeMillis() - t0)
                    + " window_types=" + l.types + " no_content=" + (l.windows - l.roots.size()) + " reads=" + reads
                    + " settled_ms=" + whole.settled() + " lists=" + whole.lists + " stood_ms=" + whole.stood;
            if (!ok) {
                System.out.println("UIDUMP NOT WHOLE: " + whole.missing + said + " windows:" + l.list);
                exitCode = 4;
            } else {
                File part = new File(outPath + ".part");
                byte[] bytes = xml.toString().getBytes(StandardCharsets.UTF_8);
                try (FileOutputStream out = new FileOutputStream(part)) {
                    out.write(bytes);
                }
                if (!part.renameTo(new File(outPath))) throw new java.io.IOException("no file " + outPath);
                System.out.println("UIDUMP_OK " + count[0] + " " + bytes.length + said + " children_not_given=" + count[1]
                        + (cutWindows.length() + cutPages.length() == 0 ? "" : " CUT windows=[" + cutWindows + "] pages=[" + cutPages + "]"));
                exitCode = count[0] > 0 ? 0 : 3;
            }
        } catch (Throwable t) {
            t.printStackTrace(System.err);
            exitCode = 1;
        } finally {
            if (wrapper != null && wCls != null) {
                try {
                    wCls.getMethod("disconnect").invoke(wrapper);
                } catch (Throwable ignored) {
                }
            }
        }
        System.exit(exitCode);
    }
}
