// SPDX-License-Identifier: Apache-2.0
/*
 * rhimage: makes the Terminal's Debian tree out of the files that Google's own installer left in the user's folder.
 *
 *   rhimage make LINUXDIR DEB OWNDIR   LINUXDIR/root_part (ext4) and LINUXDIR/cidata.iso -> DEB/root, DEB/tawcroot/owners
 *                [wait]                ... begins, when there is something to do, only at the end of stdin
 *   rhimage tidy TERMDIR GUESTROOT     deletes what is left of cut calls, removed users and undone installations
 *   rhimage list IMAGE                 every name with mode, owner, size, time, sum (tests)
 *   rhimage sums IMAGE ISO             the lines of rhimage_sums.h (after a new image was looked at)
 *
 * Only the image whose sums are in rhimage_sums.h is taken; anything else ends with one line and nothing written. The
 * app stretches root_part before it starts the VM, so the sums cover the first RHIMAGE_BYTES and the file may be longer.
 * All work goes into DEB.new: the tree, its checks, last the mark .rh-image. Then all of it is written to the disk, and
 * one rename makes it DEB. So a DEB made here always is whole and has its mark; what a cut leaves behind is only
 * DEB.new, which the next call deletes. One call at a time (DEB.lock); the second one waits and then finds the tree.
 *
 * A tree belongs to one installation: the time of LINUXDIR/completed, which the app writes once at the end of an install,
 * stands in DEB/.rh-install. The app's "reset" takes that file away, so after it the old tree goes too and the next
 * install gets a new one. When the person asked the app to keep a backup (root_part_backup, which here is only the
 * unused image), the old tree stays as DEB.backup: the person's files are in it.
 *
 * Owners go into the layer's store (owners_table.h), as every file on the host belongs to the app. Second names of a
 * file (hard links) become files of their own: an app may not make hard links. Extended attributes (file capabilities)
 * are not taken over, the layer has no use for them.
 */
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64
#include <arm_neon.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/param.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

#include "../../third_party/tawcroot/include/owners_table.h"
#include "rhimage_sums.h"

enum { OK = 0, E_USAGE = 64, E_OTHER_IMAGE = 65, E_NO_ROOM = 66, E_FORMAT = 67, E_IO = 68 };
#define CHUNK (64u << 20)
#define SPARE (512ull << 20)   /* stays free beside the tree: below about 500 MB Android itself runs short */
#define PATHS 4096
#ifdef __APPLE__
#define RSS_UNIT (1 << 20)     /* getrusage counts bytes there, KB elsewhere */
#else
#define RSS_UNIT 1024
#endif

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

static void say(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	flockfile(stdout);
	printf("rhimage: ");
	vprintf(fmt, ap);
	putchar('\n');
	fflush(stdout);
	funlockfile(stdout);
	va_end(ap);
}

__attribute__((noreturn, format(printf, 2, 3))) static void die(int code, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	flockfile(stdout);
	printf("rhimage: STOP: ");
	vprintf(fmt, ap);
	putchar('\n');
	fflush(stdout);
	_exit(code);
}

static void *need(void *p)
{
	if (!p) die(E_IO, "no memory");
	return p;
}

/* ---- SHA-256 with the CPU's instructions (every arm64 device that Android 14 runs on here has them) ---- */

static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };

__attribute__((target("sha2"))) static void sha_blocks(uint32_t h[8], const uint8_t *p, size_t blocks)
{
	uint32x4_t a = vld1q_u32(h), e = vld1q_u32(h + 4);
	for (; blocks--; p += 64) {
		uint32x4_t m[4], a0 = a, e0 = e;
		for (int i = 0; i < 4; i++) m[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
		for (int r = 0; r < 16; r++) {
			uint32x4_t w = vaddq_u32(m[r & 3], vld1q_u32(K + 4 * r)), t = a;
			if (r < 12)
				m[r & 3] = vsha256su1q_u32(vsha256su0q_u32(m[r & 3], m[(r + 1) & 3]), m[(r + 2) & 3], m[(r + 3) & 3]);
			a = vsha256hq_u32(a, e, w);
			e = vsha256h2q_u32(e, t, w);
		}
		a = vaddq_u32(a, a0);
		e = vaddq_u32(e, e0);
	}
	vst1q_u32(h, a);
	vst1q_u32(h + 4, e);
}

struct sha { uint32_t h[8]; uint8_t rest[64]; size_t n; uint64_t len; };

static void sha_init(struct sha *s)
{
	static const uint32_t h0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
	memcpy(s->h, h0, sizeof h0);
	s->n = 0;
	s->len = 0;
}

static void sha_add(struct sha *s, const void *d, size_t n)
{
	const uint8_t *p = d;
	s->len += n;
	if (s->n) {
		size_t k = 64 - s->n < n ? 64 - s->n : n;
		memcpy(s->rest + s->n, p, k);
		s->n += k, p += k, n -= k;
		if (s->n < 64) return;
		sha_blocks(s->h, s->rest, 1);
		s->n = 0;
	}
	sha_blocks(s->h, p, n / 64);
	memcpy(s->rest, p + n / 64 * 64, n % 64);
	s->n = n % 64;
}

static void sha_hex(struct sha *s, char out[65])
{
	uint64_t bits = s->len * 8;
	uint8_t pad[72] = { 0x80 };
	size_t k = (s->n < 56 ? 56 : 120) - s->n;
	for (int i = 0; i < 8; i++) pad[k + (size_t)i] = (uint8_t)(bits >> (56 - 8 * i));
	sha_add(s, pad, k + 8);
	for (int i = 0; i < 8; i++) snprintf(out + 8 * i, 9, "%08x", s->h[i]);
}

/* ---- threads: every worker takes the next number until none is left ---- */

struct pool { void (*fn)(size_t); size_t next, n; };

static void *pool_run(void *arg)
{
	struct pool *p = arg;
	size_t i;
	while ((i = __atomic_fetch_add(&p->next, 1, __ATOMIC_RELAXED)) < p->n) p->fn(i);
	return NULL;
}

static void in_parallel(void (*fn)(size_t), size_t n, int most)
{
	struct pool p = { fn, 0, n };
	pthread_t t[8];
	int k = 0;
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	while (k + 1 < most && k + 1 < cpus && !pthread_create(&t[k], NULL, pool_run, &p)) k++;
	pool_run(&p);
	while (k) pthread_join(t[--k], NULL);
}

/* ---- the image ----
 *
 * `make` does not map it. 3 GB through the page cache push out the pages of every other process, and each start of one then waits
 * for the disk: 3 to 8 s in place of 0.4 s (measured in the guest). So it is read past the cache, by few readers. First all of it,
 * for the sums; then, 64 MB at a time, into memory: compared with their sum once more, and the files are written out of that memory.
 * What tells names and places is copied once (at()) and compared with the same bytes when their 64 MB come by. So nothing is used
 * that is not what the sums were taken of. */

static const uint8_t *g_img;   /* make: room for all of it, filled only where at() was asked */
static uint64_t g_bytes;     /* what the sums cover, and all that is read */
static int g_fd = -1, g_past = -1;   /* make: the image, and the image past the page cache */
static uint8_t *g_had;       /* make: one for each GRAIN of g_img that is filled */
#define GRAIN (16u << 10)
#define STEP (1u << 20)      /* one read */
#define READERS 4
#define WRITERS 3            /* each holds 64 MB */
static uint32_t g_bs, g_ipg, g_isize, g_dsize;
static const uint8_t *g_gdt;

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)le16(p) | (uint32_t)le16(p + 2) << 16; }

