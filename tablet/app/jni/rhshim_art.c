#define _GNU_SOURCE
#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <unistd.h>

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhShimArt", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RhShimArt", __VA_ARGS__)

static const char kMapAnonSym[] =
    "_ZN3art6MemMap12MapAnonymousEPKcPhmibbPS0_PNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb";

struct find_ctx {
    const char *name;
    void *result;
};

static int ends_with(const char *s, const char *sfx) {
    if (!s || !sfx) return 0;
    size_t sl = strlen(s), xl = strlen(sfx);
    return sl >= xl && strcmp(s + sl - xl, sfx) == 0;
}

static void *lookup_elf_sym_in_dyn(Elf64_Addr bias, const Elf64_Dyn *dyn, const char *name) {
    const Elf64_Sym *symtab = NULL;
    const char *strtab = NULL;
    const uint32_t *hash = NULL;
    const uint32_t *gnu_hash = NULL;
    for (const Elf64_Dyn *d = dyn; d && d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_SYMTAB) symtab = (const Elf64_Sym *)(bias + d->d_un.d_ptr);
        else if (d->d_tag == DT_STRTAB) strtab = (const char *)(bias + d->d_un.d_ptr);
        else if (d->d_tag == DT_HASH) hash = (const uint32_t *)(bias + d->d_un.d_ptr);
        else if (d->d_tag == DT_GNU_HASH) gnu_hash = (const uint32_t *)(bias + d->d_un.d_ptr);
    }
    if (!symtab || !strtab) return NULL;
    if (hash) {
        uint32_t nchain = hash[1];
        for (uint32_t i = 0; i < nchain; i++) {
            const char *nm = strtab + symtab[i].st_name;
            if (strcmp(nm, name) == 0 && symtab[i].st_value != 0) {
                return (void *)(bias + symtab[i].st_value);
            }
        }
    }
    if (gnu_hash) {
        uint32_t nbuckets = gnu_hash[0];
        uint32_t symoffset = gnu_hash[1];
        uint32_t bloom_size = gnu_hash[2];
        const Elf64_Addr *bloom = (const Elf64_Addr *)(gnu_hash + 4);
        const uint32_t *buckets = (const uint32_t *)(bloom + bloom_size);
        const uint32_t *chains = buckets + nbuckets;
        uint32_t max_sym = symoffset;
        for (uint32_t b = 0; b < nbuckets; b++) {
            if (buckets[b] > max_sym) max_sym = buckets[b];
        }
        if (max_sym >= symoffset) {
            uint32_t idx = max_sym - symoffset;
            while ((chains[idx] & 1u) == 0) idx++;
            uint32_t nsyms = symoffset + idx + 1;
            for (uint32_t i = symoffset; i < nsyms; i++) {
                const char *nm = strtab + symtab[i].st_name;
                if (strcmp(nm, name) == 0 && symtab[i].st_value != 0) {
                    return (void *)(bias + symtab[i].st_value);
                }
            }
        }
    }
    return NULL;
}

static int find_artbase_cb(struct dl_phdr_info *info, size_t sz, void *data) {
    (void)sz;
    struct find_ctx *ctx = (struct find_ctx *)data;
    if (ctx->result) return 1;
    if (!ends_with(info->dlpi_name, "/libartbase.so") &&
        strcmp(info->dlpi_name ? info->dlpi_name : "", "libartbase.so") != 0) {
        return 0;
    }
    for (Elf64_Half i = 0; i < info->dlpi_phnum; i++) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            const Elf64_Dyn *dyn =
                (const Elf64_Dyn *)(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            void *p = lookup_elf_sym_in_dyn(info->dlpi_addr, dyn, ctx->name);
            if (p) {
                ctx->result = p;
                return 1;
            }
        }
    }
    return 0;
}

void *rh_artbase_sym(const char *name) {     // libartbase's own version of a function we stand in front of
    void *fn = dlsym(RTLD_NEXT, name);
    if (!fn) {
        void *h = dlopen("/apex/com.android.art/lib64/libartbase.so", RTLD_NOW | RTLD_NOLOAD);
        if (!h) h = dlopen("libartbase.so", RTLD_NOW | RTLD_NOLOAD);
        if (h) fn = dlsym(h, name);
    }
    if (!fn) {
        struct find_ctx ctx = {.name = name};
        dl_iterate_phdr(find_artbase_cb, &ctx);
        fn = ctx.result;
    }
    if (!fn) LOGE("failed to resolve %s in libartbase.so", name);
    return fn;
}
static void *resolve_real_map_anonymous(void) {
    static void *cached = NULL;
    void *fn = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if (fn) return fn;

    fn = rh_artbase_sym(kMapAnonSym);
    if (fn) __atomic_store_n(&cached, fn, __ATOMIC_RELEASE);
    return fn;
}

