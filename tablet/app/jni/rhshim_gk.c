// rhshim_gk: removing a guest user runs to its end (ro.rh.gk_remove=1, default off). Only in gatekeeperd.
//
// The guest has no Gatekeeper HAL. Google's gatekeeperd then deletes the user's file and still answers clearSecureUserId
// with EX_ILLEGAL_STATE. LockSettingsService catches only RemoteException: the removal of a user ends there, and the
// user's keys, lock-settings rows and files stay. With the switch on this one answer is "done": without a HAL the file
// was all there was. enroll and verifyChallenge give up before they reach that line, so no PIN can be set, as before.
//
// How: three entries of gatekeeperd's own import table are replaced at its start. Nothing is exported, no other program
// and no library is touched, Google's file stays as it is.
//   AServiceManager_isDeclared  notes what gatekeeperd was told about the HAL.
//   remove                      called in one place only, for the user's file: notes the user on this thread if the file is gone.
//   Status::fromExceptionCode   EX_ILLEGAL_STATE becomes 0 if this thread has just noted a user. Any other call is as before.
// It stays out, and says why, if there is any trace of a HAL (docs/gatekeeper.md), if that cannot be read, or if this is
// another gatekeeperd than the one whose three calls were read.
#define _GNU_SOURCE
#include <android/log.h>
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <link.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#ifndef RH_GK_ROOT      // the direct test has its own folder and its own switch
#define RH_GK_ROOT ""
#define RH_GK_SWITCH "ro.rh.gk_remove"
#endif
#ifndef RH_GK_SHA       // another image, another gatekeeperd: read its calls again (docs/gatekeeper.md), then change this
#define RH_GK_FILE "/system/bin/gatekeeperd"
#define RH_GK_SHA "d81cacf602948568d85ab3506d347877f5c57f4be681dbefacb5eeb4c5a47814"
#endif
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhShimGk", __VA_ARGS__)

// --- rules
#define HAL "android.hardware.gatekeeper"       // the same in an AIDL and a HIDL entry
#define NO_HAL (-5)                             // Status::EX_ILLEGAL_STATE
#define XML_MAX (1 << 20)

// 1: the file names the HAL, 0: it does not, -1: it cannot be read
static int file_names_hal(const char *path) {
    FILE *f = fopen(path, "re"); if (!f) return -1;
    char *b = malloc(XML_MAX); size_t n = b ? fread(b, 1, XML_MAX, f) : 0;
    int r = !b || ferror(f) || n == 0 || n == XML_MAX ? -1 : memmem(b, n, HAL, sizeof HAL - 1) != NULL;
    free(b); fclose(f);
    return r;
}

// The same for every START*.xml in a folder; one that is not there, or is a file, names nothing.
static int dir_names_hal(const char *dir, const char *start, int *files) {
    DIR *d = opendir(dir); if (!d) return errno == ENOENT || errno == ENOTDIR ? 0 : -1;
    int r = 0; struct dirent *e;
    while (!r && (errno = 0, e = readdir(d))) {
        size_t n = strlen(e->d_name); char p[512];
        if (strncmp(e->d_name, start, strlen(start)) || n < 4 || strcmp(e->d_name + n - 4, ".xml")) continue;
        r = (size_t)snprintf(p, sizeof p, "%s/%s", dir, e->d_name) < sizeof p ? file_names_hal(p) : -1;
        ++*files;
    }
    if (!r && errno) r = -1;
    closedir(d);
    return r;
}