static void image_open(const char *path)
{
	struct stat st;
	g_fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (g_fd < 0 || fstat(g_fd, &st) || !S_ISREG(st.st_mode)) die(E_OTHER_IMAGE, "%s: %s", path, g_fd < 0 ? strerror(errno) : "not a file");
	if ((uint64_t)st.st_size < RHIMAGE_BYTES)
		die(E_OTHER_IMAGE, "root_part has %llu bytes, %llu are expected", (unsigned long long)st.st_size, (unsigned long long)RHIMAGE_BYTES);
	g_bytes = RHIMAGE_BYTES;
	g_had = need(calloc(1, (size_t)(g_bytes / GRAIN) + 1));
	void *p = mmap(NULL, (size_t)g_bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
	if (p == MAP_FAILED) die(E_IO, "no memory");
	g_img = p;
#ifdef O_DIRECT
	g_past = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_DIRECT);
#endif
	if (g_past < 0) say("root_part is read through the page cache");
}

/* A short read goes on. Where the file system refuses to read past the cache, also at an odd place after a short read, the common
 * way takes over and gives the pages back at once. */
static void image_read(uint8_t *b, uint64_t len, uint64_t off, int past)
{
	int fd = past && g_past >= 0 ? g_past : g_fd;
	while (len) {
		ssize_t n = pread(fd, b, (size_t)MIN(len, STEP), (off_t)off);
		if (n < 0 && errno == EINTR) continue;
		if (n < 0 && errno == EINVAL && fd != g_fd) {
			static int told;
			if (!__atomic_exchange_n(&told, 1, __ATOMIC_RELAXED)) say("root_part is read through the page cache here");
			fd = g_fd;
			continue;
		}
		if (n <= 0) die(E_IO, "root_part: %s", n ? strerror(errno) : "it became shorter");
#ifdef POSIX_FADV_DONTNEED
		if (past) posix_fadvise(fd, (off_t)off, n, POSIX_FADV_DONTNEED);     /* f2fs can take O_DIRECT and use the cache without a word */
#endif
		b += n, off += (uint64_t)n, len -= (uint64_t)n;
	}
}

static const uint8_t *inside(uint64_t off, uint64_t len)
{
	if (off > g_bytes || len > g_bytes - off) die(E_FORMAT, "a place outside the image: %llu", (unsigned long long)off);
	return g_img + off;
}

/* The bytes at p, which inside() gave: copied from the file if they are not here yet. Only the one thread that walks asks. */
static const uint8_t *filled(const uint8_t *p, uint64_t len)
{
	uint64_t off = (uint64_t)(p - g_img);
	for (uint64_t k = off / GRAIN; g_had && k * GRAIN < off + len; k++) {
		if (g_had[k]) continue;
		image_read((uint8_t *)(uintptr_t)g_img + k * GRAIN, MIN(GRAIN, g_bytes - k * GRAIN), k * GRAIN, 0);
		g_had[k] = 1;
	}
	return p;
}

static const uint8_t *at(uint64_t off, uint64_t len) { return filled(inside(off, len), len); }

static const uint8_t *map(const char *path, uint64_t *size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) die(E_OTHER_IMAGE, "%s: %s", path, fd < 0 ? strerror(errno) : "not a file");
	*size = (uint64_t)st.st_size;
	const uint8_t *p = st.st_size ? mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
	if (p == MAP_FAILED) die(E_IO, "%s: cannot be read", path);
	close(fd);
	return p;
}

static char (*g_chunk)[65];

static uint8_t *room_for(size_t n)     /* aligned as reads past the cache want it */
{
	void *p;
	if (posix_memalign(&p, 16384, n)) die(E_IO, "no memory");
	return p;
}

/* Reads piece i, all of it into b (`whole`) or one STEP after the other into the same place, and takes its sum on the way. */
static uint64_t chunk_read(size_t i, uint8_t *b, int whole, char hex[65])
{
	struct sha s;
	uint64_t off = (uint64_t)i * CHUNK, n = MIN(CHUNK, g_bytes - off);
	sha_init(&s);
	for (uint64_t k = 0; k < n; k += STEP) {
		uint64_t m = MIN(STEP, n - k);
		uint8_t *to = whole ? b + k : b;
		image_read(to, m, off + k, 1);
		sha_add(&s, to, (size_t)m);
	}
	sha_hex(&s, hex);
	return n;
}

static void chunk_sum(size_t i)
{
	struct sha s;
	uint64_t off = (uint64_t)i * CHUNK;
	if (g_had) {
		uint8_t *b = room_for(STEP);
		chunk_read(i, b, 0, g_chunk[i]);
		free(b);
		return;
	}
	sha_init(&s);
	sha_add(&s, g_img + off, (size_t)MIN(CHUNK, g_bytes - off));
	sha_hex(&s, g_chunk[i]);
}

