// Test builds only (-DRH_CODEC_TEST=milliseconds), never in a release: once the codec library has moved its image (rhshim.shlib.c, CODEC_LEN),
// another thread maps a piece of libc's code again and again, as a loader does, while the library waits this long before it maps the old place again.
// The kernel takes the free places above the hole first, about 105 of this size (two crash records); the thread stops when a piece lies in the hole.
// Then every piece is compared with the file and its copy of abs() is run, as code that was loaded in that moment would be. It does not look at the
// switch: red and green run the same test.
#define CT_MAPS 4000
#define CT_SIZE 0x44000     // of the size of a small odex; the hole is 0x94000, so other loaders still find room in it
static struct { char *place; void *map[CT_MAPS]; int n, stop, running; size_t at; pthread_t t; char want[16]; } ct;      // want: abs() in the file, at: where in a piece
static int codec_test_in(char *p) { return p + CT_SIZE > ct.place && p < ct.place + CODEC_LEN; }
static void *codec_test_load(void *unused) {
    (void)unused; Dl_info d; int (*volatile f)(int) = abs; if (!dladdr((void *)f, &d)) return NULL;
    size_t off = (char *)f - (char *)d.dli_fbase; ct.at = off & 0x3fff;             // libc's code segment: file offset = address
    int fd = r_open(d.dli_fname, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) { LOGI("codec test: no file: %s", strerror(errno)); return NULL; }
    if (pread(fd, ct.want, sizeof ct.want, off) == (ssize_t)sizeof ct.want)
        while (!__atomic_load_n(&ct.stop, __ATOMIC_ACQUIRE) && ct.n < CT_MAPS) {
            void *p = r_mmap(NULL, CT_SIZE, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, off - ct.at); if (p == MAP_FAILED) break;
            ct.map[ct.n++] = p; if (codec_test_in(p)) break;
            usleep(100);
        }
    r_close(fd); return NULL;
}
static void codec_test_moved(void *place) { ct.place = place; ct.running = !pthread_create(&ct.t, NULL, codec_test_load, NULL); }
static int codec_test_fill(void *addr, size_t len, int flags) {
    if (!ct.running || (char *)addr != ct.place || len != CODEC_LEN || !(flags & MAP_FIXED)) return 0;
    usleep(RH_CODEC_TEST * 1000); __atomic_store_n(&ct.stop, 1, __ATOMIC_RELEASE); pthread_join(ct.t, NULL); ct.running = 0; return 1;
}
static void codec_test_filled(void) {
    int in = 0, below = 0, lost = 0, ran = 0;
    for (int i = 0; i < ct.n; i++) { char *p = ct.map[i]; in += codec_test_in(p); below += p + CT_SIZE <= ct.place; lost += memcmp(p + ct.at, ct.want, sizeof ct.want) != 0; }
    LOGI("codec test: place %p, %d ms, %d files mapped, %d in the place, %d below it, %d overwritten", ct.place, RH_CODEC_TEST, ct.n, in, below, lost);
    for (int i = 0; i < ct.n; i++) { char *p = ct.map[i]; ran += ((int (*)(int))(p + ct.at))(-7) == 7; if (!codec_test_in(p)) munmap(p, CT_SIZE); }  // dies here if overwritten
    LOGI("codec test: %d of %d pieces ran", ran, ct.n);
    ct.n = ct.stop = 0;         // a second sandbox in the same process begins its own list
}
// ro.rh.codec_test_old=1: as if the kernel refused MREMAP_DONTUNMAP
static int codec_test_old_kernel(void) { char v[PROP_VALUE_MAX] = {0}; __system_property_get("ro.rh.codec_test_old", v); return v[0] == '1'; }
