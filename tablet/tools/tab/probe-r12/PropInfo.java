package dev.iml1s.googlebook.rehostboot;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** The two files of the overlay that are made from Google's own text, so the device makes them and the app ships
 *  neither: /dev/__properties__/property_info from the property_contexts files (tools/boot/mkpropinfo.py, in Java) and
 *  apex/apex-info-list.xml from .apex-info.json (tools/boot/mkapexinfo.py). Byte for byte what those scripts write. */
final class PropInfo {
    private static final String DEFAULT_CTX = "u:object_r:default_prop:s0", DEFAULT_TYPE = "string";
    private static final Comparator<String> BYTES = (x, y) ->
            Arrays.compareUnsigned(x.getBytes(StandardCharsets.UTF_8), y.getBytes(StandardCharsets.UTF_8));

    private static final class Entry {
        final String name, context, type;
        Entry(String name, String context, String type) { this.name = name; this.context = context; this.type = type; }
    }

    private static final class Node {
        final String name;
        String context, type;
        final Map<String, Node> children = new TreeMap<>(BYTES);
        final List<Entry> prefixes = new ArrayList<>(), exact = new ArrayList<>();
        Node(String name) { this.name = name; }
    }

    private final Node root = new Node("root");
    private final TreeSet<String> contexts = new TreeSet<>(BYTES), types = new TreeSet<>(BYTES);
    private byte[] a = new byte[1 << 16];
    private int used;
    private List<String> contextList, typeList;

    private PropInfo() {
        root.context = DEFAULT_CTX;
        root.type = DEFAULT_TYPE;
        contexts.add(DEFAULT_CTX);
        types.add(DEFAULT_TYPE);
    }

    /** The contexts files in init's load order. */
    static byte[] serialize(List<File> files) throws IOException {
        PropInfo p = new PropInfo();
        for (File f : files) {
            for (String line : new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8).split("\r\n|\r|\n")) p.add(line.trim());
        }
        return p.write();
    }

    private void add(String line) {
        if (line.isEmpty() || line.startsWith("#")) return;
        String[] t = line.split("\\s+");
        if (t.length < 2) return;
        boolean exact = false;
        String type = "";
        if (t.length >= 3) {
            if (t[2].equals("exact")) exact = true;
            else if (!t[2].equals("prefix")) return;
            type = String.join(" ", Arrays.copyOfRange(t, 3, t.length));
        }
        String name = t[0], context = t[1];
        contexts.add(context);
        types.add(type);
        List<String> pieces = new ArrayList<>(Arrays.asList(name.split("\\.", -1)));
        boolean dot = pieces.get(pieces.size() - 1).isEmpty();
        if (dot) pieces.remove(pieces.size() - 1);
        if (pieces.isEmpty()) return;
        Node cur = root;
        for (int i = 0; i < pieces.size() - 1; i++) cur = cur.children.computeIfAbsent(pieces.get(i), Node::new);
        String last = pieces.get(pieces.size() - 1);
        if (!dot) {
            List<Entry> list = exact ? cur.exact : cur.prefixes;
            for (Entry e : list) if (e.name.equals(last)) return;
            list.add(new Entry(last, context, type));
        } else {
            Node child = cur.children.computeIfAbsent(last, Node::new);
            if (child.context != null || child.type != null) return;
            child.context = context;
            child.type = type;
        }
    }

    private int alloc(int n) {
        int at = used;
        used += (n + 3) & ~3;
        if (used > a.length) a = Arrays.copyOf(a, Math.max(used, a.length * 2));
        return at;
    }

    private void u32(int at, int v) {
        for (int i = 0; i < 4; i++) a[at + i] = (byte) (v >>> (8 * i));
    }

    private int string(String s) {
        byte[] b = s.getBytes(StandardCharsets.UTF_8);
        int at = alloc(b.length + 1);
        System.arraycopy(b, 0, a, at, b.length);
        return at;
    }

    private int strings(List<String> list) {
        int o = alloc(4);
        u32(o, list.size());
        int arr = alloc(4 * list.size());
        for (int i = 0; i < list.size(); i++) {
            int s = string(list.get(i));
            u32(arr + 4 * i, s);
        }
        return o;
    }

    private int entry(String name, String context, String type) {
        int o = alloc(16);
        int s = string(name);
        u32(o, s);
        u32(o + 4, name.getBytes(StandardCharsets.UTF_8).length);
        u32(o + 8, context == null || context.isEmpty() ? -1 : contextList.indexOf(context));
        u32(o + 12, type == null || type.isEmpty() ? -1 : typeList.indexOf(type));
        return o;
    }

    private int node(Node n) {
        int t = alloc(28);
        u32(t, entry(n.name, n.context, n.type));
        List<Entry> pre = new ArrayList<>(n.prefixes);
        pre.sort((x, y) -> y.name.codePointCount(0, y.name.length()) - x.name.codePointCount(0, x.name.length()));
        entries(t + 12, t + 16, pre);
        List<Entry> exact = new ArrayList<>(n.exact);
        exact.sort((x, y) -> BYTES.compare(x.name, y.name));
        entries(t + 20, t + 24, exact);
        u32(t + 4, n.children.size());
        int arr = alloc(4 * n.children.size());
        u32(t + 8, arr);
        int i = 0;
        for (Node c : n.children.values()) {
            int at = node(c);
            u32(arr + 4 * i++, at);
        }
        return t;
    }

    private void entries(int countAt, int arrayAt, List<Entry> list) {
        u32(countAt, list.size());
        int arr = alloc(4 * list.size());
        u32(arrayAt, arr);
        for (int i = 0; i < list.size(); i++) {
            Entry e = list.get(i);
            int at = entry(e.name, e.context, e.type);
            u32(arr + 4 * i, at);
        }
    }

    private byte[] write() {
        contextList = new ArrayList<>(contexts);
        typeList = new ArrayList<>(types);
        int h = alloc(24);
        u32(h, 1);
        u32(h + 4, 1);
        int c = strings(contextList);
        u32(h + 12, c);
        int ty = strings(typeList);
        u32(h + 16, ty);
        int r = node(root);
        u32(h + 20, r);
        u32(h + 8, used);
        return Arrays.copyOf(a, used);
    }

    private static final Pattern APEX = Pattern.compile(
            "\"name\": \"([^\"]*)\",\\s*\"version\": (\\d+),\\s*\"versionName\": \"([^\"]*)\",\\s*\"partition\": \"([^\"]*)\","
            + "\\s*\"path\": \"([^\"]*)\",\\s*\"fs\": \"[^\"]*\",\\s*\"sha256\": \"[^\"]*\",\\s*\"sharedLibs\": (true|false)");

    static String apexInfoList(String json) throws IOException {
        StringBuilder x = new StringBuilder("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<apex-info-list>\n");
        Matcher m = APEX.matcher(json);
        int n = 0;
        while (m.find()) {
            x.append("    <apex-info moduleName=\"").append(m.group(1)).append("\" modulePath=\"").append(m.group(5))
                    .append("\" preinstalledModulePath=\"").append(m.group(5)).append("\" versionCode=\"").append(m.group(2))
                    .append("\" versionName=\"").append(m.group(3))
                    .append("\" isFactory=\"true\" isActive=\"true\" lastUpdateMillis=\"1230768000000\" provideSharedApexLibs=\"")
                    .append(m.group(6)).append("\" partition=\"").append(m.group(4).toUpperCase(java.util.Locale.ROOT))
                    .append("\"></apex-info>\n");
            n++;
        }
        if (n == 0) throw new IOException("no apex in .apex-info.json");
        return x.append("</apex-info-list>\n").toString();
    }
}