static size_t chunk_sums(void)
{
	size_t n = (size_t)((g_bytes + CHUNK - 1) / CHUNK);
	g_chunk = need(malloc(n * sizeof *g_chunk));
	in_parallel(chunk_sum, n, READERS);
	return n;
}

#define INCOMPAT_KNOWN (0x2 | 0x40 | 0x80 | 0x200 | 0x2000)   /* filetype, extents, 64bit, flex_bg, checksum seed */

static void ext4_open(void)
{
	const uint8_t *sb = at(1024, 1024);
	uint32_t inc = le32(sb + 96);
	if (le16(sb + 56) != 0xef53) die(E_FORMAT, "not an ext4 file system");
	if (inc & ~INCOMPAT_KNOWN || !(inc & 0x40)) die(E_FORMAT, "features of the file system that are not known here: %#x", inc);
	g_bs = 1024u << le32(sb + 24);
	g_ipg = le32(sb + 40);
	g_isize = le16(sb + 88);
	g_dsize = inc & 0x80 ? le16(sb + 254) : 32;
	if (g_bs < 1024 || g_bs > 65536 || !g_ipg || g_isize < 128 || g_dsize < 32) die(E_FORMAT, "the file system's head is damaged");
	g_gdt = at(((uint64_t)le32(sb + 20) + 1) * g_bs, 1);
}

struct inode { uint16_t mode; uint32_t uid, gid, mtime, mnsec, links; uint64_t size; const uint8_t *block; int inlined; };

static struct inode inode_get(uint32_t ino)
{
	uint64_t g = (ino - 1) / g_ipg;
	const uint8_t *d = at((uint64_t)(g_gdt - g_img) + g * g_dsize, g_dsize);
	uint64_t table = le32(d + 8) | (g_dsize >= 64 ? (uint64_t)le32(d + 40) << 32 : 0);
	const uint8_t *i = at(table * g_bs + (uint64_t)((ino - 1) % g_ipg) * g_isize, g_isize);
	struct inode n = { .mode = le16(i), .uid = le16(i + 2) | (uint32_t)le16(i + 120) << 16,
		.gid = le16(i + 24) | (uint32_t)le16(i + 122) << 16, .mtime = le32(i + 16), .links = le16(i + 26),
		.size = le32(i + 4) | (uint64_t)le32(i + 108) << 32, .block = i + 40 };
	if (g_isize > 128 && le16(i + 128) >= 12) n.mnsec = le32(i + 136) >> 2;
	/* a short link stands in the inode itself */
	n.inlined = (n.mode & 0170000) == 0120000 && n.size < 60;
	if (!n.inlined && !(le32(i + 32) & 0x80000)) die(E_FORMAT, "inode %u has no extents", ino);
	return n;
}

/* Calls fn for each piece that holds data (inside(), not filled()), in order; holes and pieces never written are left out (they read as zero). */
static void extents(const uint8_t *node, size_t room, int depth, uint64_t size, void (*fn)(void *, uint64_t, const uint8_t *, uint64_t), void *arg)
{
	uint32_t n = le16(node + 2);
	if (le16(node) != 0xf30a || le16(node + 6) != depth || 12 + 12 * (size_t)n > room) die(E_FORMAT, "a file's map is damaged");
	for (uint32_t k = 0; k < n; k++) {
		const uint8_t *e = node + 12 + 12 * k;
		if (depth) {
			extents(at((le32(e + 4) | (uint64_t)le16(e + 8) << 32) * g_bs, g_bs), g_bs, depth - 1, size, fn, arg);
			continue;
		}
		uint64_t off = (uint64_t)le32(e) * g_bs, len = le16(e + 4);
		if (len > 32768 || off >= size) continue;
		len *= g_bs;
		if (len > size - off) len = size - off;
		fn(arg, off, inside((le32(e + 8) | (uint64_t)le16(e + 6) << 32) * g_bs, len), len);
	}
}

static void each_piece(const struct inode *n, void (*fn)(void *, uint64_t, const uint8_t *, uint64_t), void *arg)
{
	int depth = le16(n->block + 6);
	if (depth > 5) die(E_FORMAT, "a file's map is damaged");
	extents(n->block, 60, depth, n->size, fn, arg);
}

/* ---- the names ---- */

struct entry { char *path; struct inode i; uint32_t ino; char *target; uint64_t hostdev, hostino; uint32_t left; };     /* left: pieces not written yet */
static struct entry *g_e;
static size_t g_n, g_cap;
static uint64_t g_data;     /* bytes of all files, in whole blocks */

struct buf { uint8_t *p; };
static void to_buf(void *arg, uint64_t off, const uint8_t *d, uint64_t len) { memcpy(((struct buf *)arg)->p + off, filled(d, len), len); }

static uint8_t *read_all(const struct inode *n)
{
	if (n->size > (256u << 20)) die(E_FORMAT, "a folder or link that is too big");
	struct buf b = { need(calloc(1, (size_t)n->size + 1)) };
	if (n->inlined) memcpy(b.p, n->block, (size_t)n->size);
	else each_piece(n, to_buf, &b);
	return b.p;
}

static void add(const char *path, uint32_t ino, struct inode i)
{
	if (g_n == g_cap) g_e = need(realloc(g_e, (g_cap = g_cap ? 2 * g_cap : 32768) * sizeof *g_e));
	struct entry *e = &g_e[g_n++];
	*e = (struct entry){ .path = need(strdup(path)), .i = i, .ino = ino };
	int t = i.mode >> 12;
	if (t == 10) e->target = (char *)read_all(&i);
	else if (t == 8) g_data += (i.size + 4095) / 4096 * 4096;
	else if (t != 4) die(E_FORMAT, "%s: neither file, folder nor link", path);
}

/* The layer lays the host's own over these; today's way leaves them out as well. */
static int skipped(const char *top)
{
	static const char *const s[] = { "dev", "proc", "sys", "lost+found" };
	for (size_t k = 0; k < sizeof s / sizeof *s; k++) if (!strcmp(top, s[k])) return 1;
	return 0;
}

