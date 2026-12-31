package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** The whole import: partition images (Importer), tree (RootBuilder), our overlay, and only then the name the guest
 *  starts from. Everything happens in files/import/; files/guestroot appears once, complete and checked, or not at all.
 *  A stopped run goes on where it was: verified chunks and finished partitions are kept. */
final class ImportJob {
    /** The files the app ships: plan.txt, tree.txt, sha-guest.txt, overlay.zip, overlay.list and tune.default (all ours). */
    interface Assets {
        InputStream open(String name) throws IOException;
    }

    private static final String[] PARTS = {"system_a", "system_ext_a", "product_a"};

    private final Assets assets;
    private final File files, work, stage;
    private final Importer.Progress progress;
    private final String fsck;

    /** Where back() builds. Not run()'s folder: neither goes on with what the other one began. */
    static final String BACK = "lostback";

    ImportJob(Assets assets, File files, String fsck, Importer.Progress progress) { this(assets, files, "import", fsck, progress); }

    ImportJob(Assets assets, File files, String folder, String fsck, Importer.Progress progress) {
        this.assets = assets;
        this.files = files;
        this.work = new File(files, folder);
        this.stage = new File(work, "root");
        this.fsck = fsck;
        this.progress = progress;
    }

    Importer.Plan plan() throws IOException { return Importer.Plan.parse(text("plan.txt")); }

    /** Whether a guest is there. An import lays it in one move, complete and with its own list in it. So that list, or what the guest
     *  wrote about its person, says so too when files of the image are gone later: then the start refuses and says why, and no import
     *  takes the guest for an unfinished one and deletes what is in it. */
    static boolean done(File files) {
        File guest = new File(files, "guestroot");
        return new File(guest, "system/build.prop").isFile() || new File(guest, "sha-guest.txt").isFile()
                || new File(guest, "data/system").isDirectory();
    }

    /** `source` null: from the plan's URL. */
    void run(Importer.Source source) throws IOException, InterruptedException {
        if (done(files)) return;
        String manifest = text("sha-guest.txt");
        String tree = text("tree.txt");
        boolean away = Pattern.compile("(?m)^ro\\.rh\\.oat_away=[12]$").matcher(text("tune.default")).find();
        build(source, manifest, tree);
        progress.at("our files", 0, 0);
        overlay();
        Files.write(new File(stage, "sha-guest.txt").toPath(), manifest.getBytes(StandardCharsets.UTF_8));
        Files.write(new File(stage, "overlay.list").toPath(), text("overlay.list").getBytes(StandardCharsets.UTF_8));
        File target = new File(files, "guestroot");
        if (done(files)) throw new IOException("a guest is there already, nothing of it is deleted");
        RootBuilder.delete(target);   // an unfinished one: done() said so
        // ImagePolicy compares only sizes and times of the image's policy files with this mark, and an import sets fixed
        // times: without the mark the next start makes the table again and checks the files against the image list.
        new File(files, "full-policy.stamp").delete();
        RootBuilder.delete(new File(files, "overlay"));   // what a renewal kept of an older guest
        Files.move(stage.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE);
        if (away) RootBuilder.oatAway(files, target, tree);
        RootBuilder.delete(work);
    }

    /** The image's own tree in `stage`, every file, folder and link as the lists say. */
    private void build(Importer.Source source, String manifest, String tree) throws IOException, InterruptedException {
        Importer.Plan plan = plan();
        Importer importer = new Importer(plan, source != null ? source : Importer.http(plan), work, progress);
        RootBuilder builder = new RootBuilder(fsck);
        if (!stage.isDirectory() && !stage.mkdirs()) throw new IOException("cannot make " + stage);
        // system_a is the root and comes first; a root without its mark is begun again.
        if (!mark(PARTS[0]).isFile()) {
            RootBuilder.delete(stage);
            for (String p : PARTS) Files.deleteIfExists(mark(p).toPath());
            if (!stage.mkdirs()) throw new IOException("cannot make " + stage);
        }
        for (int i = 0; i < plan.ranges.size(); i++) {
            List<Importer.Part> todo = new ArrayList<>();
            for (Importer.Part p : plan.ranges.get(i).parts) if (!mark(p.name).isFile()) todo.add(p);
            if (todo.isEmpty()) continue;
            importer.build(i);
            for (String name : PARTS) {
                for (Importer.Part p : todo) {
                    if (!p.name.equals(name)) continue;
                    progress.at("files " + name.replace("_a", ""), 0, 0);
                    File into = name.equals(PARTS[0]) ? stage : new File(stage, name.replace("_a", ""));
                    builder.extract(importer.image(name), into, true);
                    Files.write(mark(name).toPath(), new byte[0]);
                    Files.delete(importer.image(name).toPath());
                }
            }
        }
        progress.at("modules", 0, 0);
        RootBuilder.delete(new File(stage, "apex"));
        builder.flatten(stage);
        RootBuilder.modes(stage);
        progress.at("check", 0, 0);
        List<String> bad = RootBuilder.verify(stage, manifest, tree);
        if (!bad.isEmpty()) {
            // Not what was pinned: nothing of this tree is kept.
            // Only the partitions with a difference are begun again (without system_a, all of them).
            for (String p : PARTS) {
                if (differs(bad, p)) Files.deleteIfExists(mark(p).toPath());
            }
            throw new Importer.WrongBytes(bad.size() + " files differ from the list, first: " + bad.get(0));
        }
    }

