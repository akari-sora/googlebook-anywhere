// rhshim_bootimg: one unpacked, already moved copy of ART's boot image for all app slots (ro.rh.bootimg=1, default off).
//
// Every slot starts its own ART runtime. ART unpacks the boot image (17 MB) and moves it to a free address, in every slot
// again, so every slot owns 22 MB of it; a stock device does that once per boot, in the zygote. Here the first slot of a
// guest start does what it always did, at an address picked at random for all, and writes the moved image to memory
// files right after ART's own code has moved it. Later slots get these instead of the packed files. Nothing in ART is
// changed or told to skip a check:
// - a file whose header names the address it is loaded at needs no move (ImageSpace::Relocator returns at once),
// - an unpacked file is mapped, private: pages nobody writes stay shared between the slots,
// - if the address is taken in some slot, ART moves the copy there like any other image.
// The files are ART's memory plus three header fields that say "not packed" and where the bitmap is, as dex2oat writes
// an uncompressed image (art/runtime/oat/image.cc ImageHeader::WriteData). They are used as a whole set or not at all:
// ART computes one offset for all images of a set and does not check it per file.
// The broker (zygote_broker.cpp, z_bi) makes the memory files, seals them as soon as they are written and before any app
// is let into a slot, and passes them with the launch request: RH_BI=make|use, RH_BI<i>=fd, file 0 = the list. They live
// as long as the broker, one guest start: nothing on disk, no path, no way to write them after the seal, a new address
// every time. A slot that starts before they are ready gets none and uses the packed files.
#define _GNU_SOURCE
#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <time.h>
#include <unistd.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhShimArt", __VA_ARGS__)

#define SRC "/system/framework/arm64/"
#define MAXF 20                         // zygote_broker.cpp kBiFds - 1
#define SEG 0x4000UL                    // kElfSegmentAlignment
#define UP(x, a) (((x) + (a) - 1) & ~((uintptr_t)(a) - 1))
#define WIN_LO 0x4e000000UL             // free in every slot seen: above the app's heap, below the host's boot image
#define WIN_HI 0x70000000UL
#define SEALS (F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE)

// art/runtime/oat/image.h, image format 119 (the magic below covers the version; another format: no copy)
struct img_hdr {
    char magic[4], version[4];
    uint32_t reservation_size, component_count, image_begin, image_size, image_checksum, oat_checksum;
    uint32_t oat_file_begin, oat_data_begin, oat_data_end, oat_file_end;
    uint32_t boot_begin, boot_size, boot_components, boot_checksum, image_roots, pointer_size;
    uint32_t sections[13][2];           // the last one is the bitmap: offset in the FILE, size
    uint64_t methods[9];
    uint32_t data_size, blocks_offset, blocks_count, pad;
};
_Static_assert(sizeof(struct img_hdr) == 0x108, "ImageHeader of format 119");
_Static_assert(__builtin_offsetof(struct img_hdr, methods) == 0xb0, "ImageHeader of format 119");
_Static_assert(__builtin_offsetof(struct img_hdr, data_size) == 0xf8, "ImageHeader of format 119");
enum { BM = 12 };

enum { UNDECIDED, OFF, USE, MAKE, ELSEWHERE };
static int g_st = OFF, g_make, g_gc_pid = -1, g_check;
static uintptr_t g_base; static size_t g_resv;      // where the image is in this process
static char g_name[MAXF][72]; static int g_n;        // the images, in ART's load order
static int g_fd[1 + MAXF], g_nfd;                   // the broker's files: the list, then one per image
static size_t g_marked;                             // size of ART's "Marked objects" bitmap while it is in use
static uintptr_t g_copy_base;

__attribute__((constructor)) static void bi_init(void) {
    const char *how = getenv("RH_BI"); if (!how) return;
    g_make = !strcmp(how, "make"); char k[12];
    for (g_nfd = 0; g_nfd <= MAXF; g_nfd++) { snprintf(k, sizeof k, "RH_BI%d", g_nfd); const char *v = getenv(k); if (!v) break; g_fd[g_nfd] = atoi(v); }
    for (int i = 0; i < g_nfd; i++) { snprintf(k, sizeof k, "RH_BI%d", i); unsetenv(k); fcntl(g_fd[i], F_SETFD, FD_CLOEXEC); }
    unsetenv("RH_BI"); if (g_nfd < 2 || !getenv("RH_ART_GC")) return;
    g_gc_pid = (int)syscall(__NR_getpid); g_st = UNDECIDED;
}
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int raw_open(const char *p, int fl, int mode) { return (int)syscall(__NR_openat, AT_FDCWD, p, fl | O_CLOEXEC, mode); }
static int magic_ok(const struct img_hdr *h) { return !memcmp(h->magic, "art\n119", 8) && h->pointer_size == 8 && h->image_size > sizeof *h; }
static void close_all(void) { for (int i = 0; i < g_nfd; i++) close(g_fd[i]); g_nfd = 0; }