static void walk(uint32_t ino, const char *path, int depth)
{
	struct inode d = inode_get(ino);
	if (depth > 64) die(E_FORMAT, "too many folders in each other");
	uint8_t *b = read_all(&d);
	for (uint64_t o = 0; o + 8 <= d.size;) {
		uint32_t child = le32(b + o), rec = le16(b + o + 4), nl = b[o + 6];
		if (rec < 8 || rec > d.size - o || 8 + nl > rec) die(E_FORMAT, "%s: a damaged folder", path);
		const char *name = (const char *)b + o + 8;
		o += rec;
		if (!child || (nl == 1 && name[0] == '.') || (nl == 2 && name[0] == '.' && name[1] == '.')) continue;
		char p[PATHS];
		if (!nl || memchr(name, '/', nl) || memchr(name, 0, nl) ||
		    snprintf(p, sizeof p, "%s%s%.*s", path, *path ? "/" : "", (int)nl, name) >= (int)sizeof p)
			die(E_FORMAT, "%s: a name that cannot be", path);
		if (!depth && skipped(p)) continue;
		struct inode i = inode_get(child);
		add(p, child, i);
		if (i.mode >> 12 == 4) walk(child, p, depth + 1);
	}
	free(b);
}

/* ---- list and sums, for tests ---- */

static void to_sha(void *arg, uint64_t off, const uint8_t *d, uint64_t len)
{
	static const uint8_t zero[65536];
	struct sha *s = arg;
	while (s->len < off) sha_add(s, zero, off - s->len < sizeof zero ? (size_t)(off - s->len) : sizeof zero);
	sha_add(s, d, (size_t)len);
}

static void list(void)
{
	for (size_t k = 0; k < g_n; k++) {
		struct entry *e = &g_e[k];
		int t = e->i.mode >> 12;
		char hex[65] = "-";
		if (t == 8) {
			struct sha s;
			sha_init(&s);
			each_piece(&e->i, to_sha, &s);
			to_sha(&s, e->i.size, NULL, 0);
			sha_hex(&s, hex);
		}
		printf("%c %04o %u %u %llu %u %s /%s%s%s\n", t == 4 ? 'd' : t == 10 ? 'l' : 'f', e->i.mode & 07777, e->i.uid, e->i.gid,
		       t == 4 ? 0 : (unsigned long long)e->i.size, e->i.mtime, hex, e->path, e->target ? " -> " : "", e->target ? e->target : "");
	}
}

/* ---- the tree ---- */

struct piece { uint64_t img, off, len; struct entry *e; };     /* a part of a file that lies in one piece of the image */
static struct piece *g_p;
static size_t g_np, g_pcap;

static void put(int fd, const uint8_t *d, uint64_t len, uint64_t off, const char *path)
{
	while (len) {
		ssize_t w = pwrite(fd, d, (size_t)len, (off_t)off);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) die(errno == ENOSPC ? E_NO_ROOM : E_IO, "%s: %s", path, strerror(errno));
		d += w, off += (uint64_t)w, len -= (uint64_t)w;
	}
}

static int file_open(const struct entry *e)
{
	int fd = open(e->path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) die(errno == ENOSPC ? E_NO_ROOM : E_IO, "%s: %s", e->path, strerror(errno));
	return fd;
}

/* All its bytes are in: the hole at its end, mode and time. */
static void file_done(int fd, struct entry *e)
{
	struct timespec t[2] = { { e->i.mtime, e->i.mnsec }, { e->i.mtime, e->i.mnsec } };
	struct stat st;
	if (fstat(fd, &st) || ((uint64_t)st.st_size < e->i.size && ftruncate(fd, (off_t)e->i.size)) || fchmod(fd, e->i.mode & 07777) || futimens(fd, t))
		die(errno == ENOSPC ? E_NO_ROOM : E_IO, "%s: %s", e->path, strerror(errno));
	e->hostdev = (uint64_t)st.st_dev;
	e->hostino = (uint64_t)st.st_ino;
}

static void to_piece(void *arg, uint64_t off, const uint8_t *d, uint64_t len)
{
	struct entry *e = arg;
	for (uint64_t img = (uint64_t)(d - g_img), n; len; img += n, off += n, len -= n) {
		n = MIN(len, CHUNK - img % CHUNK);
		if (g_np == g_pcap) g_p = need(realloc(g_p, (g_pcap = g_pcap ? 2 * g_pcap : 32768) * sizeof *g_p));
		g_p[g_np++] = (struct piece){ img, off, n, e };
		e->left++;
	}
}

static int by_place(const void *a, const void *b)
{
	uint64_t x = ((const struct piece *)a)->img, y = ((const struct piece *)b)->img;
	return x < y ? -1 : x > y;
}

static void write_chunk(size_t i)
{
	uint64_t from = (uint64_t)i * CHUNK, to = MIN(from + CHUNK, g_bytes);
	size_t k = 0, z = g_np;
	while (k < z) {     /* the first piece that lies here */
		size_t m = (k + z) / 2;
		if (g_p[m].img < from) k = m + 1;
		else z = m;
	}
	uint8_t *b = room_for(CHUNK);
	char hex[65];
	chunk_read(i, b, 1, hex);
	if (strcmp(hex, RHIMAGE_CHUNKS[i])) die(E_IO, "root_part changed while it was read (piece %zu)", i + 1);
	for (uint64_t o = from; o < to; o += GRAIN)
		if (g_had[o / GRAIN] && memcmp(g_img + o, b + (o - from), (size_t)MIN(GRAIN, to - o))) die(E_IO, "root_part changed while it was read (piece %zu)", i + 1);
	for (; k < g_np && g_p[k].img < to; k++) {
		struct piece *q = &g_p[k];
		int fd = file_open(q->e);
		put(fd, b + (q->img - from), q->len, q->off, q->e->path);
#ifdef SYNC_FILE_RANGE_WRITE
		if (q->len >= STEP) sync_file_range(fd, (off_t)q->off, (off_t)q->len, SYNC_FILE_RANGE_WRITE);     /* begins at once, no flood at the end */
#endif
		if (!__atomic_sub_fetch(&q->e->left, 1, __ATOMIC_ACQ_REL)) file_done(fd, q->e);
		close(fd);
	}
	free(b);
}