// Why the switch must do nothing in this guest, or NULL. The HAL's folder also holds the decision that it is on and its
// failure records, so the folder alone is enough.
static const char *hal_trace(const char *root) {
    static const char *const dirs[][2] = {
        { "/vendor/etc/vintf", "manifest" }, { "/vendor/etc/vintf/manifest", "" }, { "/vendor", "manifest" },
        { "/odm/etc/vintf", "manifest" }, { "/odm/etc/vintf/manifest", "" }, { "/odm/etc", "manifest" } };
    char p[512]; struct stat st; int files = 0, r = 0;
    snprintf(p, sizeof p, "%s/data/vendor/gatekeeper", root);
    if (!lstat(p, &st)) return "the HAL's folder is there";         // empty, or a link to nothing: there
    if (errno != ENOENT) return "the HAL's folder cannot be looked up";
    *strrchr(p, '/') = 0;                       // "not there" counts only if the same call finds the folder it would be in
    if (lstat(p, &st) || !S_ISDIR(st.st_mode)) return "the HAL's folder cannot be looked up";
    for (size_t i = 0; !r && i < sizeof dirs / sizeof *dirs; i++) {
        snprintf(p, sizeof p, "%s%s", root, dirs[i][0]);
        r = dir_names_hal(p, dirs[i][1], &files);
        if (!i && !r && !files) r = -1;         // the vendor's manifest is always there: not seeing it is not "no HAL"
    }
    snprintf(p, sizeof p, "%s/apex", root);
    DIR *d = r ? NULL : opendir(p); struct dirent *e;
    if (!r && !d) r = -1;
    while (!r && (errno = 0, e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        r = (size_t)snprintf(p, sizeof p, "%s/apex/%s/etc/vintf", root, e->d_name) < sizeof p ? dir_names_hal(p, "", &files) : -1;
    }
    if (d && !r && errno) r = -1;
    if (d) closedir(d);
    return r > 0 ? "a HAL is declared" : r < 0 ? "the HAL declarations cannot be read" : NULL;
}

// SHA-256 in hexadecimal: to know a file again, no secret is involved
static void sha256(const uint8_t *m, size_t n, char hex[65]) {
    static const uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
        0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
        0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
        0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
        0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
        0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
    uint32_t h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
#define ROR(x, k) ((x) >> (k) | (x) << (32 - (k)))
    size_t whole = (n + 8) / 64 + 1;            // blocks, with the 0x80 and the length in bits at the end
    for (size_t b = 0; b < whole; b++) {
        uint32_t w[64], v[8];
        for (int i = 0; i < 64; i++) {
            if (i >= 16) { uint32_t x = w[i - 15], y = w[i - 2]; w[i] = w[i - 16] + (ROR(x, 7) ^ ROR(x, 18) ^ x >> 3) + w[i - 7] + (ROR(y, 17) ^ ROR(y, 19) ^ y >> 10); continue; }
            w[i] = 0;
            for (size_t k = 0, at = b * 64 + (size_t)i * 4; k < 4; k++, at++)
                w[i] = w[i] << 8 | (at < n ? m[at] : at == n ? 0x80 : at >= whole * 64 - 8 ? (uint8_t)((uint64_t)n * 8 >> (whole * 64 - 1 - at) * 8) : 0);
        }
        memcpy(v, h, sizeof v);
        for (int i = 0; i < 64; i++) {
            uint32_t a = v[0], e = v[4], t = v[7] + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + K[i] + w[i];
            uint32_t u = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 7 * sizeof *v); v[4] += t; v[0] = t + u;
        }
        for (int i = 0; i < 8; i++) h[i] += v[i];
    }
#undef ROR
    for (int i = 0; i < 8; i++) snprintf(hex + i * 8, 9, "%08x", h[i]);
}

static int g_told = -1;                         // what isDeclared said: -1 never asked, 0 no, 1 yes
static __thread int64_t t_cleared = -1;         // the user whose file this thread has just deleted

