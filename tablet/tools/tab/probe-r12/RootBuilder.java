package dev.iml1s.googlebook.rehostboot;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.attribute.BasicFileAttributes;
import java.nio.file.attribute.PosixFilePermission;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.EnumSet;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/** The guest root made from the three partition images, the same tree the build host makes: erofs extraction by our
 *  fsck.erofs, the APEX payloads flattened into apex/ (tools/boot/apex_extract.py, in Java), then every file, directory
 *  and link checked against the committed lists. No Android classes: the same code runs in a host test. */
final class RootBuilder {
    private final String fsck;

    RootBuilder(String fsck) { this.fsck = fsck; }

    /** system_a is the root; system_ext_a and product_a go into its directories of those names. */
    void extract(File image, File into, boolean overwrite) throws IOException, InterruptedException {
        if (!into.isDirectory() && !into.mkdirs()) throw new IOException("cannot make " + into);
        List<String> cmd = new ArrayList<>(Arrays.asList(fsck, "--extract=" + into, "--preserve-perms"));
        if (overwrite) cmd.add("--overwrite");
        cmd.add(image.getPath());
        Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start();
        StringBuilder tail = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream(), StandardCharsets.UTF_8))) {
            for (String line; (line = r.readLine()) != null; ) {
                if (tail.length() > 2000) tail.delete(0, tail.length() - 1000);
                tail.append(line).append('\n');
            }
        }
        int rc = p.waitFor();
        if (rc != 0) throw new IOException("fsck.erofs " + image.getName() + " rc " + rc + ": " + tail);
    }

    /** apex/<module name>/ for every .apex of system, system_ext and product, and apex/.apex-info.json. */
    void flatten(File root) throws IOException, InterruptedException {
        File out = new File(root, "apex");
        if (!out.isDirectory() && !out.mkdirs()) throw new IOException("cannot make " + out);
        StringBuilder json = new StringBuilder("[");
        for (String part : new String[] {"system", "system_ext", "product"}) {
            File dir = new File(root, part + "/apex");
            String[] names = dir.list();
            if (names == null) continue;
            Arrays.sort(names);
            for (String fn : names) {
                if (!fn.endsWith(".apex")) continue;
                File apex = new File(dir, fn);
                File payload = new File(out, ".payload.img");
                String name, versionName = "";
                long version = 0, shared = 0;
                try (ZipFile z = new ZipFile(apex)) {
                    Map<Integer, Object> m = fields(read(z, "apex_manifest.pb"));
                    name = new String((byte[]) m.get(1), StandardCharsets.UTF_8);
                    if (m.get(2) instanceof Long) version = (Long) m.get(2);
                    if (m.get(3) instanceof byte[]) versionName = new String((byte[]) m.get(3), StandardCharsets.UTF_8);
                    if (m.get(10) instanceof Long) shared = (Long) m.get(10);
                    if (name.isEmpty() || name.contains("/") || name.startsWith(".")) throw new IOException("apex name " + name);
                    File dst = new File(out, name);
                    if (dst.exists()) continue;
                    try (InputStream in = z.getInputStream(z.getEntry("apex_payload.img"));
                         OutputStream o = Files.newOutputStream(payload.toPath())) {
                        copy(in, o);
                    }
                    if (!dst.mkdirs()) throw new IOException("cannot make " + dst);
                }
                File dst = new File(out, name);
                byte[] sb = new byte[64];
                try (RandomAccessFile f = new RandomAccessFile(payload, "r")) { f.seek(1024); f.readFully(sb); }
                String fs;
                if (le32(sb, 0) == 0xE0F5E1E2L) {
                    extract(payload, dst, true);
                    fs = "erofs";
                } else if (le16(sb, 56) == 0xEF53) {
                    try (Ext4 e = new Ext4(payload)) { e.extract(dst); }
                    fs = "ext4";
                } else {
                    throw new IOException("unknown file system in " + fn);
                }
                delete(new File(dst, "lost+found"));
                delete(payload);
                json.append(json.length() > 1 ? "," : "").append("\n {\n  \"name\": ").append(quote(name))
                        .append(",\n  \"version\": ").append(version).append(",\n  \"versionName\": ").append(quote(versionName))
                        .append(",\n  \"partition\": ").append(quote(part))
                        .append(",\n  \"path\": ").append(quote("/" + part + "/apex/" + fn))
                        .append(",\n  \"fs\": ").append(quote(fs)).append(",\n  \"sha256\": ").append(quote(sha(apex)))
                        .append(",\n  \"sharedLibs\": ").append(shared != 0).append("\n }");
            }
        }
        json.append("\n]");
        Files.write(new File(out, ".apex-info.json").toPath(), json.toString().getBytes(StandardCharsets.UTF_8));
    }

    /** Group and others get exactly the owner's read and execute bits, as the staged tree has them (its input lost the
     *  image's own group and other bits, and the host script gave them back from the owner's). */
    static void modes(File root) throws IOException {
        Files.walkFileTree(root.toPath(), new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult preVisitDirectory(Path d, BasicFileAttributes a) throws IOException {
                norm(d, true);
                return FileVisitResult.CONTINUE;
            }
            @Override public FileVisitResult visitFile(Path f, BasicFileAttributes a) throws IOException {
                if (!a.isSymbolicLink()) norm(f, false);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    private static void norm(Path p, boolean dir) throws IOException {
        Set<PosixFilePermission> old = Files.getPosixFilePermissions(p, LinkOption.NOFOLLOW_LINKS);
        Set<PosixFilePermission> m = EnumSet.noneOf(PosixFilePermission.class);
        if (old.contains(PosixFilePermission.OWNER_READ)) {
            m.add(PosixFilePermission.OWNER_READ);
            m.add(PosixFilePermission.GROUP_READ);
            m.add(PosixFilePermission.OTHERS_READ);
        }
        if (old.contains(PosixFilePermission.OWNER_WRITE)) m.add(PosixFilePermission.OWNER_WRITE);
        if (old.contains(PosixFilePermission.OWNER_EXECUTE)) {
            m.add(PosixFilePermission.OWNER_EXECUTE);
            m.add(PosixFilePermission.GROUP_EXECUTE);
            m.add(PosixFilePermission.OTHERS_EXECUTE);
        }
        if (dir) {
            m.add(PosixFilePermission.OWNER_READ);
            m.add(PosixFilePermission.OWNER_WRITE);
            m.add(PosixFilePermission.OWNER_EXECUTE);
        }
        Files.setPosixFilePermissions(p, m);
    }

    /** Every difference between the tree and the lists: sha-guest.txt ("sha256  ./path", the regular files) and
     *  tree.txt ("d ./path", "l ./path -> target"). Empty when the tree is exactly what they say. */
    static List<String> verify(File root, String shaGuest, String tree) throws IOException {
        Map<String, String> files = new HashMap<>(), links = new HashMap<>();
        Map<String, Boolean> dirs = new HashMap<>();
        for (String l : shaGuest.split("\n")) {
            int at = l.indexOf("  ");
            if (at > 0) files.put(l.substring(at + 2), l.substring(0, at));
        }
        for (String l : tree.split("\n")) {
            if (l.startsWith("d ")) dirs.put(l.substring(2), true);
            int at = l.indexOf(" -> ");
            if (l.startsWith("l ") && at > 0) links.put(l.substring(2, at), l.substring(at + 4));
        }
        List<String> bad = new ArrayList<>();
        Path base = root.toPath();
        Files.walkFileTree(base, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult preVisitDirectory(Path d, BasicFileAttributes a) {
                if (!d.equals(base) && dirs.remove("./" + base.relativize(d)) == null) bad.add("extra dir " + base.relativize(d));
                return FileVisitResult.CONTINUE;
            }
            @Override public FileVisitResult visitFile(Path f, BasicFileAttributes a) throws IOException {
                String rel = "./" + base.relativize(f);
                if (a.isSymbolicLink()) {
                    String want = links.remove(rel);
                    if (want == null || !want.equals(Files.readSymbolicLink(f).toString())) bad.add("link " + rel);
                } else if (rel.equals("./sha-guest.txt") || rel.equals("./apex/.apex-info.json")) {
                    return FileVisitResult.CONTINUE;   // pinned on their own
                } else {
                    String want = files.remove(rel);
                    if (want == null) bad.add("extra file " + rel);
                    else if (!want.equals(sha(f.toFile()))) bad.add("changed " + rel);
                }
                return FileVisitResult.CONTINUE;
            }
        });
        for (String p : files.keySet()) bad.add("missing " + p);
        for (String p : dirs.keySet()) bad.add("missing dir " + p);
        for (String p : links.keySet()) bad.add("missing link " + p);
        return bad;
    }

    /** The start script's oat_away, for a guest that is not started on the day it was made: the image's folders "oat" become
     *  "oat.rh" with a link "oat" to it, so that Android's daily clean-up does not find the files in them. Only after verify(), and
     *  on the finished guest: the next start goes on where this was cut, and does all of it when this could not. */
    static void oatAway(File files, File root, String tree) {
        try {
            Files.write(new File(files, "oat-away").toPath(), new byte[0]);
            for (String l : tree.split("\n")) {
                if (!l.startsWith("d ./") || !l.endsWith("/oat")) continue;
                Path oat = new File(root, l.substring(4)).toPath(), away = oat.resolveSibling("oat.rh");
                if (!Files.isDirectory(oat, LinkOption.NOFOLLOW_LINKS) || Files.exists(away, LinkOption.NOFOLLOW_LINKS)) continue;
                Files.move(oat, away);
                Files.createSymbolicLink(oat, java.nio.file.Paths.get("oat.rh"));
            }
        } catch (IOException e) {
            // left to the next start
        }
    }

    static String sha(File f) throws IOException {
        try (InputStream in = Files.newInputStream(f.toPath())) {
            java.security.MessageDigest d = java.security.MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[1 << 17];
            for (int n; (n = in.read(buf)) > 0; ) d.update(buf, 0, n);
            return Importer.hex(d.digest());
        } catch (java.security.NoSuchAlgorithmException e) {
            throw new AssertionError(e);
        }
    }

    private static String quote(String s) throws IOException {
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (c < 32 || c > 126 || c == '"' || c == '\\') throw new IOException("unexpected character in " + s);
        }
        return "\"" + s + "\"";
    }

    private static byte[] read(ZipFile z, String name) throws IOException {
        ZipEntry e = z.getEntry(name);
        if (e == null || e.getSize() > 1 << 20) throw new IOException("apex without " + name);
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        try (InputStream in = z.getInputStream(e)) { copy(in, out); }
        return out.toByteArray();
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 17];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
    }

    /** The first value of every protobuf field: a Long for a varint, a byte[] for a length-delimited one. */
    private static Map<Integer, Object> fields(byte[] b) throws IOException {
        Map<Integer, Object> m = new HashMap<>();
        int[] i = {0};
        while (i[0] < b.length) {
            long k = varint(b, i);
            int field = (int) (k >>> 3), type = (int) (k & 7);
            if (type == 0) {
                m.putIfAbsent(field, varint(b, i));
            } else if (type == 2) {
                int n = (int) varint(b, i);
                if (n < 0 || n > b.length - i[0]) throw new IOException("bad apex manifest");
                m.putIfAbsent(field, Arrays.copyOfRange(b, i[0], i[0] + n));
                i[0] += n;
            } else if (type == 5) {
                i[0] += 4;
            } else if (type == 1) {
                i[0] += 8;
            } else {
                break;
            }
        }
        return m;
    }

    private static long varint(byte[] b, int[] i) throws IOException {
        long v = 0;
        for (int s = 0; s < 64; s += 7) {
            if (i[0] >= b.length) break;
            int c = b[i[0]++];
            v |= (long) (c & 0x7f) << s;
            if (c >= 0) return v;
        }
        throw new IOException("bad apex manifest");
    }

    static void delete(File f) throws IOException {
        if (!Files.exists(f.toPath(), LinkOption.NOFOLLOW_LINKS)) return;
        if (Files.isDirectory(f.toPath(), LinkOption.NOFOLLOW_LINKS)) {
            File[] kids = f.listFiles();
            if (kids == null) throw new IOException("cannot list " + f);
            for (File k : kids) delete(k);
        }
        Files.delete(f.toPath());
    }

    static int le16(byte[] b, int o) { return (b[o] & 255) | (b[o + 1] & 255) << 8; }

    static long le32(byte[] b, int o) { return (le16(b, o) | (long) le16(b, o + 2) << 16) & 0xffffffffL; }
}