/* Deletes what stands at `path`, whatever it is. */
static void wipe(int dir, const char *name)
{
	if (!unlinkat(dir, name, 0) || errno == ENOENT) return;
	int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 && errno == EACCES && !fchmodat(dir, name, 0700, 0)) fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) die(E_IO, "%s is in the way: %s", name, strerror(errno));
	(void)fchmod(fd, 0700);
	DIR *d = need(fdopendir(fd));
	for (int left = 1; left;) {     /* a folder that is read while it shrinks may hide names: once more until it is empty */
		left = 0;
		rewinddir(d);
		for (struct dirent *e; (e = readdir(d));)
			if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) wipe(fd, e->d_name), left = 1;
	}
	closedir(d);
	if (unlinkat(dir, name, AT_REMOVEDIR)) die(E_IO, "%s: %s", name, strerror(errno));
}

static void write_owners(const char *path)
{
	struct tawcroot_owner_slot *s = need(calloc(TAWCROOT_OWNERS_SLOTS, sizeof *s));
	struct tawcroot_owners_header h = { .magic = TAWCROOT_OWNERS_MAGIC, .version = TAWCROOT_OWNERS_VERSION, .slots = TAWCROOT_OWNERS_SLOTS };
	for (size_t k = 0; k < g_n; k++) {
		struct entry *e = &g_e[k];
		if (!e->i.uid && !e->i.gid) continue;     /* no line means root:root */
		uint32_t i = tawcroot_owners_hash(e->hostdev, e->hostino);
		while (s[i].ino) i = (i + 1) & (TAWCROOT_OWNERS_SLOTS - 1);
		s[i] = (struct tawcroot_owner_slot){ e->hostdev, e->hostino, e->i.uid | (uint64_t)e->i.gid << 32 };
		h.used++;
	}
	int fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0 || ftruncate(fd, (off_t)TAWCROOT_OWNERS_BYTES)) die(E_IO, "%s: %s", path, strerror(errno));
	put(fd, (const uint8_t *)&h, sizeof h, 0, path);
	static const struct tawcroot_owner_slot none[256];
	for (uint32_t i = 0; i < TAWCROOT_OWNERS_SLOTS; i += 256)     /* only where something stands: the file stays small */
		if (memcmp(s + i, none, sizeof none)) put(fd, (const uint8_t *)(s + i), sizeof none, sizeof h + (uint64_t)i * sizeof *s, path);
	close(fd);
	free(s);
	say("owners: %u names that are not root's", h.used);
}

/* The app's seed files (cloud-init's folder): ISO 9660 with Rock Ridge names, a few small files. */
static const uint8_t *g_iso;
static uint64_t g_isobytes;

static const uint8_t *iso_at(uint64_t off, uint64_t len)
{
	if (off > g_isobytes || len > g_isobytes - off) die(E_FORMAT, "cidata.iso: a place outside");
	return g_iso + off;
}

static void iso_dir(uint32_t block, uint32_t size, const char *to, int depth)
{
	const uint8_t *d = iso_at((uint64_t)block * 2048, size);
	if (depth > 16) die(E_FORMAT, "cidata.iso: too many folders in each other");
	if (mkdir(to, 0755) && errno != EEXIST) die(E_IO, "%s: %s", to, strerror(errno));
	for (uint32_t o = 0; o < size;) {
		uint32_t len = d[o];
		if (!len) {     /* the rest of a block is empty */
			o = (o / 2048 + 1) * 2048;
			continue;
		}
		if (len > size - o || len < 34 || 33u + d[o + 32] > len) die(E_FORMAT, "cidata.iso: a damaged folder");
		const uint8_t *r = d + o, *su = r + 33 + r[32] + !(r[32] & 1);
		o += len;
		if (r[32] == 1 && r[33] < 2) continue;     /* . and .. */
		char name[256] = "", p[PATHS];
		uint32_t mode = 0;
		for (const uint8_t *u = su; u + 4 <= r + len && u[2] >= 4 && u + u[2] <= r + len; u += u[2]) {
			if (u[0] == 'N' && u[1] == 'M' && u[2] > 5 && strlen(name) + u[2] - 5u < sizeof name) strncat(name, (const char *)u + 5, u[2] - 5u);
			if (u[0] == 'P' && u[1] == 'X' && u[2] >= 12) mode = le32(u + 4);
			if ((u[0] == 'C' && u[1] == 'E') || (u[0] == 'S' && u[1] == 'L')) die(E_FORMAT, "cidata.iso: a kind of entry that is not read here");
		}
		if (!*name || strchr(name, '/') || !strcmp(name, "..") || snprintf(p, sizeof p, "%s/%s", to, name) >= (int)sizeof p)
			die(E_FORMAT, "cidata.iso: a file without a proper name");
		if (r[25] & 2) {
			iso_dir(le32(r + 2), le32(r + 10), p, depth + 1);
			continue;
		}
		int fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		if (fd < 0) die(E_IO, "%s: %s", p, strerror(errno));
		put(fd, iso_at((uint64_t)le32(r + 2) * 2048, le32(r + 10)), le32(r + 10), 0, p);
		if (fchmod(fd, mode & 0777 ? mode & 0777 : 0644) || close(fd)) die(E_IO, "%s: %s", p, strerror(errno));
	}
}

static void iso_open(const char *path, char hex[65])
{
	struct sha s;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	struct stat st;
	if (fd < 0 || fstat(fd, &st) || !S_ISREG(st.st_mode)) die(E_OTHER_IMAGE, "%s: %s", path, fd < 0 ? strerror(errno) : "not a file");
	if (st.st_size > 64 << 20) die(E_OTHER_IMAGE, "%s: too big", path);
	uint8_t *b = need(malloc((size_t)st.st_size + 1));     /* a copy: its files are written out of the bytes that were summed */
	g_isobytes = (uint64_t)st.st_size;
	for (uint64_t k = 0; k < g_isobytes;) {
		ssize_t n = pread(fd, b + k, (size_t)(g_isobytes - k), (off_t)k);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) die(E_IO, "%s: %s", path, n ? strerror(errno) : "it became shorter");
		k += (uint64_t)n;
	}
	close(fd);
	g_iso = b;
	sha_init(&s);
	sha_add(&s, b, (size_t)g_isobytes);
	sha_hex(&s, hex);
}

