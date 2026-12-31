package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.BitSet;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/** The table the binder broker decides by, made on the device from the SELinux policy in the user's own image (plain text,
 *  Android's CIL) and our short list for the parts we add. So neither the app nor the repository carries rows of the
 *  image's policy. Lines: "source target class perm,perm", sorted. Only plain `allow` counts; the policies have no
 *  conditions for these classes. */
final class ImagePolicy {
    /** Raise it when table() makes other rows from the same input: the tables made before are then made again. */
    private static final int METHOD = 1;
    static final String[] IMAGE = {"system/etc/selinux/plat_sepolicy.cil",
            "system_ext/etc/selinux/system_ext_sepolicy.cil", "product/etc/selinux/product_sepolicy.cil"};
    private static final Set<String> CLASSES =
            new HashSet<>(Arrays.asList("binder", "service_manager", "keystore2", "keystore2_key"));
    private static final Set<String> FORMS =
            new HashSet<>(Arrays.asList("type", "typealiasactual", "typeattributeset", "allow"));

    interface Text {
        String get() throws IOException;
    }

    private final List<String> types = new ArrayList<>();
    private final Map<String, Integer> index = new HashMap<>();
    private final Map<String, String> alias = new HashMap<>();
    private final Map<String, List<Object>> sets = new HashMap<>();
    private final List<List<?>> allows = new ArrayList<>();
    private final Map<String, BitSet> known = new HashMap<>();

    /** Makes sure that files/full-policy.table is the table for this image and these own rows. A normal start only looks:
     *  the sizes and times of the image's files, and the table's own hash. Returns what it did, for the log.
     *  Throws, with a sentence for the user, when there is no good table: then the guest must not start. `imageList` is the
     *  list of the image's files that this version was made for (sha-guest.txt), read only when the table is made. */
    static String ensure(File files, Text imageList, String ownCil, String ownRows) throws IOException {
        long t0 = System.nanoTime();
        File root = new File(files, "guestroot"), table = new File(files, "full-policy.table");
        File mark = new File(files, "full-policy.stamp");
        String own = "own " + METHOD + " " + sha256((ownCil + ownRows).getBytes(StandardCharsets.UTF_8)) + "\n";
        StringBuilder looks = new StringBuilder();
        for (String name : IMAGE) {
            File f = new File(root, name);
            if (!f.isFile()) throw new IOException("The system's file " + name + " is missing. Install the system again.");
            looks.append(name).append(' ').append(f.length()).append(' ').append(f.lastModified()).append('\n');
        }
        String old = mark.isFile() ? new String(Files.readAllBytes(mark.toPath()), StandardCharsets.UTF_8) : "";
        if (table.isFile() && old.equals(own + looks + "table " + sha256(Files.readAllBytes(table.toPath())) + "\n")) {
            return "kept, checked" + ms(t0);
        }
        String list = "\n" + imageList.get() + "\n";
        for (String name : IMAGE) {
            String is = sha256(Files.readAllBytes(new File(root, name).toPath()));
            if (!list.contains("\n" + is + "  ./" + name + "\n")) {
                throw new IOException("The system's file " + name + " is not the one this version was made for. "
                        + "Install the system again.");
            }
        }
        TreeSet<String> rows;
        try {
            rows = table(root, ownCil, ownRows);
        } catch (RuntimeException e) {
            throw new IOException("The system's security policy cannot be read (" + e + ").", e);
        }
        byte[] data = (String.join("\n", rows) + "\n").getBytes(StandardCharsets.UTF_8);
        // The mark goes first and comes last: a start that is cut off in between makes the table again.
        Files.deleteIfExists(mark.toPath());
        write(table, data);
        write(mark, (own + looks + "table " + sha256(data) + "\n").getBytes(StandardCharsets.UTF_8));
        return "made, " + rows.size() + " rows" + ms(t0);
    }

    private static String ms(long t0) {
        return String.format(java.util.Locale.ROOT, ", %.1f ms", (System.nanoTime() - t0) / 1e6);
    }

    private static void write(File f, byte[] data) throws IOException {
        File tmp = new File(f.getPath() + ".tmp");
        Files.write(tmp.toPath(), data);
        Files.move(tmp.toPath(), f.toPath(), java.nio.file.StandardCopyOption.ATOMIC_MOVE);
    }

