// rhshim_release: fewer MADV_DONTNEED calls from processes with their own ART runtime (both switches default off).
//
// tawcroot looks at every MADV_DONTNEED before it lets it through: it reads /proc/self/maps up to the range and refuses
// file-backed memory (third_party/tawcroot/src/rehost.c; that check stays as it is). With the host app's and the guest's
// maps in one process this costs about 3 ms per call, where the callers count on a few microseconds. Two callers make
// most of them, for ranges so small that the memory they give back is not worth it:
// - ro.rh.big_nocache=1: scudo keeps freed large blocks and, when it hands one out again that is bigger than asked for,
//   gives up to 4 pages of it back, whatever the release interval says (secondary.h, retrieve()). Without that cache a
//   large block is one mmap and one munmap, and nothing is given back in pieces.
// - ro.rh.zero_small=1: art::MemMap::FillWithZero, called for the 128 KB work area after every JIT compile. Its contract
//   is "all zero afterwards"; a small, writable map is cleared in place.
#define _GNU_SOURCE
#include <android/log.h>
#include <dlfcn.h>
#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/system_properties.h>

#ifndef M_CACHE_COUNT_MAX
#define M_CACHE_COUNT_MAX (-200)
#endif
#define SMALL (256UL << 10)
static int g_zero_small;
static int on(const char *name) { char v[PROP_VALUE_MAX] = {0}; __system_property_get(name, v); return v[0] == '1'; }
__attribute__((constructor)) static void release_init(void) {
    if (!getenv("RH_ART_GC")) return;
    int big = on("ro.rh.big_nocache"), took = big && mallopt(M_CACHE_COUNT_MAX, 0);
    g_zero_small = on("ro.rh.zero_small");
    if (big || g_zero_small) __android_log_print(ANDROID_LOG_INFO, "RhShimArt", "release: big_nocache=%d%s zero_small=%d", big,
                                                 big && !took ? " (refused by the allocator)" : "", g_zero_small);
}

void *rh_artbase_sym(const char *name);     // rhshim_art.c
// art::MemMap::FillWithZero(bool release_eagerly). art::MemMap: base_begin_ 0x28, base_size_ 0x30, prot_ 0x38 (read in
// libartbase.so: FillWithZero loads the first two, Protect stores the last)
__attribute__((visibility("default"))) void _ZN3art6MemMap12FillWithZeroEb(void *map, int eager) {
    void *begin = *(void **)((char *)map + 0x28); size_t size = *(size_t *)((char *)map + 0x30); int prot = *(int *)((char *)map + 0x38);
    if (g_zero_small && begin && size <= SMALL && (prot & PROT_WRITE)) { memset(begin, 0, size); return; }
    static void (*real)(void *, int); void (*f)(void *, int) = __atomic_load_n(&real, __ATOMIC_ACQUIRE);
    if (!f) { f = (void (*)(void *, int))rh_artbase_sym("_ZN3art6MemMap12FillWithZeroEb"); __atomic_store_n(&real, f, __ATOMIC_RELEASE); }
    if (!f) abort();     // rh_artbase_sym logged why
    f(map, eager & 1);
}