static int sealed(int fd) { int s = fcntl(fd, F_GET_SEALS); return s >= 0 && (s & SEALS) == SEALS; }

// The list: "rhbootimg3 <base> <files>", then "<name> <size>" per file, in ART's load order
static int read_list(void) {
    for (int i = 0; i < g_nfd; i++)     // the list too: nothing that is read here may change afterwards
        if (!sealed(g_fd[i])) { LOGI("bootimg: the copy is not usable (file %d is not sealed)", i); return 0; }
    char b[4096]; ssize_t n = pread(g_fd[0], b, sizeof b - 1, 0); if (n <= 0) return 0; b[n] = 0;
    unsigned long base = 0; int files = 0, at = 0;
    if (sscanf(b, "rhbootimg3 %lx %d\n%n", &base, &files, &at) != 2 || !at || files < 1 || files != g_nfd - 1) return 0;
    char *q = b + at;
    for (int i = 0; i < files; i++) {
        unsigned long size = 0; int used = 0, fd = g_fd[1 + i]; struct img_hdr h; struct stat st;
        if (sscanf(q, "%71s %lu\n%n", g_name[i], &size, &used) != 2 || !used) goto bad;
        q += used;
        if (fstat(fd, &st) || (unsigned long)st.st_size != size) goto bad;
        if (pread(fd, &h, sizeof h, 0) != sizeof h || !magic_ok(&h) || h.blocks_count || (i == 0 && h.image_begin != base)) goto bad;
        if (i == 0) {                   // the same build as the packed files: checksum of the first image and of its code file
            char p[160]; struct img_hdr s; snprintf(p, sizeof p, SRC "%s", g_name[0]);
            int sf = raw_open(p, O_RDONLY, 0); ssize_t r = sf < 0 ? -1 : pread(sf, &s, sizeof s, 0); if (sf >= 0) close(sf);
            if (r != sizeof s || s.image_checksum != h.image_checksum || s.oat_checksum != h.oat_checksum) goto bad;
        }
        g_n = i + 1;
    }
    g_copy_base = base; return 1;
bad:
    LOGI("bootimg: the copy is not usable (file %d)", g_n); return 0;
}

static void decide(void) {
    char c[PROP_VALUE_MAX] = {0}, t[PROP_VALUE_MAX] = {0};
    __system_property_get("ro.rh.bootimg.check", c); g_check = c[0] == '1';     // tests: log a sum over the moved images
    __system_property_get("ro.rh.bootimg.else", t);                             // tests: use the copy at another address
    if (g_make) g_st = MAKE;
    else if (read_list()) g_st = t[0] == '1' ? ELSEWHERE : USE;
    else { g_n = 0; g_st = OFF; close_all(); }
}

// from rh_open_hook: a file descriptor, or -2 = not ours
int rh_bootimg_open(const char *path, int flags) {
    if (g_gc_pid < 0 || g_st == OFF || strncmp(path, SRC "boot", sizeof SRC + 3)) return -2;
    size_t l = strlen(path); if (l < 5 || strcmp(path + l - 4, ".art") || (flags & O_ACCMODE) != O_RDONLY) return -2;
    if ((int)syscall(__NR_getpid) != g_gc_pid) return -2;
    int se = errno; if (g_st == UNDECIDED) decide(); errno = se;
    const char *name = path + sizeof SRC - 1;
    if (g_st == USE || g_st == ELSEWHERE) {
        for (int i = 0; i < g_n; i++) if (!strcmp(name, g_name[i])) {
            int fd = fcntl(g_fd[1 + i], F_DUPFD_CLOEXEC, 3); if (fd >= 0) lseek(fd, 0, SEEK_SET); return fd; }
        errno = ENOENT; return -1;      // never a mix of copy and packed files: ART then says so and runs without an image
    }
    if (g_st == MAKE && g_base && !(g_n && !strcmp(g_name[g_n - 1], name))) {
        if (g_n == g_nfd - 1 || strlen(name) >= sizeof g_name[0]) { g_st = OFF; close_all(); }   // more images than files: no copy
        else snprintf(g_name[g_n++], sizeof g_name[0], "%s", name);
    }
    return -2;
}