    /** This guest is not one that back() may put files into. Nothing in it was touched. */
    static final class NotThisGuest extends IOException {
        NotThisGuest(String what) { super(what); }
    }

    /** Files of the image that are gone from a guest (Android's daily clean-up took them) come back; nothing else in the guest is made, changed
     *  or removed, and none of run()'s last steps is on this way. The image is loaded once more into a folder of its own and checked whole;
     *  from there each file that is missing is moved to its place, if at that moment nothing is there. Cut at any point, a second call goes on.
     *  The next start reads every sum. Returns how many files came back. */
    int back(Importer.Source source) throws IOException, InterruptedException {
        String manifest = text("sha-guest.txt");
        Path guest = new File(files, "guestroot").toPath();
        if (!done(files) || !manifest.equals(read(new File(files, "guestroot/sha-guest.txt")))) throw new NotThisGuest("no guest of this image");
        java.util.Map<String, String> gone = new java.util.LinkedHashMap<>();
        for (String l : manifest.split("\n")) {
            String path = l.substring(l.indexOf("  ") + 2);
            Path to = place(guest, path);
            if (to == null) throw new NotThisGuest("no folder for " + path);
            if (Files.isRegularFile(to, LinkOption.NOFOLLOW_LINKS)) continue;
            if (Files.exists(to, LinkOption.NOFOLLOW_LINKS)) throw new NotThisGuest("no file: " + path);
            gone.put(path, l.substring(0, l.indexOf("  ")));
        }
        if (gone.isEmpty()) {
            drop();
            return 0;
        }
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("cannot make " + work);
        File whole = new File(work, "checked");      // from here on files leave this tree: it is not checked as a whole again, each file is
        if (!whole.isFile()) {
            build(source, manifest, text("tree.txt"));
            Files.write(whole.toPath(), new byte[0]);
        }
        progress.at("our files", 0, 0);
        Files.deleteIfExists(new File(files, "sha-guest.stat").toPath());
        for (String p : gone.keySet()) {      // a power cut behind the move must not leave an empty file under the right name
            if (!new File(stage, p).isFile()) continue;
            try (java.nio.channels.FileChannel c = java.nio.channels.FileChannel.open(new File(stage, p).toPath())) { c.force(true); }
        }
        int n = 0;
        for (java.util.Map.Entry<String, String> e : gone.entrySet()) {
            File from = new File(stage, e.getKey());
            if (!from.isFile() || !e.getValue().equals(RootBuilder.sha(from))) {      // the clean-up can come by here too
                drop();
                throw new Importer.WrongBytes("gone again before it was in its place: " + e.getKey());
            }
            Path to = place(guest, e.getKey());
            if (to == null) throw new IOException("no folder any more for " + e.getKey());      // files before it may be in their places
            if (Files.exists(to, LinkOption.NOFOLLOW_LINKS)) continue;
            Files.move(from.toPath(), to);      // refuses when something is there
            n++;
        }
        drop();
        return n;
    }

    /** The folder gets another name first: one that was cut here is no work to go on with. */
    private void drop() throws IOException {
        File old = new File(files, BACK + ".done");
        RootBuilder.delete(old);
        if (work.isDirectory()) Files.move(work.toPath(), old.toPath());
        RootBuilder.delete(old);
    }

    /** What a cut drop() left, and what a cut before it left when the last start found every file: several GB that nobody needs. Beside a start of the guest. */
    static void sweep(File files) {
        File old = new File(files, BACK + ".done"), work = new File(files, BACK);
        try {
            if (work.isDirectory() && !old.exists() && GuestExit.whole(read(new File(files, "slot-out/sha.result")))) Files.move(work.toPath(), old.toPath());
        } catch (IOException e) {
            // the next start tries again
        }
        if (!old.isDirectory()) return;
        new Thread(() -> {
            try {
                RootBuilder.delete(old);
            } catch (IOException e) {
                // the next start tries again
            }
        }, "sweep").start();
    }