/* Our own files of the tree. The same list as guest_slot_r12.sh's term_files (test_term_files.py compares them). */
static const struct { const char *name, *to; mode_t mode; } OWN[] = {
	{ "rh-vm-init", "usr/local/sbin/rh-vm-init", 0755 },
	{ "rh-provision", "usr/local/sbin/rh-provision", 0755 },
	{ "tcpstates-libbpf", "usr/local/lib/rehost/tcpstates-libbpf", 0755 },
	{ "rh-term-page.html", "usr/local/share/rehost/term-page.html", 0644 },
};

static void copy_own(int own)
{
	for (size_t k = 0; k < sizeof OWN / sizeof *OWN; k++) {
		char p[PATHS], b[65536];
		snprintf(p, sizeof p, "%s", OWN[k].to);
		for (char *s = p; (s = strchr(s, '/')); *s++ = '/') {
			*s = 0;
			if (mkdir(p, 0755) && errno != EEXIST) die(E_IO, "%s: %s", p, strerror(errno));
		}
		int in = openat(own, OWN[k].name, O_RDONLY | O_CLOEXEC);
		int fd = open(p, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		if (in < 0 || fd < 0) die(E_IO, "%s: %s", in < 0 ? OWN[k].name : p, strerror(errno));
		ssize_t n;
		uint64_t off = 0;
		while ((n = read(in, b, sizeof b)) > 0) put(fd, (const uint8_t *)b, (uint64_t)n, off, p), off += (uint64_t)n;
		if (n < 0 || !off || fchmod(fd, OWN[k].mode) || close(fd)) die(E_IO, "%s: %s", p, strerror(errno));
		close(in);
	}
	int fd = open("etc/rh-no-agent", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);     /* no guest agent without a VM */
	if (fd < 0 || close(fd)) die(E_IO, "etc/rh-no-agent: %s", strerror(errno));
}

static size_t g_seen;
static uint64_t g_seen_bytes;

static void recount(int dir)
{
	DIR *d = fdopendir(dir);
	if (!d) die(E_IO, "the new tree cannot be read: %s", strerror(errno));
	for (struct dirent *e; (e = readdir(d));) {
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW)) die(E_IO, "%s: %s", e->d_name, strerror(errno));
		g_seen++;
		if (S_ISREG(st.st_mode)) g_seen_bytes += (uint64_t)st.st_size;
		if (S_ISDIR(st.st_mode)) recount(openat(dirfd(d), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
	}
	closedir(d);
}

/* 1 = there, 0 = not there, -1 = it cannot be told: then nothing is deleted. */
static int have(int dir, const char *a, const char *b)
{
	char p[PATHS];
	struct stat st;
	if (snprintf(p, sizeof p, "%s%s", a, b) >= (int)sizeof p) return -1;
	return !fstatat(dir, p, &st, AT_SYMLINK_NOFOLLOW) ? 1 : errno == ENOENT ? 0 : -1;
}

/* The installation in this folder, as a line: the second in which the installer wrote `completed`; 0 when there is none.
 * Whole seconds: a copy or a restore may lose the rest, and two installations never fall into one second. */
static int install_id(int linuxdir, char out[64])
{
	struct stat st;
	if (fstatat(linuxdir, "completed", &st, AT_SYMLINK_NOFOLLOW)) return 0;
	return snprintf(out, 64, "%lld\n", (long long)st.st_mtime);
}

/* Is this tree the installation's? OTHER only when our mark says so whole; a missing, damaged or unreadable one is no answer. */
enum { SAME, OTHER, UNKNOWN };

static int whose_install(int dir, const char *deb, const char *id)
{
	char p[PATHS], b[64] = "";
	snprintf(p, sizeof p, "%s/.rh-install", deb);
	int fd = openat(dir, p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return UNKNOWN;
	ssize_t n = read(fd, b, sizeof b - 1);
	close(fd);
	size_t digits = strspn(b, "0123456789");
	if (n <= 0 || !digits || strcmp(b + digits, "\n")) return UNKNOWN;
	return strcmp(b, id) ? OTHER : SAME;
}

static void write_line(const char *path, const char *line)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0) die(E_IO, "%s: %s", path, strerror(errno));
	put(fd, (const uint8_t *)line, strlen(line), 0, path);
	if (close(fd)) die(E_IO, "%s: %s", path, strerror(errno));
}

/* A tree without our mark was laid by a tool of the project: it is used as it is and never cleared. */
static int laid_by_hand(int dir, const char *name)
{
	return have(dir, name, "") && have(dir, name, "/.rh-install") != 1;
}

/* Under DEB.lock: what does not belong to the installation `id` goes, or becomes the backup. "" = nothing is installed; NULL = the
 * user is gone, which is sure whatever our mark says. */
static void clear_old(int dir, const char *name, const char *id, int backup)
{
	char neu[256], bak[256];
	snprintf(neu, sizeof neu, "%s.new", name);
	snprintf(bak, sizeof bak, "%s.backup", name);
	if (have(dir, neu, "") > 0) wipe(dir, neu), say("%s: left by a cut, deleted", neu);
	int whose = !have(dir, name, "") ? SAME : id ? whose_install(dir, name, id) : OTHER;
	if (whose == UNKNOWN || backup < 0) return;
	if (whose == OTHER) {
		if (backup) {
			wipe(dir, bak);
			if (renameat(dir, name, dir, bak)) die(E_IO, "%s: %s", bak, strerror(errno));
			say("%s: the installation was reset with a backup, kept as %s", name, bak);
		} else {
			if (renameat(dir, name, dir, neu)) die(E_IO, "%s: %s", neu, strerror(errno));     /* whole or gone, also when this is cut */
			wipe(dir, neu);
			say("%s: its installation is gone, deleted", name);
		}
	}
	if (!backup && have(dir, bak, "") > 0) {
		wipe(dir, bak);
		say("%s: the app has no backup, deleted", bak);
	}
}

static void disk(int fd)
{
#ifdef __linux__
	if (syncfs(fd)) die(E_IO, "the disk did not take it: %s", strerror(errno));
#else
	(void)fd;
	sync();
#endif
}