static int is_free(uintptr_t a, size_t size) {
    void *p = (void *)syscall(__NR_mmap, (void *)a, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return 0;
    syscall(__NR_munmap, p, size); return p == (void *)a;
}
// from rhshim_art_filter, for ART's "Boot image reservation": the address to use, or 0 = the usual one
uintptr_t rh_bootimg_addr(size_t size) {
    g_resv = size;
    if (g_st == USE) {
        int ok = is_free(g_copy_base, size); g_base = ok ? g_copy_base : 0;
        LOGI("bootimg: copy at %#lx%s", (unsigned long)g_copy_base, ok ? "" : " is taken here: ART moves it");
        return g_base;
    }
    if (g_st != MAKE) return 0;
    if (size > (WIN_HI - WIN_LO) / 2) {                 // today 104 of 544 MB; keep at least 4,352 places to choose from
        LOGI("bootimg: no copy, %zu MB is too much for the window", size >> 20); g_st = OFF; close_all(); return 0;
    }
    for (int i = 0; i < 64; i++) {
        uint32_t r; if (getrandom(&r, sizeof r, 0) != sizeof r) break;
        uintptr_t a = WIN_LO + (uintptr_t)(r % ((WIN_HI - WIN_LO - size) >> 16)) * 0x10000UL;
        if (is_free(a, size)) return g_base = a;
    }
    g_st = OFF; close_all(); return 0;
}
void rh_bootimg_marked(size_t bytes) { if (g_st != UNDECIDED && g_st != OFF) g_marked = UP(bytes, 4096); }

static uint64_t mix(uint64_t h, const void *p, size_t n) {
    const uint8_t *b = p; uint64_t w;
    for (; n >= 8; b += 8, n -= 8) { memcpy(&w, b, 8); h = (h ^ w) * 0x9E3779B97F4A7C15ULL; h ^= h >> 32; }
    for (; n; b++, n--) h = (h ^ *b) * 0x100000001B3ULL;
    return h;
}
static int put(int fd, const void *b, size_t n, off_t at) {
    const char *p = b; while (n) { ssize_t w = pwrite(fd, p, n, at); if (w < 0 && errno == EINTR) continue; if (w <= 0) return -1; p += w; n -= (size_t)w; at += w; } return 0;
}
// One moved image in memory -> one unpacked file. Returns its size, 0 = failed.
static size_t write_one(int out, const char *name, const struct img_hdr *m) {
    char p[160]; struct img_hdr s, h = *m; size_t total = 0; void *bits = NULL;
    snprintf(p, sizeof p, SRC "%s", name); int in = raw_open(p, O_RDONLY, 0); if (in < 0) return 0;
    if (pread(in, &s, sizeof s, 0) != sizeof s || !magic_ok(&s) || s.image_size != m->image_size || s.image_checksum != m->image_checksum) goto done;
    size_t nb = s.sections[BM][1]; bits = malloc(nb);
    if (!bits || pread(in, bits, nb, (off_t)UP(sizeof s + s.data_size, SEG)) != (ssize_t)nb) goto done;
    h.data_size = h.image_size - sizeof h; h.blocks_offset = h.blocks_count = 0; h.sections[BM][0] = UP(h.image_size, SEG);
    if (put(out, &h, sizeof h, 0) || put(out, m + 1, h.data_size, sizeof h) || put(out, bits, nb, h.sections[BM][0])) goto done;
    total = h.sections[BM][0] + nb;
done:
    close(in); free(bits); return total;
}
static void moved(void) {               // ART has just moved the images (or had nothing to move): none of them is in use yet
    double t0 = now_ms(); char list[3072]; int o, ok = 1; uintptr_t p = g_base; uint64_t sum = 0; size_t bytes = 0; unsigned first = 0;
    o = snprintf(list, sizeof list, "rhbootimg3 %lx %d\n", (unsigned long)g_base, g_n);
    for (int i = 0; i < g_n && ok; i++) {
        const struct img_hdr *m = (const void *)p;
        if (i && (unsigned)i == first) m = (const void *)(p = g_base + ((const struct img_hdr *)g_base)->reservation_size);
        if (p + sizeof *m > g_base + g_resv || !magic_ok(m) || m->image_begin != p || p + m->image_size > g_base + g_resv) { ok = 0; break; }
        if (i == 0) first = m->component_count;
        if (g_check) { struct img_hdr h = *m; h.data_size = h.blocks_offset = h.blocks_count = h.sections[BM][0] = 0;
            sum = mix(mix(sum, &h, sizeof h), m + 1, m->image_size - sizeof h); }
        if (g_st == MAKE) { size_t n = write_one(g_fd[1 + i], g_name[i], m); ok = n > 0; bytes += n; o += snprintf(list + o, sizeof list - o, "%s %zu\n", g_name[i], n); }
        p += UP(m->image_size, SEG);
    }
    if (g_check) LOGI("bootimg: check %s base=%#lx files=%d sum=%016llx", ok ? "ok" : "BAD", (unsigned long)g_base, g_n, (unsigned long long)sum);
    if (g_st != MAKE) return;
    ok = ok && put(g_fd[0], list, (size_t)o, 0) == 0;       // last: from here the broker seals and uses the set
    LOGI("bootimg: %s base=%#lx files=%d %zu bytes in %.1f ms", ok ? "made" : "NOT made", (unsigned long)g_base, g_n, bytes, now_ms() - t0);
}
int munmap(void *a, size_t n) {
    // ART frees its "Marked objects" bitmap at the end of RelocateBootImage, before anything else touches the images
    if (__builtin_expect(g_marked && n == g_marked, 0) && (int)syscall(__NR_getpid) == g_gc_pid) {
        int se = errno; g_marked = 0; if (g_base && (g_st == MAKE || g_check)) moved(); close_all(); g_st = OFF; errno = se; }
    return (int)syscall(__NR_munmap, a, n);
}
