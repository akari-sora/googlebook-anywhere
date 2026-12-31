package dev.iml1s.googlebook.rehostboot;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.DataFormatException;
import java.util.zip.Inflater;

/** The partition images of Google's recovery ZIP, made on the device from Google's server (or a file the user picked).
 *  The plan (tools/import/make_plan.py) names the byte ranges to read, a sha256 for every chunk of them and the
 *  partitions inside. A chunk is checked before a byte of it reaches the decoder, and a partition image gets its name
 *  only when its own sum is right. Verified chunks stay on disk until their partitions are done, so a stopped import
 *  goes on at the next missing chunk. No Android classes here: the same code runs in a host test. */
final class Importer {
    /** Bytes [from, from+length) of the recovery ZIP. */
    interface Source {
        InputStream open(long from, long length) throws IOException;
    }

    interface Progress {
        void at(String stage, long done, long total);
    }

    /** A chunk or an image that is not what the plan pinned. Nothing built from it is kept. */
    static final class WrongBytes extends IOException {
        private static final long serialVersionUID = 1L;
        WrongBytes(String what) { super(what); }
    }

    static final class Part {
        final String name, sha;
        final long offset, length;
        Part(String name, long offset, long length, String sha) {
            this.name = name; this.offset = offset; this.length = length; this.sha = sha;
        }
    }

    static final class Range {
        final long from, length, raw;
        final List<String> sums = new ArrayList<>();
        final List<Part> parts = new ArrayList<>();
        Range(long from, long length, long raw) { this.from = from; this.length = length; this.raw = raw; }
    }

    static final class Plan {
        String url, etag;
        long size;
        int chunk;
        final List<Range> ranges = new ArrayList<>();

        static Plan parse(String text) throws IOException {
            Plan p = new Plan();
            Range r = null;
            for (String line : text.split("\n")) {
                String[] w = line.trim().split(" ");
                switch (w[0]) {
                    case "": break;
                    case "url": p.url = w[1]; break;
                    case "etag": p.etag = w[1]; break;
                    case "size": p.size = Long.parseLong(w[1]); break;
                    case "chunk": p.chunk = Integer.parseInt(w[1]); break;
                    case "range":
                        r = new Range(Long.parseLong(w[1]), Long.parseLong(w[2]), Long.parseLong(w[3]));
                        p.ranges.add(r);
                        break;
                    case "sha": r.sums.add(w[1]); break;
                    case "part": r.parts.add(new Part(w[1], Long.parseLong(w[2]), Long.parseLong(w[3]), w[4])); break;
                    default: throw new IOException("plan: unknown line " + w[0]);
                }
            }
            if (p.url == null || p.chunk <= 0 || p.ranges.isEmpty()) throw new IOException("plan: incomplete");
            for (Range x : p.ranges) {
                if (x.sums.size() != (x.length + p.chunk - 1) / p.chunk) throw new IOException("plan: chunk sums missing");
            }
            return p;
        }

        long download() {
            long n = 0;
            for (Range r : ranges) n += r.length;
            return n;
        }
    }

    /** The server answered, but not with the pinned file: its length or ETag is another one. */
    static final class Changed extends IOException {
        private static final long serialVersionUID = 1L;
        Changed(String what) { super(what); }
    }

    static Source http(Plan plan) {
        return (from, length) -> {
            HttpURLConnection c = (HttpURLConnection) new URL(plan.url).openConnection();
            c.setInstanceFollowRedirects(false);
            c.setConnectTimeout(30_000);
            c.setReadTimeout(60_000);
            c.setRequestProperty("Range", "bytes=" + from + "-" + (from + length - 1));
            c.setRequestProperty("Accept-Encoding", "identity");
            c.setRequestProperty("User-Agent", "GooglebookAnywhere");
            int code = c.getResponseCode();
            String problem = changed(plan, code, c.getHeaderField("ETag"), c.getHeaderField("Content-Range"));
            if (problem != null || code != 206) {
                c.disconnect();
                if (problem != null) throw new Changed(problem);
                throw new IOException("the server answered " + code + " instead of a range");
            }
            return c.getInputStream();
        };
    }

    /** Why an answer says that the file is another one, or null. Errors of the server or the network are not that. */
    static String changed(Plan plan, int code, String etag, String contentRange) {
        if (code == 200 || code == 404 || code == 410 || code == 416) return "the server answered " + code;
        if (code != 206) return null;
        if (plan.etag != null && etag != null && !etag.equals(plan.etag)) return "its ETag is " + etag;
        if (contentRange != null && !contentRange.endsWith("/" + plan.size)) return "its length changed: " + contentRange;
        return null;
    }

    static Source file(java.nio.channels.FileChannel ch) {
        return (from, length) -> {
            if (ch.size() < from + length) throw new IOException("the chosen file is too short");
            ch.position(from);
            return new java.io.FilterInputStream(java.nio.channels.Channels.newInputStream(ch)) {
                @Override public void close() {}   // the channel is the caller's
            };
        };
    }

    private final Plan plan;
    private final Source source;
    private final File work;
    private final Progress progress;
    private long fetched;

    Importer(Plan plan, Source source, File work, Progress progress) {
        this.plan = plan; this.source = source; this.work = work; this.progress = progress;
    }

    File image(String part) { return new File(work, part + ".img"); }

