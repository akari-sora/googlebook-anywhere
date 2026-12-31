package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.nio.charset.StandardCharsets;
import java.nio.file.FileVisitResult;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.nio.file.attribute.PosixFilePermission;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.EnumSet;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Brings our own files in an installed guest up to those of an updated app (switch ro.rh.overlay_renew, off).
 *  Only call it while no guest process is alive. Only paths of our overlay lists are touched: never data/, never a
 *  file of the image.
 *
 *  files/overlay/new/    the whole new set, checked, before anything in the guest changes
 *  files/overlay/old/    what the guest had where the last set that reached the desktop differs from the newer ones
 *  files/overlay/apply   "new <list hash>" or "old <list hash>": an apply is under way; it is finished first, from disk
 *  files/overlay/trial   the applied list has not reached the desktop yet, and how often it failed
 *  files/overlay/refused the list that was taken back; not tried again
 */
final class OverlayRenew {
    static final class Refused extends IOException {
        Refused(String why) { super(why); }
    }

    /** Test hook: called before each step that changes the disk. */
    interface Step {
        void at(String what) throws IOException;
    }

    static final int FAILURES_BEFORE_WAY_BACK = 2;
    private static final String KEYMINT = "vendor/bin/hw/android.hardware.security.keymint-service.nonsecure";
    private static final String KEYMINT_RC = "vendor/etc/init/rh-keymint.rc";
    private static final String VINTF = "vendor/etc/vintf/manifest.xml";
    private static final String PROPERTY_INFO = "dev/__properties__/property_info";
    private static final String[] CONTEXTS = {"system/etc/selinux/plat_property_contexts",
            "system_ext/etc/selinux/system_ext_property_contexts", "vendor/etc/selinux/vendor_property_contexts",
            "product/etc/selinux/product_property_contexts"};
    /** KeyMint binds every key to these: another value makes the user's keys stop opening. */
    private static final List<String> BOUND = Arrays.asList("ro.boot.verifiedbootstate", "ro.boot.vbmeta.device_state",
            "ro.boot.vbmeta.public_key_digest", "ro.boot.vbmeta.digest",
            "ro.build.version.release", "ro.build.version.security_patch", "ro.vendor.build.security_patch",
            "ro.vendor.boot_security_patch");
    /** The property files of the overlay in the order the guest's init reads them: a later line wins. */
    private static final String[] PROPS = {"vendor/default.prop", "vendor/build.prop", "vendor/etc/rh/override.prop"};
    /** The files of the overlay that the start script writes (guest_slot_r12.sh): in a guest they may differ from its
     *  list. Any other file that differs means no renewal. */
    private static final Set<String> START_WRITES = new HashSet<>(Arrays.asList("system/bin/rhinit",
            "vendor/lib64/librhearly.so", "vendor/lib64/librhshim.so", "vendor/lib64/librhshim_binder.so",
            "vendor/framework/rhapexd.jar", "vendor/bin/hw/rh-power", "vendor/bin/hw/rh-health", "vendor/bin/hw/rh-graphics",
            "vendor/etc/init/rh-graphics.rc", "vendor/etc/init/rh-ss.rc", "vendor/etc/init/rh-standins.rc",
            "vendor/etc/init/rh-diet.rc", "vendor/etc/init/rh-r11log.rc", "vendor/etc/gb-diet.sh", "vendor/etc/rh/override.prop"));

    private final ImportJob.Assets assets;
    private final File files, guest, root, fresh, old;
    private final Set<Set<String>> testedKeymints = new HashSet<>();
    Step step = what -> { };

    /** `keymintPairs`: two sha256 per entry, tested with real keys in both directions. */
    OverlayRenew(ImportJob.Assets assets, File files, String[][] keymintPairs) {
        this.assets = assets;
        this.files = files;
        this.guest = new File(files, "guestroot");
        this.root = new File(files, "overlay");
        this.fresh = new File(root, "new");
        this.old = new File(root, "old");
        for (String[] p : keymintPairs) testedKeymints.add(new HashSet<>(Arrays.asList(p)));
    }