static int make(const char *linuxdir, const char *deb, const char *owndir, int wait)
{
	char p[PATHS], parent[PATHS], neu[PATHS], hex[65];
	double t0 = now(), t = t0, t1;
	snprintf(parent, sizeof parent, "%s", deb);
	char *name = strrchr(parent, '/');
	if (deb[0] != '/' || !name || !name[1] || snprintf(neu, sizeof neu, "%s.new", name + 1) >= 200) die(E_USAGE, "DEB must be a whole path");
	*name++ = 0;
	int dir = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC), own = open(owndir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	int in = open(linuxdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dir < 0 || own < 0) die(E_IO, "%s: %s", dir < 0 ? parent : owndir, strerror(errno));
	char id[64];
	if (in < 0 || !install_id(in, id)) die(E_OTHER_IMAGE, "nothing is installed in %s", linuxdir);
	snprintf(p, sizeof p, "%s.lock", name);
	int lock = openat(dir, p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX)) die(E_IO, "%s: %s", p, strerror(errno));
	if (laid_by_hand(dir, name)) {
		if (have(dir, name, "/root/usr") != 1) die(E_IO, "%s is no tree, and not from here", deb);
		return OK;
	}
	if (have(dir, name, "/.rh-image") && whose_install(dir, name, id) != OTHER) return OK;

	if (wait) {     /* what follows keeps the disk busy: the caller says when */
		while (read(0, p, 1) > 0) {}
		say("began %.2f s after the call", (t1 = now()) - t), t = t1;
	}
	snprintf(p, sizeof p, "%s/root_part", linuxdir);
	image_open(p);
	size_t n = chunk_sums();
	for (size_t k = 0; k < n; k++)
		if (strcmp(g_chunk[k], RHIMAGE_CHUNKS[k])) die(E_OTHER_IMAGE, "root_part is not the image that is known here (piece %zu of %zu)", k + 1, n);
	snprintf(p, sizeof p, "%s/cidata.iso", linuxdir);
	iso_open(p, hex);
	if (strcmp(hex, RHIMAGE_ISO)) die(E_OTHER_IMAGE, "cidata.iso is not the one that is known here");
	say("the image is the known one, %.2f s", (t1 = now()) - t), t = t1;
	int backup = have(in, "root_part_backup", "");
	if (backup < 0) die(E_IO, "root_part_backup: %s", strerror(errno));
	clear_old(dir, name, id, backup);     /* only now: there is something to put in its place */

	ext4_open();
	walk(2, "", 0);
	if (g_n != RHIMAGE_NAMES) die(E_FORMAT, "%zu names, %u are expected", g_n, RHIMAGE_NAMES);
	struct statvfs v;
	if (fstatvfs(dir, &v)) die(E_IO, "%s: %s", parent, strerror(errno));
	/* 1864 MiB for the image that is known here; TREE_ROOM in rhvmlaunch.c stays above it */
	uint64_t want = g_data + g_n * 1024 + SPARE, have = (uint64_t)v.f_bavail * v.f_frsize;
	if (have < want) die(E_NO_ROOM, "too little room: %llu MB are needed, %llu MB are free", (unsigned long long)(want >> 20), (unsigned long long)(have >> 20));

	umask(0);
	if (mkdirat(dir, neu, 0700) || fchdir(dir) || chdir(neu) || mkdir("tawcroot", 0700) || mkdir("root", 0755) || chdir("root"))
		die(E_IO, "%s: %s", neu, strerror(errno));
	size_t files = 0;
	for (size_t k = 0; k < g_n; k++) {     /* a folder stands before what is in it */
		struct entry *e = &g_e[k];
		if (e->i.mode >> 12 == 8) {
			files++;
			each_piece(&e->i, to_piece, e);
			if (e->left) continue;
			int fd = file_open(e);
			file_done(fd, e);
			close(fd);
		} else if (e->target ? symlink(e->target, e->path) : mkdir(e->path, 0700)) die(errno == ENOSPC ? E_NO_ROOM : E_IO, "%s: %s", e->path, strerror(errno));
	}
	qsort(g_p, g_np, sizeof *g_p, by_place);
	say("%zu names, %llu MB; folders and links %.2f s", g_n, (unsigned long long)(g_data >> 20), (t1 = now()) - t), t = t1;
	in_parallel(write_chunk, n, WRITERS);
	say("%zu files %.2f s", files, (t1 = now()) - t), t = t1;

	for (size_t k = g_n; k--;) {     /* from the inside out: a new name changes its folder's time */
		struct entry *e = &g_e[k];
		struct timespec w[2] = { { e->i.mtime, e->i.mnsec }, { e->i.mtime, e->i.mnsec } };
		struct stat st;
		if (e->i.mode >> 12 == 8) continue;
		if ((!e->target && chmod(e->path, e->i.mode & 07777)) || utimensat(AT_FDCWD, e->path, w, AT_SYMLINK_NOFOLLOW) || lstat(e->path, &st))
			die(E_IO, "%s: %s", e->path, strerror(errno));
		e->hostdev = (uint64_t)st.st_dev;
		e->hostino = (uint64_t)st.st_ino;
	}
	size_t special = 0;
	uint64_t bytes = 0;
	for (size_t k = 0; k < g_n; k++) {     /* set-id and sticky bits are what sudo and /tmp stand on: read them back */
		struct entry *e = &g_e[k];
		struct stat st;
		if (e->i.mode >> 12 == 8) bytes += e->i.size;
		if (e->target || !(e->i.mode & 07000)) continue;
		if (lstat(e->path, &st) || (st.st_mode & 07777) != (e->i.mode & 07777)) die(E_IO, "%s: its mode did not stay", e->path);
		special++;
	}
	recount(open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
	if (g_seen != g_n || g_seen_bytes != bytes || special != RHIMAGE_SPECIAL)
		die(E_IO, "the new tree has %zu names, %llu bytes, %zu special modes; %zu, %llu, %u are expected", g_seen, (unsigned long long)g_seen_bytes,
		    special, g_n, (unsigned long long)bytes, RHIMAGE_SPECIAL);
	write_owners("../tawcroot/owners");
	const uint8_t *pvd = iso_at(16 * 2048, 2048);
	if (memcmp(pvd, "\1CD001", 6) || (mkdir("mnt", 0755) && errno != EEXIST)) die(E_FORMAT, "cidata.iso: not a disc image");
	iso_dir(le32(pvd + 156 + 2), le32(pvd + 156 + 10), "mnt/cidata", 0);
	copy_own(own);
	say("checked: %zu names, %zu special modes, %.2f s", g_seen, special, (t1 = now()) - t), t = t1;

	write_line("../.rh-install", id);
	write_line("../.rh-image", RHIMAGE_ARCHIVE "\n");
	disk(dir);
	if (renameat(dir, neu, dir, name) || fsync(dir)) die(E_IO, "%s: %s", name, strerror(errno));
	struct rusage u;
	getrusage(RUSAGE_SELF, &u);
	say("on the disk %.2f s; DONE in %.2f s, %ld MB of memory at the most", now() - t, now() - t0, u.ru_maxrss / RSS_UNIT);
	return OK;
}