    private static String sha256(byte[] data) {
        try {
            StringBuilder s = new StringBuilder();
            for (byte b : java.security.MessageDigest.getInstance("SHA-256").digest(data)) {
                s.append(Character.forDigit(b >> 4 & 15, 16)).append(Character.forDigit(b & 15, 16));
            }
            return s.toString();
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
    }

    /** All rows for a guest root. `ownCil` declares the domains we add, `ownRows` is our list; its line
     *  "# standins: a b c" names the domains whose rights our one stand-in process (rh_standins) has as well, and
     *  "# absent: x y" the services that nobody may look up, because no program of this guest offers them. A service of the
     *  image's later files that is not on that list stops here: somebody would wait for it without end. */
    static TreeSet<String> table(File root, String ownCil, String ownRows) throws IOException {
        ImagePolicy p = new ImagePolicy();
        int platform = 0;   // how many types Android's own policy, the first file, declares
        for (String name : IMAGE) {
            p.read(new String(Files.readAllBytes(new File(root, name).toPath()), StandardCharsets.UTF_8));
            if (platform == 0) platform = p.types.size();
        }
        p.read(ownCil);
        TreeSet<String> out = new TreeSet<>();
        Set<String> standins = new HashSet<>(), absent = new HashSet<>();
        for (String line : ownRows.split("\n")) {
            if (line.startsWith("# standins:")) standins.addAll(Arrays.asList(line.substring(11).trim().split(" +")));
            else if (line.startsWith("# absent:")) absent.addAll(Arrays.asList(line.substring(9).trim().split(" +")));
            else if (!line.isEmpty() && !line.startsWith("#")) out.add(line);
        }
        for (String[] r : p.rows()) {
            if (absent.contains(r[1])) continue;
            if (r[2].equals("service_manager") && p.index.get(r[1]) >= platform) {
                throw new IOException("The system has a service that this version does not know: " + r[1] + ".");
            }
            String rest = " " + r[2] + " " + r[3];
            boolean s = standins.contains(r[0]), t = standins.contains(r[1]);
            out.add(r[0] + " " + r[1] + rest);
            if (s) out.add("rh_standins " + r[1] + rest);
            if (t) out.add(r[0] + " rh_standins" + rest);
            if (s && t) out.add("rh_standins rh_standins" + rest);
        }
        return out;
    }

    /** Takes the statements of one policy file. */
    void read(String text) throws IOException {
        int[] at = {0};
        for (String token; (token = token(text, at)) != null; ) {
            if (!"(".equals(token)) throw new IOException("policy: '" + token + "' outside a statement");
            String form = token(text, at);
            if (!FORMS.contains(form)) { skip(text, at, form); continue; }
            List<Object> s = list(text, at);
            if (form.equals("allow")) {
                if (s.size() == 3 && s.get(2) instanceof List && CLASSES.contains(((List<?>) s.get(2)).get(0))) allows.add(s);
            } else if (form.equals("type")) {
                String name = (String) s.get(0);
                if (index.putIfAbsent(name, types.size()) == null) types.add(name);
            } else if (form.equals("typealiasactual")) {
                alias.put((String) s.get(0), (String) s.get(1));
            } else {
                sets.computeIfAbsent((String) s.get(0), k -> new ArrayList<>()).add(s.get(1));
            }
        }
    }

    /** {source, target, class, perms}: one per triple, all perms joined. */
    List<String[]> rows() throws IOException {
        List<String> perms = new ArrayList<>();
        List<String> classes = new ArrayList<>(CLASSES);
        // The names of the phone maker's own programs: none is in the guest, and they are a third of all rows.
        BitSet ours = all();
        for (int i = 0; i < types.size(); i++) if (types.get(i).startsWith("vendor_")) ours.clear(i);
        Map<Long, Long> found = new HashMap<>();
        for (List<?> a : allows) {
            List<?> what = (List<?>) a.get(2);
            long mask = 0;
            for (Object perm : (List<?>) what.get(1)) {
                int i = perms.indexOf(perm);
                if (i < 0) { i = perms.size(); perms.add((String) perm); }
                if (i > 63) throw new IOException("policy: more than 64 permissions");
                mask |= 1L << i;
            }
            int c = classes.indexOf(what.get(0));
            boolean self = "self".equals(a.get(1));
            BitSet from = (BitSet) named((String) a.get(0)).clone(), to = self ? null : (BitSet) named((String) a.get(1)).clone();
            from.and(ours);
            if (to != null) to.and(ours);
            for (int s = from.nextSetBit(0); s >= 0; s = from.nextSetBit(s + 1)) {
                for (int t = self ? s : to.nextSetBit(0); t >= 0; t = self ? -1 : to.nextSetBit(t + 1)) {
                    found.merge(((long) s * types.size() + t) * classes.size() + c, mask, (x, y) -> x | y);
                }
            }
        }
        List<String[]> rows = new ArrayList<>(found.size());
        Map<Long, String> joined = new HashMap<>();
        for (Map.Entry<Long, Long> e : found.entrySet()) {
            long pair = e.getKey() / classes.size();
            rows.add(new String[] {types.get((int) (pair / types.size())), types.get((int) (pair % types.size())),
                    classes.get((int) (e.getKey() % classes.size())), joined.computeIfAbsent(e.getValue(), m -> {
                        TreeSet<String> names = new TreeSet<>();
                        for (int i = 0; i < perms.size(); i++) if ((m >> i & 1) != 0) names.add(perms.get(i));
                        return String.join(",", names);
                    })});
        }
        return rows;
    }

    private BitSet all() {
        BitSet b = new BitSet();
        b.set(0, types.size());
        return b;
    }

    /** The types a name stands for: itself, or the members of an attribute (none for one that nobody has). */
    private BitSet named(String name) throws IOException {
        name = alias.getOrDefault(name, name);
        BitSet b = known.get(name);
        if (b != null) return b;
        b = new BitSet();
        known.put(name, b);
        Integer i = index.get(name);
        if (i != null) b.set(i);
        else for (Object e : sets.getOrDefault(name, new ArrayList<>())) b.or(eval(e));
        return b;
    }

    private BitSet eval(Object e) throws IOException {
        if (e instanceof String) return named((String) e);
        List<?> l = (List<?>) e;
        Object op = l.isEmpty() ? "" : l.get(0);
        BitSet b = new BitSet();
        if ("all".equals(op)) return all();
        if ("not".equals(op)) { b = all(); b.andNot(eval(l.get(1))); return b; }
        if ("and".equals(op)) { b.or(eval(l.get(1))); b.and(eval(l.get(2))); return b; }
        if ("xor".equals(op)) { b.or(eval(l.get(1))); b.xor(eval(l.get(2))); return b; }
        for (int i = "or".equals(op) ? 1 : 0; i < l.size(); i++) b.or(eval(l.get(i)));
        return b;
    }

    /** The rest of a statement whose "(" has been read. */
    private static List<Object> list(String text, int[] at) throws IOException {
        List<Object> out = new ArrayList<>();
        for (String token; (token = token(text, at)) != null; ) {
            if (")".equals(token)) return out;
            out.add("(".equals(token) ? list(text, at) : token);
        }
        throw new IOException("policy: ends inside a statement");
    }

    private static void skip(String text, int[] at, String first) throws IOException {
        int depth = "(".equals(first) ? 2 : ")".equals(first) ? 0 : 1;
        while (depth > 0) {
            String token = token(text, at);
            if (token == null) throw new IOException("policy: ends inside a statement");
            if ("(".equals(token)) depth++;
            else if (")".equals(token)) depth--;
        }
    }

    /** "(", ")", a name or a quoted string; null at the end. Comments run from ';' to the end of the line. */
    private static String token(String text, int[] at) {
        int i = at[0], n = text.length();
        for (; i < n; i++) {
            char c = text.charAt(i);
            if (c == ';') { while (i < n && text.charAt(i) != '\n') i++; }
            else if (c > ' ') break;
        }
        if (i >= n) { at[0] = n; return null; }
        char c = text.charAt(i);
        if (c == '(' || c == ')') { at[0] = i + 1; return c == '(' ? "(" : ")"; }
        int from = i++;
        if (c == '"') {
            while (i < n && text.charAt(i) != '"') i++;
            i = Math.min(n, i + 1);
        } else {
            for (; i < n; i++) { c = text.charAt(i); if (c <= ' ' || c == '(' || c == ')' || c == ';' || c == '"') break; }
        }
        at[0] = i;
        return text.substring(from, i);
    }

    private ImagePolicy() {}
}