static uintptr_t try_probe_gap(uintptr_t gap_start, uintptr_t gap_end,
                               size_t size, uintptr_t expected_ptr) {
    if (gap_end <= gap_start) return 0;
    uintptr_t off = expected_ptr & 0xffffUL;
    uintptr_t cand = (gap_start & ~0xffffUL) | off;
    if (cand < gap_start) cand += 0x10000UL;
    while (cand < gap_end && (gap_end - cand) >= size) {
        void *p = (void *)syscall(__NR_mmap, (void *)cand, size, PROT_NONE,
                                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE,
                                  -1, 0);
        if (p == (void *)cand) {
            syscall(__NR_munmap, p, size);
            return cand;
        }
        cand += 0x100000UL;
    }
    return 0;
}

static const char *parse_hex_u64(const char *p, const char *end, uintptr_t *out) {
    uintptr_t v = 0;
    int any = 0;
    while (p < end) {
        char c = *p;
        if (c >= '0' && c <= '9') v = (v << 4) | (uintptr_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (v << 4) | (uintptr_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = (v << 4) | (uintptr_t)(c - 'A' + 10);
        else break;
        any = 1;
        p++;
    }
    if (!any) return NULL;
    *out = v;
    return p;
}

static uintptr_t scan_maps_for_aligned_gap(uintptr_t search_lo, uintptr_t search_hi,
                                           size_t size, uintptr_t expected_ptr) {
    int fd = (int)syscall(__NR_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return 0;

    char buf[4096];
    size_t len = 0;
    uintptr_t cur = search_lo;
    uintptr_t found = 0;

    for (;;) {
        ssize_t n = (ssize_t)syscall(__NR_read, fd, buf + len, sizeof(buf) - len);
        if (n < 0) break;
        len += (size_t)n;
        size_t pos = 0;
        while (pos < len) {
            char *nl = memchr(buf + pos, '\n', len - pos);
            if (!nl) break;
            const char *line = buf + pos;
            const char *lend = nl;
            pos = (size_t)(nl - buf) + 1;

            uintptr_t rstart = 0, rend = 0;
            const char *q = parse_hex_u64(line, lend, &rstart);
            if (!q || q >= lend || *q != '-') continue;
            q = parse_hex_u64(q + 1, lend, &rend);
            if (!q) continue;

            if (rend <= cur) continue;
            uintptr_t gap_end = rstart < search_hi ? rstart : search_hi;
            if (cur < gap_end) {
                found = try_probe_gap(cur, gap_end, size, expected_ptr);
                if (found) break;
            }
            if (rend > cur) cur = rend;
            if (cur >= search_hi) break;
        }
        if (found || cur >= search_hi || n == 0) break;
        if (pos > 0) {
            len -= pos;
            memmove(buf, buf + pos, len);
        } else if (len == sizeof(buf)) {
            /* Line longer than buffer: discard stale prefix. */
            len = 0;
        }
    }
    syscall(__NR_close, fd);
    if (!found && cur < search_hi) {
        found = try_probe_gap(cur, search_hi, size, expected_ptr);
    }
    return found;
}

static void *find_free_aligned_low4gb_addr(size_t size, uintptr_t expected_ptr) {
    if (size == 0) return NULL;
    /* Spread starting VA by pid across 0x20000000..0x3c000000, then fallback. */
    uintptr_t spread = ((uintptr_t)(getpid() & 7)) * 0x04000000UL;
    uintptr_t p = scan_maps_for_aligned_gap(0x20000000UL + spread, 0x6c000000UL, size, expected_ptr);
    if (!p && spread > 0) {
        p = scan_maps_for_aligned_gap(0x10000000UL, 0x20000000UL + spread, size, expected_ptr);
    }
    if (!p) {
        p = scan_maps_for_aligned_gap(0x80000000UL, 0xe0000000UL, size, expected_ptr);
    }
    return (void *)p;
}

// ro.rh.low4g=1 (default off): where ART's next map below 4 GB goes, from one read of /proc/self/maps.
// ART asks for "anywhere below 4 GB" (no address) for its heap and other spaces and then looks for room itself: from a
// random start in the lowest 1 GB, page by page, with mmap + munmap + msync for every page that is taken. A stock zygote
// starts with that range empty. A slot runs inside the host app's process, whose own runtime holds 0x02000000-0x4c383000
// there (Tab S9), so ART walks over up to 300 000 taken pages in every slot. This finds the same place, the first gap
// that fits from the same kind of random start, and passes it as the address. When the address does not work out (a map
// made in between), ART's own search runs as before.
// =2: that search starts behind our last map as well. ART's file maps below 4 GB (the JIT's code cache) take no address from
// us, and since ART no longer places the anonymous maps itself, its own position stayed at the random start: the page by page
// walk was not saved, the JIT did it.
#define LOW_MIN 0x10000UL
#define LOW_END 0x100000000UL
// One line of the map: 1 = done (*found set, or no room up to 4 GB)
static int gap_line(const char *l, const char *e, size_t size, uintptr_t *cur, uintptr_t *found) {
    uintptr_t a, b; const char *q = parse_hex_u64(l, e, &a);
    if (!q || q >= e || *q != '-' || !parse_hex_u64(q + 1, e, &b)) return 0;
    if (a > LOW_END) a = LOW_END;
    if (a > *cur && a - *cur >= size && *cur + size < LOW_END) { *found = *cur; return 1; }
    if (b > *cur) *cur = b;
    return *cur + size >= LOW_END;
}
static uintptr_t first_gap(uintptr_t from, size_t size) {
    int fd = (int)syscall(__NR_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) return 0;
    char buf[4096]; size_t len = 0; uintptr_t cur = from, found = 0; int skip = 0, done = 0;
    while (!done) {                                                 // ends at the first line above 4 GB (there always is one)
        ssize_t n = (ssize_t)syscall(__NR_read, fd, buf + len, sizeof buf - len);
        if (n <= 0) break;
        len += (size_t)n; size_t pos = 0;
        for (char *nl; !done && (nl = memchr(buf + pos, '\n', len - pos)); pos = (size_t)(nl - buf) + 1) {
            if (skip) skip = 0;                                     // the rest of a line that was too long
            else done = gap_line(buf + pos, nl, size, &cur, &found);
        }
        if (pos) { len -= pos; memmove(buf, buf + pos, len); }
        else if (len == sizeof buf) {                               // longer than the buffer: its range is at the start
            if (!skip) done = gap_line(buf, buf + len, size, &cur, &found);
            len = 0; skip = 1;
        }
    }
    syscall(__NR_close, fd);
    return found;
}
static int g_low4g = -1; static uintptr_t g_low_next, *g_art_next;
static uintptr_t low4g_addr(const char *name, size_t size) {
    if (g_low4g < 0) {
        char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.low4g", v); g_low4g = v[0] == '1' ? 1 : v[0] == '2' ? 2 : 0;
        if (g_low4g) g_art_next = (uintptr_t *)rh_artbase_sym("_ZN3art6MemMap13next_mem_pos_E");
        uint32_t r = 0; if (g_low4g && getrandom(&r, sizeof r, 0) != sizeof r) g_low4g = 0;
        g_low_next = LOW_MIN + (r & 0x3fffc000UL);                  // ART's CreateStartPos, 16 KB steps
    }
    if (!g_low4g || !size) return 0;
    size = (size + 0xfffUL) & ~0xfffUL;
    uintptr_t p = first_gap(__atomic_load_n(&g_low_next, __ATOMIC_RELAXED), size); if (!p) p = first_gap(LOW_MIN, size);
    if (p) __atomic_store_n(&g_low_next, p + size, __ATOMIC_RELAXED);
    uintptr_t q = g_art_next ? __atomic_load_n(g_art_next, __ATOMIC_RELAXED) : 0;     // where ART's own search would begin
    if (p && q && g_low4g == 2) __atomic_store_n(g_art_next, p + size, __ATOMIC_RELAXED);
    if (size >= 0x4000000UL)     // the walk that 1 leaves to the JIT and 2 saves: from there to the first 64 MB that are free
        LOGI("low4g: %s size=%#zx -> %#lx, ART's own %#lx to %#lx%s", name ? name : "?", size, (unsigned long)p,
             (unsigned long)q, q ? (unsigned long)first_gap(q, 0x4000000UL) : 0UL, p && q && g_low4g == 2 ? " moved" : "");
    return p;
}
// art::MemMap: string name_, begin_, size_, base_begin_, base_size_ (0 = not valid)
__attribute__((visibility("hidden"), used))
int rhshim_low4g_ok(const void *memmap, size_t size) {
    size_t got = ((const size_t *)memmap)[6];
    if (got && got != ((size + 0xfffUL) & ~0xfffUL)) { g_low4g = 0; LOGE("low4g: unknown MemMap layout, off"); }
    if (!got) LOGI("low4g: the address was taken, ART searches");
    return got != 0;
}

uintptr_t rh_bootimg_addr(size_t size);     // rhshim_bootimg.c (ro.rh.bootimg): one address for all slots, 0 = not in use
void rh_bootimg_marked(size_t bytes);
__attribute__((visibility("hidden"), used))
void *rhshim_art_filter(const char *name, void *expected_ptr, size_t byte_count,
                        int flags, void *reservation, void **real_out, int *retry) {
    void *real_fn = resolve_real_map_anonymous();
    *real_out = real_fn; *retry = 0;
    int low_4gb = flags & 1;
    int reuse = (flags >> 1) & 1;
    if (name && strncmp(name, "Boot image", 10) == 0 &&
        expected_ptr != NULL && low_4gb != 0 && reuse == 0 && reservation == NULL) {
        void *chosen = (void *)rh_bootimg_addr(byte_count);
        if (!chosen) chosen = find_free_aligned_low4gb_addr(byte_count, (uintptr_t)expected_ptr);
        static int logged = 0;
        if (!logged) {
            logged = 1;
            LOGI("boot image reservation '%s' size=%#zx hint=%p -> %p (64KiB delta-aligned)",
                 name, byte_count, expected_ptr, chosen);
        }
        return chosen;
    }
    if (name && !strcmp(name, "Marked objects")) rh_bootimg_marked(byte_count);
    if (expected_ptr == NULL && low_4gb && !reuse && reservation == NULL) {
        void *p = (void *)low4g_addr(name, byte_count); *retry = p != NULL; return p;
    }
    return expected_ptr;
}

// x0 name, x1 address, x2 size, w3 prot, w4 below 4 GB, w5 reuse, x6 reservation, x7 error, [sp] debug name; the MemMap
// is returned at x8. Usually a tail call with the address changed. With an address of ours for a caller that named none
// (retry): call, look at the result, and when it is not valid (an empty MemMap, nothing to destroy) call again with none.
__asm__(
    ".text\n"
    ".global _ZN3art6MemMap12MapAnonymousEPKcPhmibbPS0_PNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb\n"
    ".type _ZN3art6MemMap12MapAnonymousEPKcPhmibbPS0_PNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb, %function\n"
    "_ZN3art6MemMap12MapAnonymousEPKcPhmibbPS0_PNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb:\n"
    "    sub sp, sp, #112\n"
    "    stp x29, x30, [sp, #0]\n"
    "    add x29, sp, #0\n"
    "    stp x0, x1, [sp, #16]\n"
    "    stp x2, x3, [sp, #32]\n"
    "    stp x4, x5, [sp, #48]\n"
    "    stp x6, x7, [sp, #64]\n"
    "    str x8, [sp, #80]\n"
    "    and w3, w4, #1\n"
    "    and w9, w5, #1\n"
    "    orr w3, w3, w9, lsl #1\n"
    "    mov x4, x6\n"
    "    add x5, sp, #88\n"
    "    add x6, sp, #96\n"
    "    bl rhshim_art_filter\n"
    "    mov x9, x0\n"
    "    ldr x16, [sp, #88]\n"
    "    cbz x16, 1f\n"
    "    ldr w10, [sp, #96]\n"
    "    cbz w10, 2f\n"
    "    ldr x0, [sp, #16]\n"
    "    mov x1, x9\n"
    "    ldp x2, x3, [sp, #32]\n"
    "    ldp x4, x5, [sp, #48]\n"
    "    ldp x6, x7, [sp, #64]\n"
    "    ldr x8, [sp, #80]\n"
    "    ldr x11, [sp, #112]\n"
    "    str x11, [sp, #-16]!\n"
    "    blr x16\n"
    "    add sp, sp, #16\n"
    "    ldr x0, [sp, #80]\n"
    "    ldr x1, [sp, #32]\n"
    "    bl rhshim_low4g_ok\n"
    "    cbz w0, 3f\n"
    "    ldp x29, x30, [sp, #0]\n"
    "    add sp, sp, #112\n"
    "    ret\n"
    "3:  mov x9, #0\n"
    "    ldr x16, [sp, #88]\n"
    "2:  ldr x0, [sp, #16]\n"
    "    mov x1, x9\n"
    "    ldp x2, x3, [sp, #32]\n"
    "    ldp x4, x5, [sp, #48]\n"
    "    ldp x6, x7, [sp, #64]\n"
    "    ldp x29, x30, [sp, #0]\n"
    "    ldr x8, [sp, #80]\n"
    "    add sp, sp, #112\n"
    "    br x16\n"
    "1:\n"
    "    brk #0\n"
    ".size _ZN3art6MemMap12MapAnonymousEPKcPhmibbPS0_PNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb, . - _ZN3art6MemMap12MapAnonymousEPKcPhmibbPS0_PNSt3__112basic_stringIcNS5_11char_traitsIcEENS5_9allocatorIcEEEEb\n"
);