static void note_told(const char *instance, bool yes) {
    if (instance && strstr(instance, HAL) && g_told != 1) __atomic_store_n(&g_told, yes, __ATOMIC_RELEASE);
}
static void note_removed(const char *path, int rc, int err) {
    size_t n = path ? strspn(path, "0123456789") : 0;
    t_cleared = n && n <= 10 && !path[n] && (!rc || err == ENOENT) ? strtoll(path, NULL, 10) : -1;
}
static int answer(int code) {
    int64_t user = t_cleared; t_cleared = -1;
    if (code != NO_HAL || user < 0 || __atomic_load_n(&g_told, __ATOMIC_ACQUIRE) != 0) return code;
    LOGI("cleared %lld", (long long)user);
    return 0;
}

// --- the three entries
static bool (*g_is_declared)(const char *);
static int (*g_remove)(const char *);
__attribute__((visibility("hidden"), used)) void *rh_gk_status_real;
__attribute__((visibility("hidden"), used)) int rh_gk_answer(int code) { return answer(code); }

static bool my_is_declared(const char *instance) { bool yes = g_is_declared(instance); note_told(instance, yes); return yes; }
static int my_remove(const char *path) { int rc = g_remove(path), err = errno; note_removed(path, rc, err); errno = err; return rc; }
// w0 the code; the Status is built at x8, which C cannot pass on: a tail call with the code changed.
void rh_gk_status(void);
__asm__(
    ".text\n"
    ".hidden rh_gk_status\n"
    ".global rh_gk_status\n"
    ".type rh_gk_status, %function\n"
    "rh_gk_status:\n"
    "    stp x29, x30, [sp, #-32]!\n"
    "    mov x29, sp\n"
    "    str x8, [sp, #16]\n"
    "    bl rh_gk_answer\n"
    "    ldr x8, [sp, #16]\n"
    "    ldp x29, x30, [sp], #32\n"
    "    adrp x16, rh_gk_status_real\n"
    "    ldr x16, [x16, :lo12:rh_gk_status_real]\n"
    "    br x16\n"
    ".size rh_gk_status, . - rh_gk_status\n"
);

// The program among the loaded objects (the linker comes first): the one whose first segment has the file's bytes. Nobody
// writes to that segment, and it holds the linker's build ID. A name or a path could be another program's.
struct program { const uint8_t *file; size_t size; struct dl_phdr_info at; };
static int is_that_file(struct dl_phdr_info *i, size_t size, void *out) {
    struct program *g = out; (void)size;
    const ElfW(Phdr) *p = i->dlpi_phdr, *end = p + i->dlpi_phnum;
    while (p < end && p->p_type != PT_LOAD) p++;
    if (p == end || p->p_offset || (p->p_flags & (PF_R | PF_W)) != PF_R || !p->p_filesz || p->p_filesz > g->size) return 0;
    if (memcmp((void *)(i->dlpi_addr + p->p_vaddr), g->file, p->p_filesz)) return 0;
    g->at = *i;
    return 1;
}
// NULL: PATH is the file with this sum and the running program is that file, found at *AT.
static const char *known_program(const char *path, const char *want, struct dl_phdr_info *at) {
    const char *why = "gatekeeperd cannot be read"; char hex[65];
    FILE *f = fopen(path, "re"); if (!f) return why;
    uint8_t *b = malloc(XML_MAX); size_t n = b ? fread(b, 1, XML_MAX, f) : 0;
    if (n && n < XML_MAX && !ferror(f)) {
        struct program g = { b, n, {0} };
        sha256(b, n, hex);
        why = strcmp(hex, want) ? "another gatekeeperd" : !dl_iterate_phdr(is_that_file, &g) ? "the program is not that gatekeeperd" : NULL;
        *at = g.at;
    }
    free(b); fclose(f);
    return why;
}