    /** The set on trial failed often enough: the next beforeStart() takes it back. */
    boolean wayBackDue() {
        try {
            String[] trial = trial();
            return trial != null && Integer.parseInt(trial[1]) >= FAILURES_BEFORE_WAY_BACK;
        } catch (IOException | RuntimeException e) {
            return false;
        }
    }

    /** Before a start of the guest. Returns what it did, for the log. An IOException that is not Refused while the
     *  marker exists means the guest must not start. */
    String beforeStart() throws IOException { return beforeStart(true); }

    /** With startNew false nothing new is applied; the rest is carried out. */
    String beforeStart(boolean startNew) throws IOException {
        if (marker().isFile()) return finish() + " (finished an apply that was cut off)";
        File guestList = new File(guest, "overlay.list");
        if (!guestList.isFile()) return "no list in the guest, nothing to do";
        String have = read(guestList);
        String[] trial = trial();
        if (trial != null && !trial[0].equals(sha(have.getBytes(StandardCharsets.UTF_8)))) {
            Files.delete(new File(root, "trial").toPath());  // of another guest than this one
            trial = null;
        }
        if (trial != null && Integer.parseInt(trial[1]) >= FAILURES_BEFORE_WAY_BACK) {
            if (!new File(old, "overlay.list").isFile() || !new File(old, "absent").isFile()) {
                Files.delete(new File(root, "trial").toPath());
                return "the new set did not reach the desktop, but there are no old files to go back to";
            }
            begin("old", trial[0]);
            return finish() + " (the new set did not reach the desktop " + trial[1] + " times)";
        }
        if (!startNew) return "renewal is off";
        String list = text("overlay.list");
        if (list.equals(have)) return "the guest has this app's files";
        String hash = sha(list.getBytes(StandardCharsets.UTF_8));
        File refused = new File(root, "refused");
        if (refused.isFile() && read(refused).trim().equals(hash)) return "this app's files were taken back before, kept";
        Map<String, String[]> to = parse(list), from = parse(have);
        refuseImagePaths(to.keySet());
        refuseImagePaths(from.keySet());
        Set<String> touched = new TreeSet<>(from.keySet());
        touched.addAll(to.keySet());
        touched.add(PROPERTY_INFO);
        refuseShapes(touched);
        // Before anything is unpacked: what the two lists alone already refuse, and the room it takes.
        checkKeymint(sha(from), sha(to), "the installed set");
        if (trial != null) checkKeymint(sha(parse(read(new File(old, "overlay.list")))), sha(to),
                "the last set that reached the desktop");
        long present = 0;
        for (String p : touched) present += new File(guest, p).length();
        if (files.getUsableSpace() < 3 * present + (128L << 20)) throw new Refused("not enough free space");
        try {
            stage(list, to);
            checkKeys(installed(), updated(from, to), "the installed set");
            keep(touched, have, trial != null);
            View good = lastGood();
            checkGood(good);
            // The way back goes from the new set to the last good one, not the installed one while that is on trial.
            checkKeys(good, updated(from, to), "the last set that reached the desktop");
            begin("new", hash);
            return finish();
        } finally {
            if (!marker().isFile()) deleteTree(fresh);
        }
    }

    /** Applies what the marker names. When the new set cannot be applied twice, goes back instead: old/ was complete
     *  before the marker was written. A power cut or a kill in between is not a failure. */
    private String finish() throws IOException {
        String[] what = read(marker()).trim().split(" ");
        try {
            return apply(what[0]);
        } catch (Refused e) {
            throw e;
        } catch (IOException e) {
            if (!what[0].equals("new")) throw e;
            File once = new File(root, "failed-once");
            if (!once.isFile() && noted(once)) throw e;  // the first time; if it cannot even be noted, go back now
            // Renamed into place, not written: this also works on a full disk. new/ goes first, to make room.
            step.at("go back");
            Files.move(new File(root, "apply-back").toPath(), marker().toPath(), StandardCopyOption.ATOMIC_MOVE);
            sync(root);
            deleteTree(fresh);
            return apply("old") + " (the new files could not be applied: " + e.getMessage() + ")";
        }
    }