    /** Where a file of the image belongs in this guest; null when a folder on the way is missing, or is a link other than our "oat" -> "oat.rh". */
    private static Path place(Path guest, String path) throws IOException {
        String[] w = path.split("/");      // "./system/..."
        Path at = guest;
        for (int i = 1; i < w.length - 1; i++) {
            Path next = at.resolve(w[i]);
            if (w[i].equals("oat") && Files.isSymbolicLink(next) && Files.readSymbolicLink(next).toString().equals("oat.rh")) next = at.resolve("oat.rh");
            if (!Files.isDirectory(next, LinkOption.NOFOLLOW_LINKS)) return null;
            at = next;
        }
        return at.resolve(w[w.length - 1]);
    }

    private static String read(File f) throws IOException {
        return f.isFile() ? new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8) : null;
    }

    /** Our own files in the guest are those of the app that made it: an update of the app leaves them as they are. This
     *  compares the two lists (sha256, mode, path) and returns the paths that differ, sorted. */
    static List<String> overlayDiff(String app, String guest) {
        java.util.Set<String> a = new java.util.HashSet<>(Arrays.asList(app.split("\n")));
        java.util.Set<String> b = new java.util.HashSet<>(Arrays.asList(guest.split("\n")));
        java.util.TreeSet<String> paths = new java.util.TreeSet<>();
        for (String l : a) if (!b.contains(l)) paths.add(l.split("  ", 3)[2]);
        for (String l : b) if (!a.contains(l)) paths.add(l.split("  ", 3)[2]);
        return new ArrayList<>(paths);
    }

    /** Whether a difference lies in this partition. system_a is everything outside the other two and apex/. */
    static boolean differs(List<String> bad, String part) {
        for (String b : bad) {
            String path = b.substring(b.lastIndexOf(' ') + 1).replaceFirst("^\\./", "");
            String in = path.startsWith("system_ext/") ? "system_ext_a" : path.startsWith("product/") ? "product_a"
                    : path.startsWith("apex/") ? null : "system_a";
            if (in == null || in.equals(part)) return true;
        }
        return false;
    }

    private File mark(String part) { return new File(work, "extracted." + part); }

    private void overlay() throws IOException {
        try (ZipInputStream z = new ZipInputStream(assets.open("overlay.zip"))) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                String name = e.getName();
                if (name.startsWith("/") || ("/" + name + "/").contains("/../")) throw new IOException("overlay path " + name);
                File dst = new File(stage, name);
                if (e.isDirectory()) {
                    if (!dst.isDirectory() && !dst.mkdirs()) throw new IOException("cannot make " + dst);
                    continue;
                }
                File dir = dst.getParentFile();
                if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot make " + dir);
                Files.deleteIfExists(dst.toPath());
                try (OutputStream o = Files.newOutputStream(dst.toPath())) { copy(z, o); }
            }
        }
        File modes = new File(stage, ".modes");
        for (String line : new String(Files.readAllBytes(modes.toPath()), StandardCharsets.UTF_8).split("\n")) {
            int sp = line.indexOf(' ');
            if (sp > 0) chmod(new File(stage, line.substring(sp + 1)), Integer.parseInt(line.substring(0, sp), 8));
        }
        Files.delete(modes.toPath());
        List<File> contexts = Arrays.asList(new File(stage, "system/etc/selinux/plat_property_contexts"),
                new File(stage, "system_ext/etc/selinux/system_ext_property_contexts"),
                new File(stage, "vendor/etc/selinux/vendor_property_contexts"),
                new File(stage, "product/etc/selinux/product_property_contexts"));
        put("dev/__properties__/property_info", PropInfo.serialize(contexts));
        String json = new String(Files.readAllBytes(new File(stage, "apex/.apex-info.json").toPath()), StandardCharsets.UTF_8);
        put("apex/apex-info-list.xml", PropInfo.apexInfoList(json).getBytes(StandardCharsets.UTF_8));
        // The app's umask hides what it creates from group and others.
        RootBuilder.modes(stage);
    }

    private void put(String name, byte[] data) throws IOException {
        File f = new File(stage, name);
        File dir = f.getParentFile();
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot make " + dir);
        Files.write(f.toPath(), data);
        chmod(f, 0644);
    }

    private static void chmod(File f, int mode) throws IOException {
        java.util.Set<java.nio.file.attribute.PosixFilePermission> s =
                java.util.EnumSet.noneOf(java.nio.file.attribute.PosixFilePermission.class);
        java.nio.file.attribute.PosixFilePermission[] all = java.nio.file.attribute.PosixFilePermission.values();
        for (int i = 0; i < 9; i++) if ((mode & (0400 >> i)) != 0) s.add(all[i]);
        Files.setPosixFilePermissions(f.toPath(), s);
    }

    private String text(String name) throws IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        try (InputStream in = assets.open(name)) { copy(in, out); }
        return new String(out.toByteArray(), StandardCharsets.UTF_8);
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[1 << 16];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
    }
}
