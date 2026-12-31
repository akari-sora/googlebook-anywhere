// rhbench_sg: raw-ioctl scatter-gather test (BINDER_TYPE_PTR with parent fix-up + BINDER_TYPE_FDA), the object
// types HIDL uses. Quartz ships no hwservicemanager/HIDL user, so both ends are this program (on /dev/hwbinder).
//   rhbench_sg server   become the hwbinder context manager, check one SG transaction, write through its fds, reply
//   rhbench_sg client   send parent{child_ptr, fds[2]} + child string + FDA(2 pipe write ends) to handle 0
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
struct parent { uint64_t child_ptr; uint32_t fds[2]; };
static int bfd;
static int bwr(void *w, size_t wl, void *r, size_t rl, size_t *got) {
    struct binder_write_read b = { wl, 0, (uintptr_t)w, rl, 0, (uintptr_t)r };
    int rc; do rc = ioctl(bfd, BINDER_WRITE_READ, &b); while (rc < 0 && errno == EINTR);
    if (got) *got = b.read_consumed; return rc;
}
static int open_dev(void) {
    bfd = open("/dev/hwbinder", O_RDWR | O_CLOEXEC); if (bfd < 0) { printf("FAIL open /dev/hwbinder errno=%d\n", errno); return -1; }
    if (mmap(NULL, 1024 * 1024 - 8192, PROT_READ, MAP_PRIVATE | MAP_NORESERVE, bfd, 0) == MAP_FAILED) { printf("FAIL mmap\n"); return -1; }
    return 0;
}
int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2 || open_dev()) return 2;
    if (!strcmp(argv[1], "server")) {
        struct flat_binder_object cm = { .flags = FLAT_BINDER_FLAG_TXN_SECURITY_CTX };
        if (ioctl(bfd, BINDER_SET_CONTEXT_MGR_EXT, &cm)) { printf("FAIL set_context_mgr errno=%d\n", errno); return 3; }
        uint32_t enter = BC_ENTER_LOOPER; bwr(&enter, 4, NULL, 0, NULL);
        printf("server: hwbinder context manager ready\n");
        for (;;) {
            uint8_t rb[512]; size_t got = 0; if (bwr(NULL, 0, rb, sizeof rb, &got)) return 4;
            for (size_t p = 0; p < got;) {
                uint32_t cmd; memcpy(&cmd, rb + p, 4); p += 4;
                if (cmd != BR_TRANSACTION && cmd != BR_TRANSACTION_SEC_CTX) { p += _IOC_SIZE(cmd); continue; }
                struct binder_transaction_data tr; memcpy(&tr, rb + p, sizeof tr); p += _IOC_SIZE(cmd);
                const uint8_t *data = (const uint8_t *)(uintptr_t)tr.data.ptr.buffer; const uint64_t *offs = (const uint64_t *)(uintptr_t)tr.data.ptr.offsets;
                int ok = tr.offsets_size == 24;
                const struct binder_buffer_object *par = (const void *)(data + offs[0]), *chi = (const void *)(data + offs[1]);
                const struct binder_fd_array_object *fda = (const void *)(data + offs[2]);
                ok = ok && par->hdr.type == BINDER_TYPE_PTR && chi->hdr.type == BINDER_TYPE_PTR && fda->hdr.type == BINDER_TYPE_FDA && fda->num_fds == 2;
                const struct parent *pp = (const struct parent *)(uintptr_t)par->buffer;
                const char *child = (const char *)(uintptr_t)chi->buffer;
                int fixed = ok && pp->child_ptr == chi->buffer && !strcmp(child, "hello-ptr");
                int fdok = 0;
                if (ok) for (int k = 0; k < 2; k++) { char m[32]; int n = snprintf(m, sizeof m, "fda-ok-%d", k); if (write(pp->fds[k], m, n) == n) fdok++; close(pp->fds[k]); }
                printf("server: code %u from pid %d: objects=%d parent_fixup=%d child=\"%s\" fds_written=%d\n", tr.code, tr.sender_pid, ok, fixed, ok ? child : "?", fdok);
                int32_t result = (ok && fixed && fdok == 2) ? 0 : -1;
                struct __attribute__((packed)) { uint32_t c1; uint64_t buf; uint32_t c2; struct binder_transaction_data r; } w;
                memset(&w, 0, sizeof w); w.c1 = BC_FREE_BUFFER; w.buf = tr.data.ptr.buffer; w.c2 = BC_REPLY;
                w.r.data_size = 4; w.r.data.ptr.buffer = (uintptr_t)&result;
                uint8_t rb2[64]; bwr(&w, sizeof w, rb2, sizeof rb2, NULL);
                if (argc > 2) return 0;
            }
        }
    }
    int p0[2], p1[2]; pipe(p0); pipe(p1);
    struct parent par = { 0, { (uint32_t)p0[1], (uint32_t)p1[1] } }; static const char child[] = "hello-ptr";
    struct { struct binder_buffer_object par, chi; struct binder_fd_array_object fda; } obj;
    memset(&obj, 0, sizeof obj);
    obj.par.hdr.type = BINDER_TYPE_PTR; obj.par.buffer = (uintptr_t)&par; obj.par.length = sizeof par;
    obj.chi.hdr.type = BINDER_TYPE_PTR; obj.chi.flags = BINDER_BUFFER_FLAG_HAS_PARENT; obj.chi.buffer = (uintptr_t)child; obj.chi.length = sizeof child;
    obj.chi.parent = 0; obj.chi.parent_offset = offsetof(struct parent, child_ptr);
    obj.fda.hdr.type = BINDER_TYPE_FDA; obj.fda.num_fds = 2; obj.fda.parent = 0; obj.fda.parent_offset = offsetof(struct parent, fds);
    uint64_t offs[3] = { offsetof(typeof(obj), par), offsetof(typeof(obj), chi), offsetof(typeof(obj), fda) };
    struct __attribute__((packed)) { uint32_t cmd; struct binder_transaction_data_sg sg; } w; memset(&w, 0, sizeof w);
    w.cmd = BC_TRANSACTION_SG; w.sg.transaction_data.target.handle = 0; w.sg.transaction_data.code = 7; w.sg.transaction_data.flags = TF_ACCEPT_FDS;
    w.sg.transaction_data.data_size = sizeof obj; w.sg.transaction_data.offsets_size = sizeof offs;
    w.sg.transaction_data.data.ptr.buffer = (uintptr_t)&obj; w.sg.transaction_data.data.ptr.offsets = (uintptr_t)offs;
    w.sg.buffers_size = ((sizeof par + 7) & ~7ULL) + ((sizeof child + 7) & ~7ULL);
    uint8_t rb[256]; size_t got = 0; int done = 0; int32_t result = -9; void *wp = &w; size_t wl = sizeof w;
    while (!done) {
        if (bwr(wp, wl, rb, sizeof rb, &got)) { printf("FAIL bwr errno=%d\n", errno); return 5; }
        wp = NULL; wl = 0;
        for (size_t p = 0; p < got;) {
            uint32_t cmd; memcpy(&cmd, rb + p, 4); p += 4;
            if (cmd == BR_REPLY) { struct binder_transaction_data tr; memcpy(&tr, rb + p, sizeof tr); if (tr.data_size >= 4) memcpy(&result, (void *)(uintptr_t)tr.data.ptr.buffer, 4); done = 1; }
            if (cmd == BR_FAILED_REPLY || cmd == BR_DEAD_REPLY) { printf("FAIL transaction: %s\n", cmd == BR_FAILED_REPLY ? "BR_FAILED_REPLY" : "BR_DEAD_REPLY"); return 6; }
            p += _IOC_SIZE(cmd);
        }
    }
    close(p0[1]); close(p1[1]); char a[32] = { 0 }, b[32] = { 0 }; read(p0[0], a, sizeof a - 1); read(p1[0], b, sizeof b - 1);
    int pass = result == 0 && !strcmp(a, "fda-ok-0") && !strcmp(b, "fda-ok-1");
    printf("%s PTR+FDA scatter-gather: server result %d, pipe0 \"%s\", pipe1 \"%s\"\n", pass ? "PASS" : "FAIL", result, a, b);
    return pass ? 0 : 7;
}