    private static boolean noted(File f) {
        try {
            Files.createFile(f.toPath());
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    /** A path that is a folder in the guest, or lies under a file, cannot be replaced by rename. */
    private void refuseShapes(Set<String> paths) throws IOException {
        for (String p : paths) {
            File f = new File(guest, p);
            if (Files.isDirectory(f.toPath(), LinkOption.NOFOLLOW_LINKS)) throw new Refused("a folder in the guest: " + p);
            for (File dir = f.getParentFile(); !dir.equals(guest); dir = dir.getParentFile()) {
                if (dir.isFile()) throw new Refused("a file in the guest where a folder is needed: " + p);
            }
        }
    }

    private static String sha(Map<String, String[]> list) {
        String[] e = list.get(KEYMINT);
        return e == null ? "none" : e[0];
    }

    private void checkKeymint(String a, String b, String which) throws Refused {
        if (!a.equals(b) && !testedKeymints.contains(new HashSet<>(Arrays.asList(a, b)))) {
            throw new Refused("KeyMint programs not tested with keys against " + which + ": " + a + " / " + b);
        }
    }

    /** The guest reached its desktop: the applied set is the good one now. */
    void desktopReached() throws IOException {
        if (marker().isFile() || !new File(root, "trial").isFile()) return;
        step.at("trial done");
        Files.delete(new File(root, "trial").toPath());
        sync(root);
        deleteTree(old);
        deleteTree(fresh);
    }

    /** The guest ended by itself before its desktop. Not for the user closing the app or the system ending it. */
    void startFailed() throws IOException {
        String[] trial = trial();
        if (trial != null) write(new File(root, "trial"), trial[0] + " " + (Integer.parseInt(trial[1]) + 1) + "\n");
    }

    private File marker() { return new File(root, "apply"); }

    private String[] trial() throws IOException {
        File f = new File(root, "trial");
        return f.isFile() ? read(f).trim().split(" ") : null;
    }

    /** Refuses a path that is the image's, that leaves the guest, or whose folders are not real folders. */
    private void refuseImagePaths(Set<String> paths) throws IOException {
        Set<String> image = new HashSet<>();
        for (String l : text("sha-guest.txt").split("\n")) {
            int at = l.indexOf("  ");
            if (at > 0) image.add(l.substring(at + 2).replaceFirst("^\\./", ""));
        }
        for (String l : text("tree.txt").split("\n")) {
            int at = l.indexOf(" -> ");
            if (l.startsWith("l ") && at > 0) image.add(l.substring(2, at).replaceFirst("^\\./", ""));
        }
        for (String p : paths) {
            if (p.isEmpty() || p.startsWith("/") || ("/" + p + "/").contains("/../") || ("/" + p + "/").contains("/./")
                    || p.equals("data") || p.startsWith("data/")) {
                throw new Refused("not a path of ours: " + p);
            }
            if (image.contains(p)) throw new Refused("a file or link of the image: " + p);
            for (File d = new File(guest, p).getParentFile(); !d.equals(guest); d = d.getParentFile()) {
                if (Files.isSymbolicLink(d.toPath())) throw new Refused("a folder on the way is a link: " + p);
            }
        }
    }

    /** files/overlay/new: every file of the list, with its bytes and mode checked and on the disk. */
    private void stage(String list, Map<String, String[]> to) throws IOException {
        step.at("clear new");
        deleteTree(fresh);
        Set<String> seen = new HashSet<>();
        try (ZipInputStream z = new ZipInputStream(assets.open("overlay.zip"))) {
            for (ZipEntry e; (e = z.getNextEntry()) != null; ) {
                String name = e.getName();
                if (e.isDirectory() || name.equals(".modes")) continue;
                String[] want = to.get(name);
                if (want == null) throw new Refused("in the overlay but not in its list: " + name);
                byte[] data = bytes(z);
                if (!sha(data).equals(want[0])) throw new Refused("not the bytes of the list: " + name);
                put(new File(fresh, name), data, Integer.parseInt(want[1], 8));
                seen.add(name);
            }
        }
        if (seen.size() != to.size()) throw new Refused("the overlay lacks " + (to.size() - seen.size()) + " files of its list");
        put(new File(fresh, "overlay.list"), list.getBytes(StandardCharsets.UTF_8), 0600);
        // Made on the device from the property contexts: ours from the new set, the others from the image.
        List<File> contexts = new ArrayList<>();
        for (String c : CONTEXTS) contexts.add(to.containsKey(c) ? new File(fresh, c) : new File(guest, c));
        put(new File(fresh, PROPERTY_INFO), PropInfo.serialize(contexts), 0644);
        syncTree(fresh);
    }

    /** Where a path of one set of ours lies, or would lie. */
    private interface View {
        File at(String path);
    }

    private View installed() { return p -> new File(guest, p); }

    /** The guest as it will be: the new files, without those the new list drops. */
    private View updated(Map<String, String[]> from, Map<String, String[]> to) {
        return p -> to.containsKey(p) ? new File(fresh, p)
                : from.containsKey(p) ? new File(fresh, "dropped/" + p) : new File(guest, p);
    }

    /** The guest as the way back would leave it. */
    private View lastGood() throws IOException {
        Set<String> absent = new HashSet<>(Arrays.asList(read(new File(old, "absent")).split("\n")));
        return p -> {
            File copy = new File(old, "files/" + p);
            return copy.isFile() ? copy : absent.contains(p) ? new File(old, "absent-files/" + p) : new File(guest, p);
        };
    }

    /** What the way back would restore is what that set's list says, but for the files the start script writes. */
    private void checkGood(View good) throws IOException {
        for (Map.Entry<String, String[]> e : parse(read(new File(old, "overlay.list"))).entrySet()) {
            if (START_WRITES.contains(e.getKey())) continue;
            File f = good.at(e.getKey());
            if (!shaIfFile(f).equals(e.getValue()[0]) || mode(f) != Integer.parseInt(e.getValue()[1], 8)) {
                throw new Refused("a file of the guest is not the one of its list: " + e.getKey());
            }
        }
    }

    private void checkKeys(View from, View to, String which) throws IOException {
        Map<String, String> before = bound(from, null), after = bound(to, new File(files, "tune.prop"));
        if (!before.equals(after)) {
            throw new Refused("values that keys are bound to differ from " + which + ": " + before + " / " + after);
        }
        checkKeymint(shaIfFile(from.at(KEYMINT)), shaIfFile(to.at(KEYMINT)), which);
        if (!shaIfFile(from.at(KEYMINT_RC)).equals(shaIfFile(to.at(KEYMINT_RC)))) {
            throw new Refused("the KeyMint service file differs from " + which);
        }
        if (!keyHals(from.at(VINTF)).equals(keyHals(to.at(VINTF)))) {
            throw new Refused("the KeyMint entries of the vintf manifest differ from " + which);
        }
    }

    /** The bound values the guest's init would end up with; `tune` is appended to the last file at each start. */
    private static Map<String, String> bound(View set, File tune) throws IOException {
        List<File> order = new ArrayList<>();
        for (String p : PROPS) order.add(set.at(p));
        if (tune != null) order.add(tune);
        Map<String, String> values = new java.util.TreeMap<>();
        for (File f : order) {
            if (!f.isFile()) continue;
            for (String line : read(f).split("\n")) {
                int at = line.indexOf('=');
                if (at > 0 && BOUND.contains(line.substring(0, at).trim())) {
                    values.put(line.substring(0, at).trim(), line.substring(at + 1).trim());
                }
            }
        }
        return values;
    }

    private static List<String> keyHals(File vintf) throws IOException {
        List<String> found = new ArrayList<>();
        if (!vintf.isFile()) return found;
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("(?s)<hal\\b.*?</hal>").matcher(read(vintf));
        while (m.find()) {
            String hal = m.group();
            if (hal.contains("security.keymint") || hal.contains("security.sharedsecret")
                    || hal.contains("security.secureclock")) found.add(hal.replaceAll("\\s+", ""));
        }
        java.util.Collections.sort(found);
        return found;
    }

    /** files/overlay/old: the guest's files as they are, for every path about to change. While a set is on trial, old/
     *  already holds the last good one: only paths it does not know yet are added. */
    private void keep(Set<String> touched, String guestList, boolean onTrial) throws IOException {
        File absentFile = new File(old, "absent");
        if (!onTrial) {
            step.at("clear old");
            deleteTree(old);
        }
        Set<String> absent = new TreeSet<>();
        if (absentFile.isFile()) for (String p : read(absentFile).split("\n")) if (!p.isEmpty()) absent.add(p);
        for (String p : touched) {
            File have = new File(guest, p), copy = new File(old, "files/" + p);
            if (copy.isFile() || absent.contains(p)) continue;
            if (have.isFile()) {
                // Under another name first, outside old/files: a half copy must not look like the old file.
                File half = new File(old, "copy.rhnew");
                put(half, Files.readAllBytes(have.toPath()), mode(have));
                step.at("keep " + p);
                mkdirs(copy.getParentFile());
                Files.move(half.toPath(), copy.toPath(), StandardCopyOption.ATOMIC_MOVE);
            } else {
                absent.add(p);
            }
        }
        write(absentFile, String.join("\n", absent) + "\n");
        if (!new File(old, "overlay.list").isFile()) {
            write(new File(old, "overlay.list"), guestList);
        }
        long need = size(old) + size(fresh);
        if (files.getUsableSpace() < 2 * need + (64L << 20)) throw new Refused("not enough free space: " + need + " bytes");
        syncTree(old);
    }

    private void begin(String which, String hash) throws IOException {
        Files.deleteIfExists(new File(root, "failed-once").toPath());
        if (which.equals("new")) write(new File(root, "apply-back"), "old " + hash + "\n");
        step.at("marker");
        write(marker(), which + " " + hash + "\n");
    }

    /** May be cut off anywhere and run again. Reads only files/overlay, never the app. */
    private String apply(String which) throws IOException {
        String hash = read(marker()).trim().split(" ")[1];
        boolean back = which.equals("old");
        File source = back ? old : fresh;
        String list = read(new File(source, "overlay.list"));
        File base = back ? new File(old, "files") : fresh;
        Set<File> dirs = new HashSet<>();
        Set<String> gone = new TreeSet<>();
        if (back) {
            for (String p : read(new File(old, "absent")).split("\n")) if (!p.isEmpty()) gone.add(p);
        } else {
            File now = new File(guest, "overlay.list");
            for (String p : parse(read(now)).keySet()) if (!parse(list).containsKey(p)) gone.add(p);
        }
        if (base.isDirectory()) {
            for (String p : filesUnder(base)) {
                if (!back && p.equals("overlay.list")) continue;
                File from = new File(base, p), to = new File(guest, p);
                step.at("replace " + p);
                mkdirs(to.getParentFile());
                File tmp = new File(to.getPath() + ".rhnew");
                put(tmp, Files.readAllBytes(from.toPath()), mode(from));
                step.at("move " + p);
                Files.move(tmp.toPath(), to.toPath(), StandardCopyOption.ATOMIC_MOVE);
                dirs.add(to.getParentFile());
            }
        }
        for (String p : gone) {
            File to = new File(guest, p);
            step.at("delete " + p);
            Files.deleteIfExists(to.toPath());
            Files.deleteIfExists(new File(to.getPath() + ".rhnew").toPath());  // of an apply that failed
            if (to.getParentFile().isDirectory()) dirs.add(to.getParentFile());  // also for one deleted before a cut
        }
        for (File d : dirs) sync(d);
        step.at("force the full check");
        write(new File(files, "sha-force-full"), "overlay " + hash + "\n");
        Files.deleteIfExists(new File(files, "full-policy.stamp").toPath());
        step.at("list");
        write(new File(guest, "overlay.list"), list);
        step.at("trial");
        if (back) {
            write(new File(root, "refused"), hash + "\n");
            Files.deleteIfExists(new File(root, "trial").toPath());
        } else {
            write(new File(root, "trial"), hash + " 0\n");
        }
        step.at("marker gone");
        Files.delete(marker().toPath());
        sync(root);
        if (back) {
            deleteTree(old);
            deleteTree(fresh);
        }
        return back ? "went back to the old files" : "renewed " + parse(list).size() + " files";
    }

    /** "sha256  mode  path" per line, by path. */
    static Map<String, String[]> parse(String list) throws IOException {
        Map<String, String[]> out = new LinkedHashMap<>();
        for (String line : list.split("\n")) {
            if (line.isEmpty()) continue;
            String[] f = line.split("  ", 3);
            if (f.length != 3) throw new Refused("not a line of an overlay list: " + line);
            out.put(f[2], new String[] {f[0], f[1]});
        }
        return out;
    }

    private String text(String name) throws IOException {
        try (InputStream in = assets.open(name)) { return new String(bytes(in), StandardCharsets.UTF_8); }
    }

    private static byte[] bytes(InputStream in) throws IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[1 << 16];
        for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        return out.toByteArray();
    }

    private static String read(File f) throws IOException {
        return new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
    }

    static String sha(byte[] data) {
        try {
            StringBuilder s = new StringBuilder();
            for (byte b : MessageDigest.getInstance("SHA-256").digest(data)) s.append(String.format("%02x", b & 0xff));
            return s.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new AssertionError(e);
        }
    }

    private static String shaIfFile(File f) throws IOException {
        return f.isFile() ? sha(Files.readAllBytes(f.toPath())) : "none";
    }

    /** Folders for a file. The app's umask hides what it creates from group and others, which the guest needs. */
    private static void mkdirs(File dir) throws IOException {
        if (dir.isDirectory()) return;
        mkdirs(dir.getParentFile());
        Files.createDirectory(dir.toPath());
        chmod(dir, 0755);
        sync(dir.getParentFile());
    }

    /** A file with these bytes and this mode, on the disk when this returns. */
    private static void put(File f, byte[] data, int mode) throws IOException {
        mkdirs(f.getParentFile());
        Files.deleteIfExists(f.toPath());
        try (FileChannel c = FileChannel.open(f.toPath(), StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE)) {
            ByteBuffer b = ByteBuffer.wrap(data);
            while (b.hasRemaining()) c.write(b);
            chmod(f, mode);
            c.force(true);
        }
    }

    /** Replaces a small file in one step. */
    private static void write(File f, String text) throws IOException {
        File tmp = new File(f.getPath() + ".rhnew");
        put(tmp, text.getBytes(StandardCharsets.UTF_8), 0600);
        Files.move(tmp.toPath(), f.toPath(), StandardCopyOption.ATOMIC_MOVE);
        sync(f.getParentFile());
    }

    private static void sync(File dir) throws IOException {
        try (FileChannel c = FileChannel.open(dir.toPath(), StandardOpenOption.READ)) { c.force(true); }
    }

    private static void syncTree(File dir) throws IOException {
        Files.walkFileTree(dir.toPath(), new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult postVisitDirectory(Path d, IOException e) throws IOException {
                sync(d.toFile());
                return FileVisitResult.CONTINUE;
            }
        });
        sync(dir.getParentFile());
    }