/* The user whose tree this is: "deb" is user 10's (the person's own), "deb-uN" any other's; -1 for other names. */
static int user_of(const char *name)
{
	unsigned u = 10;
	int end = 0;
	if (strncmp(name, "deb", 3)) return -1;
	name += 3;
	if (*name == '-' && (sscanf(name, "-u%5u%n", &u, &end) < 1 || u == 10)) return -1;
	return !name[end] || name[end] == '.' ? (int)u : -1;
}

/* At every start of the guest, before anybody can ask for an instance. In doubt a tree stays. */
static int tidy(const char *termdir, const char *guest)
{
	char p[PATHS];
	int dir = open(termdir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *d = dir < 0 ? NULL : fdopendir(dup(dir));
	if (!d) die(E_IO, "%s: %s", termdir, strerror(errno));
	unsigned users[64], n = 0;
	for (struct dirent *e; (e = readdir(d));) {     /* first the numbers, as the folder changes below */
		int u = user_of(e->d_name), seen = u < 0;
		for (unsigned k = 0; k < n; k++) seen |= users[k] == (unsigned)u;
		if (!seen && n < 64) users[n++] = (unsigned)u;
	}
	closedir(d);
	while (n) {
		char name[32], id[64] = "";
		unsigned u = users[--n];
		snprintf(name, sizeof name, u == 10 ? "deb" : "deb-u%u", u);
		if (laid_by_hand(dir, name)) continue;
		snprintf(p, sizeof p, "%s.lock", name);
		int lock = openat(dir, p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
		if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) continue;     /* it is being made right now */
		snprintf(p, sizeof p, u ? "%s/data/user/%u" : "%s/data/data", guest, u);
		int user = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		int app = user < 0 ? -1 : openat(user, "com.android.virtualization.terminal", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (app < 0) {
			/* Android empties the folder of a removed user, and the folder itself may stay. Gone is a user whose app has no folder AND
			 * who is not in Android's list, nor in a copy of his entry; with no list at all nobody is gone. */
			int gone = errno == ENOENT;
			static const char *const there[] = {"data/user", "data/system/users/userlist.xml"}, *const copy[] = {"", ".backup", ".reservecopy"};
			for (unsigned k = 0; k < 2; k++) snprintf(p, sizeof p, "%s/%s", guest, there[k]), gone = gone && !access(p, R_OK);
			for (unsigned k = 0; k < 3; k++) snprintf(p, sizeof p, "%s/data/system/users/%u.xml%s", guest, u, copy[k]), gone = gone && access(p, F_OK) && errno == ENOENT;
			if (gone) {
				clear_old(dir, name, NULL, 0);
				say("user %u is gone", u);
			}
		} else {
			int in = openat(app, "files/linux", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
			/* Gone is an installation without `completed` AND without root_part: a reset that keeps a backup deletes the one and
			 * then renames the other. A second installation in its place is for "make" to judge, which looks at the image; what a
			 * cut left without a tree beside it is nobody's. */
			if (in >= 0 ? install_id(in, id) ? !have(dir, name, "") || whose_install(dir, name, id) == SAME : errno == ENOENT && !have(in, "root_part", "")
				    : errno == ENOENT)
				clear_old(dir, name, id, in >= 0 ? have(in, "root_part_backup", "") : 0);
			if (in >= 0) close(in);
			close(app);
		}
		if (user >= 0) close(user);
		close(lock);
	}
	return OK;
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "tidy")) return tidy(argv[2], argv[3]);
	if ((argc == 5 || (argc == 6 && !strcmp(argv[5], "wait"))) && !strcmp(argv[1], "make")) return make(argv[2], argv[3], argv[4], argc == 6);
	if (argc == 3 && !strcmp(argv[1], "list")) {
		g_img = map(argv[2], &g_bytes);
		ext4_open();
		walk(2, "", 0);
		list();
		return OK;
	}
	if (argc == 4 && !strcmp(argv[1], "sums")) {
		char hex[65];
		struct sha s;
		g_img = map(argv[2], &g_bytes);
		sha_init(&s);
		sha_add(&s, g_img, (size_t)g_bytes);
		sha_hex(&s, hex);
		size_t n = chunk_sums(), special = 0;
		ext4_open();
		walk(2, "", 0);
		for (size_t k = 0; k < g_n; k++) special += !g_e[k].target && (g_e[k].i.mode & 07000);
		printf("/* root_part, sha256 %s */\n#define RHIMAGE_BYTES %lluull\n#define RHIMAGE_NAMES %zuu\n#define RHIMAGE_SPECIAL %zuu\n",
		       hex, (unsigned long long)g_bytes, g_n, special);
		iso_open(argv[3], hex);
		printf("#define RHIMAGE_ISO \"%s\"\n/* every 64 MB of it */\nstatic const char RHIMAGE_CHUNKS[][65] = {\n", hex);
		for (size_t k = 0; k < n; k++) printf("\t\"%s\",\n", g_chunk[k]);
		printf("};\n");
		return OK;
	}
	fprintf(stderr, "usage: rhimage make LINUXDIR DEB OWNDIR [wait] | tidy TERMDIR GUESTROOT | list IMAGE | sums IMAGE ISO\n");
	return E_USAGE;
}
