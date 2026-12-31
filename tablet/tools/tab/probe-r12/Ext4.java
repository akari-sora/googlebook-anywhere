package dev.iml1s.googlebook.rehostboot;

import java.io.Closeable;
import java.io.File;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import static dev.iml1s.googlebook.rehostboot.RootBuilder.le16;
import static dev.iml1s.googlebook.rehostboot.RootBuilder.le32;

/** Read-only ext4 extractor for a small APEX payload (tools/inputs/ext4extract.py, in Java): files, directories and
 *  links, with extents or classic block maps. No journal replay, no inline data, no encryption. */
final class Ext4 implements Closeable {
    private static final int MAX_FILE = 64 << 20;
    private final RandomAccessFile f;
    private final int bs, ipg, isize, desc;
    private final long gdt;
    private final boolean is64;

    Ext4(File image) throws IOException {
        f = new RandomAccessFile(image, "r");
        byte[] sb = at(1024, 1024);
        if (le16(sb, 56) != 0xEF53) throw new IOException("not ext4: " + image);
        bs = 1024 << le32(sb, 24);
        ipg = (int) le32(sb, 40);
        isize = le32(sb, 76) >= 1 ? le16(sb, 88) : 128;
        long incompat = le32(sb, 96);
        if ((incompat & 0x8000) != 0 || bs > 65536 || ipg <= 0) throw new IOException("ext4 feature not supported");
        is64 = (incompat & 0x80) != 0;
        desc = is64 ? le16(sb, 254) : 32;
        gdt = (le32(sb, 20) + 1) * bs;
    }

    @Override public void close() throws IOException { f.close(); }

    private byte[] at(long off, int n) throws IOException {
        byte[] b = new byte[n];
        f.seek(off);
        f.readFully(b);
        return b;
    }

    private static final class Inode {
        int mode;
        int size;
        long flags;
        byte[] block;
    }

    private Inode inode(long ino) throws IOException {
        byte[] d = at(gdt + (ino - 1) / ipg * desc, desc);
        long table = le32(d, 8);
        if (is64 && desc >= 64) table |= le32(d, 40) << 32;
        byte[] raw = at(table * bs + (ino - 1) % ipg * isize, Math.min(isize, 256));
        Inode n = new Inode();
        n.mode = le16(raw, 0);
        long size = le32(raw, 4) | le32(raw, 108) << 32;
        if (size < 0 || size > MAX_FILE) throw new IOException("ext4 file too large: " + size);
        n.size = (int) size;
        n.flags = le32(raw, 32);
        n.block = Arrays.copyOfRange(raw, 40, 100);
        return n;
    }

    /** {logical block, physical block (0: reads as zeros), length} */
    private void extents(byte[] node, int depthLimit, List<long[]> out) throws IOException {
        if (le16(node, 0) != 0xF30A || depthLimit < 0) throw new IOException("bad extent header");
        int entries = le16(node, 2), depth = le16(node, 6);
        for (int k = 0; k < entries; k++) {
            int e = 12 + 12 * k;
            if (depth == 0) {
                int len = le16(node, e + 4);
                long phys = (long) le16(node, e + 6) << 32 | le32(node, e + 8);
                if (len > 32768) out.add(new long[] {le32(node, e), 0, len - 32768});
                else out.add(new long[] {le32(node, e), phys, len});
            } else {
                long child = le32(node, e + 4) | (long) le16(node, e + 8) << 32;
                extents(at(child * bs, bs), depthLimit - 1, out);
            }
        }
    }

    private void blocks(long blk, int level, long base, List<long[]> out) throws IOException {
        if (blk == 0) return;
        byte[] sub = at(blk * bs, bs);
        long span = 1;
        for (int i = 1; i < level; i++) span *= bs / 4;
        for (int i = 0; i < bs / 4; i++) {
            if (level == 1) out.add(new long[] {base + i, le32(sub, 4 * i), 1});
            else blocks(le32(sub, 4 * i), level - 1, base + i * span, out);
        }
    }

    private byte[] data(Inode n) throws IOException {
        List<long[]> runs = new ArrayList<>();
        if ((n.flags & 0x80000) != 0) {
            extents(n.block, 5, runs);
        } else {
            for (int i = 0; i < 12; i++) runs.add(new long[] {i, le32(n.block, 4 * i), 1});
            long per = bs / 4;
            blocks(le32(n.block, 48), 1, 12, runs);
            blocks(le32(n.block, 52), 2, 12 + per, runs);
            blocks(le32(n.block, 56), 3, 12 + per + per * per, runs);
        }
        byte[] buf = new byte[n.size];
        for (long[] r : runs) {
            long start = r[0] * bs;
            if (start >= n.size || r[1] == 0) continue;
            int len = (int) Math.min(r[2] * bs, n.size - start);
            f.seek(r[1] * bs);
            f.readFully(buf, (int) start, len);
        }
        return buf;
    }

    void extract(File into) throws IOException { extract(2, into, 0); }

    private void extract(long ino, File into, int level) throws IOException {
        if (level > 32) throw new IOException("ext4 tree too deep");
        byte[] d = data(inode(ino));
        for (int i = 0; i + 8 <= d.length; ) {
            long child = le32(d, i);
            int rec = le16(d, i + 4), len = d[i + 6] & 255;
            if (rec < 8) break;
            String name = new String(d, i + 8, len, StandardCharsets.UTF_8);
            i += rec;
            if (child == 0 || name.equals(".") || name.equals("..") || level == 0 && name.equals("lost+found")) continue;
            if (name.isEmpty() || name.indexOf('/') >= 0) throw new IOException("bad name in ext4 image");
            Inode n = inode(child);
            File p = new File(into, name);
            int kind = n.mode & 0xF000;
            if (kind == 0x4000) {
                if (!p.isDirectory() && !p.mkdirs()) throw new IOException("cannot make " + p);
                extract(child, p, level + 1);
                chmod(p, n.mode | 0700);
            } else if (kind == 0x8000) {
                Files.write(p.toPath(), data(n));
                chmod(p, n.mode);
            } else if (kind == 0xA000) {
                byte[] target = n.size < 60 && (n.flags & 0x80000) == 0 ? Arrays.copyOf(n.block, n.size) : data(n);
                Files.createSymbolicLink(p.toPath(), java.nio.file.Paths.get(new String(target, StandardCharsets.UTF_8)));
            }
        }
    }

    private static void chmod(File p, int mode) throws IOException {
        java.util.Set<java.nio.file.attribute.PosixFilePermission> s =
                java.util.EnumSet.noneOf(java.nio.file.attribute.PosixFilePermission.class);
        java.nio.file.attribute.PosixFilePermission[] all = java.nio.file.attribute.PosixFilePermission.values();
        for (int i = 0; i < 9; i++) if ((mode & (0400 >> i)) != 0) s.add(all[i]);
        Files.setPosixFilePermissions(p.toPath(), s);
    }
}