    /** Makes the images of one range, unless they are all there already. */
    void build(int index) throws IOException, InterruptedException {
        Range r = plan.ranges.get(index);
        boolean done = true;
        for (Part p : r.parts) done &= image(p.name).isFile() && image(p.name).length() == p.length;
        if (done) return;
        if (!work.isDirectory() && !work.mkdirs()) throw new IOException("cannot make " + work);
        // All chunks first: the network is needed once, and a stop loses at most one chunk.
        for (int i = 0; i < r.sums.size(); i++) chunk(index, i);
        inflate(index, r);
        for (int i = 0; i < r.sums.size(); i++) chunkFile(index, i).delete();
    }

    private File chunkFile(int range, int i) { return new File(work, "r" + range + "." + i); }

    /** The chunk's bytes, checked: from disk when they are there and right, else fetched (twice at most). */
    private byte[] chunk(int range, int i) throws IOException, InterruptedException {
        Range r = plan.ranges.get(range);
        long at = (long) i * plan.chunk;
        int n = (int) Math.min(plan.chunk, r.length - at);
        File f = chunkFile(range, i);
        byte[] data = new byte[n];
        if (f.length() == n) {
            try (InputStream in = new FileInputStream(f)) { readFully(in, data); }
            if (sha(data).equals(r.sums.get(i))) return data;
            f.delete();
        }
        for (int attempt = 0; ; attempt++) {
            if (Thread.interrupted()) throw new InterruptedException();
            try (InputStream in = source.open(r.from + at, n)) {
                readFully(in, data);
                if (!sha(data).equals(r.sums.get(i))) throw new WrongBytes("part " + i + " of the download is not Google's file");
                File part = new File(f.getPath() + ".part");
                try (OutputStream out = new FileOutputStream(part)) { out.write(data); }
                if (!part.renameTo(f)) throw new IOException("cannot keep " + f);
                fetched += n;
                progress.at("download", fetched, plan.download());
                return data;
            } catch (Changed e) {
                throw e;
            } catch (IOException e) {
                if (attempt >= (e instanceof WrongBytes ? 1 : 4)) throw e;
                Thread.sleep(2000L * (attempt + 1));
            }
        }
    }

    private void inflate(int index, Range r) throws IOException, InterruptedException {
        RandomAccessFile[] out = new RandomAccessFile[r.parts.size()];
        MessageDigest[] sums = new MessageDigest[r.parts.size()];
        long end = 0, total = 0, written = 0;
        Inflater z = new Inflater(true);
        try {
            for (int k = 0; k < out.length; k++) {
                Part p = r.parts.get(k);
                out[k] = new RandomAccessFile(new File(work, p.name + ".img.part"), "rw");
                out[k].setLength(0);
                out[k].setLength(p.length);
                sums[k] = digest();
                end = Math.max(end, p.offset + p.length);
                total += p.length;
            }
            byte[] buf = new byte[1 << 20];
            long pos = r.raw;
            for (int next = 0; pos < end; ) {
                if (z.needsInput()) {
                    if (next >= r.sums.size()) throw new WrongBytes("the download ends before the partitions do");
                    z.setInput(chunk(index, next++));
                }
                int n;
                try {
                    n = z.inflate(buf);
                } catch (DataFormatException e) {
                    throw new WrongBytes("the download does not unpack: " + e.getMessage());
                }
                if (n == 0 && z.finished()) throw new WrongBytes("the stream ends before the partitions do");
                for (int k = 0; k < out.length; k++) {
                    Part p = r.parts.get(k);
                    long lo = Math.max(p.offset, pos), hi = Math.min(p.offset + p.length, pos + n);
                    if (lo >= hi) continue;
                    int off = (int) (lo - pos), len = (int) (hi - lo);
                    sums[k].update(buf, off, len);
                    if (!zero(buf, off, len)) {   // holes stay holes
                        out[k].seek(lo - p.offset);
                        out[k].write(buf, off, len);
                    }
                    written += len;
                }
                pos += n;
                progress.at("unpack", written, total);
                if (Thread.interrupted()) throw new InterruptedException();
            }
            for (int k = 0; k < out.length; k++) {
                Part p = r.parts.get(k);
                out[k].close();
                File tmp = new File(work, p.name + ".img.part");
                if (!hex(sums[k].digest()).equals(p.sha)) {
                    tmp.delete();
                    throw new WrongBytes(p.name + " is not the pinned image");
                }
                if (!tmp.renameTo(image(p.name))) throw new IOException("cannot keep " + image(p.name));
            }
        } finally {
            z.end();
            for (RandomAccessFile f : out) if (f != null) f.close();
        }
    }

    private static boolean zero(byte[] b, int off, int len) {
        for (int i = off; i < off + len; i++) if (b[i] != 0) return false;
        return true;
    }

    private static void readFully(InputStream in, byte[] data) throws IOException {
        for (int got = 0; got < data.length; ) {
            int n = in.read(data, got, data.length - got);
            if (n < 0) throw new IOException("the data stopped after " + got + " of " + data.length + " bytes");
            got += n;
        }
    }

    private static MessageDigest digest() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new AssertionError(e);
        }
    }

    static String sha(byte[] data) { return hex(digest().digest(data)); }

    static String hex(byte[] b) {
        StringBuilder s = new StringBuilder(b.length * 2);
        for (byte x : b) s.append(Character.forDigit((x >> 4) & 15, 16)).append(Character.forDigit(x & 15, 16));
        return s.toString();
    }
}