struct entry { const char *name; void *mine, **real; uintptr_t *at; int found; };
// All entries or none. NULL, or why nothing was changed.
static const char *replace_imports(struct dl_phdr_info o, struct entry *e, int count) {
    const ElfW(Dyn) *dyn = NULL; uintptr_t ro = 0, ro_end = 0, base = o.dlpi_addr, lo = UINTPTR_MAX, hi = 0, page = (uintptr_t)getpagesize();
    for (int i = 0; i < o.dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &o.dlpi_phdr[i];
        if (p->p_type == PT_DYNAMIC) dyn = (const void *)(base + p->p_vaddr);
        if (p->p_type == PT_LOAD && p->p_align < page) return "its pages are smaller than the system's";
        if (p->p_type == PT_GNU_RELRO) { ro = base + p->p_vaddr; ro_end = ro + p->p_memsz; }
    }
    const ElfW(Sym) *sym = NULL; const char *str = NULL; const ElfW(Rela) *rel = NULL; size_t bytes = 0, kind = 0;
    for (; dyn && dyn->d_tag != DT_NULL; dyn++) switch (dyn->d_tag) {
        case DT_SYMTAB: sym = (const void *)(base + dyn->d_un.d_ptr); break;
        case DT_STRTAB: str = (const void *)(base + dyn->d_un.d_ptr); break;
        case DT_JMPREL: rel = (const void *)(base + dyn->d_un.d_ptr); break;
        case DT_PLTRELSZ: bytes = dyn->d_un.d_val; break;
        case DT_PLTREL: kind = dyn->d_un.d_val; break;
    }
    if (!sym || !str || !rel || kind != DT_RELA) return "its import table was not found";
    for (size_t i = 0; i < bytes / sizeof *rel; i++) {
        if (ELF64_R_TYPE(rel[i].r_info) != R_AARCH64_JUMP_SLOT) continue;
        const char *name = str + sym[ELF64_R_SYM(rel[i].r_info)].st_name;
        for (int k = 0; k < count; k++) if (!strcmp(name, e[k].name)) { e[k].at = (uintptr_t *)(base + rel[i].r_offset); e[k].found++; }
    }
    for (int k = 0; k < count; k++) {
        uintptr_t a = (uintptr_t)e[k].at;
        if (e[k].found != 1 || !*e[k].at || a < ro || a + sizeof a > ro_end) return "its import table is another one";
        if (a < lo) lo = a;
        if (a + sizeof a > hi) hi = a + sizeof a;
    }
    lo &= ~(page - 1); hi = (hi + page - 1) & ~(page - 1);
    if (mprotect((void *)lo, hi - lo, PROT_READ | PROT_WRITE)) return "its import table stays read-only";
    for (int k = 0; k < count; k++) { *e[k].real = (void *)*e[k].at; __atomic_store_n(e[k].at, (uintptr_t)e[k].mine, __ATOMIC_RELEASE); }
    if (mprotect((void *)lo, hi - lo, PROT_READ)) {
        for (int k = 0; k < count; k++) __atomic_store_n(e[k].at, (uintptr_t)*e[k].real, __ATOMIC_RELEASE);
        return "its import table could not be made read-only again";
    }
    return NULL;
}

__attribute__((constructor)) static void gk_init(void) {
    const char *name = getprogname(), *base = name ? strrchr(name, '/') : NULL; char v[PROP_VALUE_MAX] = {0};
    if (!name || strcmp(base ? base + 1 : name, "gatekeeperd")) return;
    __system_property_get(RH_GK_SWITCH, v);
    if (strcmp(v, "1")) return;
    struct entry e[] = { { "AServiceManager_isDeclared", my_is_declared, (void **)&g_is_declared, NULL, 0 },
                         { "remove", my_remove, (void **)&g_remove, NULL, 0 },
                         { "_ZN7android6binder6Status17fromExceptionCodeEi", rh_gk_status, &rh_gk_status_real, NULL, 0 } };
    const char *why = hal_trace(RH_GK_ROOT);
    struct dl_phdr_info at = {0};
    if (!why) why = known_program(RH_GK_FILE, RH_GK_SHA, &at);
    if (!why) why = replace_imports(at, e, 3);
    LOGI("gk_remove %s%s", why ? "stays out: " : "on", why ? why : "");
}