    private static List<String> filesUnder(File dir) throws IOException {
        List<String> out = new ArrayList<>();
        Path base = dir.toPath();
        Files.walkFileTree(base, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path f, BasicFileAttributes a) {
                out.add(base.relativize(f).toString());
                return FileVisitResult.CONTINUE;
            }
        });
        java.util.Collections.sort(out);
        return out;
    }

    private static long size(File dir) throws IOException {
        long n = 0;
        if (dir.isDirectory()) for (String p : filesUnder(dir)) n += new File(dir, p).length();
        return n;
    }

    private static void deleteTree(File dir) throws IOException {
        if (Files.exists(dir.toPath(), LinkOption.NOFOLLOW_LINKS)) RootBuilder.delete(dir);
    }

    private static int mode(File f) throws IOException {
        Set<PosixFilePermission> s = Files.getPosixFilePermissions(f.toPath());
        int mode = 0;
        PosixFilePermission[] all = PosixFilePermission.values();
        for (int i = 0; i < 9; i++) if (s.contains(all[i])) mode |= 0400 >> i;
        return mode;
    }

    private static void chmod(File f, int mode) throws IOException {
        Set<PosixFilePermission> s = EnumSet.noneOf(PosixFilePermission.class);
        PosixFilePermission[] all = PosixFilePermission.values();
        for (int i = 0; i < 9; i++) if ((mode & (0400 >> i)) != 0) s.add(all[i]);
        Files.setPosixFilePermissions(f.toPath(), s);
    }
}
