// rhbench_svc: G2 test service and client built only on the GUEST's original libbinder_ndk.so (+ libbinder.so),
// loaded with dlopen under the guest linker. Exercises: FD objects, nested calls, thread pools, death notification.
//   rhbench_svc serve NAME      register NAME with the original servicemanager, thread pool of 4, then join
//   rhbench_svc client NAME     FD test, nested-call test, thread-pool test
//   rhbench_svc watch NAME      linkToDeath on NAME and wait up to 30 s for the obituary
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct AIBinder AIBinder; typedef struct AIBinder_Class AIBinder_Class; typedef struct AParcel AParcel;
typedef struct AIBinder_DeathRecipient AIBinder_DeathRecipient;
typedef int32_t binder_status_t;
typedef void *(*onCreate_t)(void *); typedef void (*onDestroy_t)(void *);
typedef binder_status_t (*onTransact_t)(AIBinder *, uint32_t, const AParcel *, AParcel *);
typedef binder_status_t (*onDump_t)(AIBinder *, int, const char **, uint32_t);
#define F(ret, name, args) static ret(*name) args
F(AIBinder_Class *, AIBinder_Class_define, (const char *, onCreate_t, onDestroy_t, onTransact_t));
F(void, AIBinder_Class_setOnDump, (AIBinder_Class *, onDump_t));
F(AIBinder *, AIBinder_new, (const AIBinder_Class *, void *));
F(int32_t, AServiceManager_addService, (AIBinder *, const char *));
F(AIBinder *, AServiceManager_checkService, (const char *));
F(bool, ABinderProcess_setThreadPoolMaxThreadCount, (uint32_t));
F(void, ABinderProcess_startThreadPool, (void));
F(void, ABinderProcess_joinThreadPool, (void));
F(bool, AIBinder_associateClass, (AIBinder *, const AIBinder_Class *));
F(binder_status_t, AIBinder_prepareTransaction, (AIBinder *, AParcel **));
F(binder_status_t, AIBinder_transact, (AIBinder *, uint32_t, AParcel **, AParcel **, uint32_t));
F(void, AParcel_delete, (AParcel *));
F(binder_status_t, AParcel_writeInt32, (AParcel *, int32_t));
F(binder_status_t, AParcel_readInt32, (const AParcel *, int32_t *));
F(binder_status_t, AParcel_writeStrongBinder, (AParcel *, AIBinder *));
F(binder_status_t, AParcel_readStrongBinder, (const AParcel *, AIBinder **));
F(binder_status_t, AParcel_writeParcelFileDescriptor, (AParcel *, int));
F(binder_status_t, AParcel_readParcelFileDescriptor, (const AParcel *, int *));
F(AIBinder_DeathRecipient *, AIBinder_DeathRecipient_new, (void (*)(void *)));
F(binder_status_t, AIBinder_linkToDeath, (AIBinder *, AIBinder_DeathRecipient *, void *));
F(void, AIBinder_decStrong, (AIBinder *));
F(binder_status_t, AIBinder_ping, (AIBinder *));
F(binder_status_t, AParcel_writeString, (AParcel *, const char *, int32_t));
static void load(void) {
    void *h = dlopen("libbinder_ndk.so", RTLD_NOW); if (!h) { printf("FAIL dlopen libbinder_ndk: %s\n", dlerror()); exit(2); }
#define L(n) do { *(void **)&n = dlsym(h, #n); if (!n) { printf("FAIL dlsym %s\n", #n); exit(2); } } while (0)
    L(AIBinder_Class_define); L(AIBinder_Class_setOnDump); L(AIBinder_new); L(AServiceManager_addService); L(AServiceManager_checkService);
    L(ABinderProcess_setThreadPoolMaxThreadCount); L(ABinderProcess_startThreadPool); L(ABinderProcess_joinThreadPool);
    L(AIBinder_associateClass); L(AIBinder_prepareTransaction); L(AIBinder_transact); L(AParcel_delete); L(AParcel_writeInt32);
    L(AParcel_readInt32); L(AParcel_writeStrongBinder); L(AParcel_readStrongBinder); L(AParcel_writeParcelFileDescriptor);
    L(AParcel_readParcelFileDescriptor); L(AIBinder_DeathRecipient_new); L(AIBinder_linkToDeath); L(AIBinder_decStrong); L(AIBinder_ping); L(AParcel_writeString);
}
static void *cr(void *a) { return a; }
static void de(void *u) { (void)u; }
static AIBinder_Class *g_cb_class; static AIBinder *g_stored;
static volatile int g_ow_next, g_ow_bad, g_ow_active, g_ow_overlap;

static binder_status_t cb_transact(AIBinder *b, uint32_t code, const AParcel *in, AParcel *out) {
    int32_t v = 0; AParcel_readInt32(in, &v);
    printf("  callback ran on tid %d (code %u, arg %d)\n", gettid(), code, v); fflush(stdout);
    return AParcel_writeInt32(out, v * 6);
}
static binder_status_t svc_transact(AIBinder *b, uint32_t code, const AParcel *in, AParcel *out) {
    if (code == 1) {   // FD: write into the caller's descriptor
        int fd = -1; binder_status_t s = AParcel_readParcelFileDescriptor(in, &fd);
        if (s || fd < 0) return AParcel_writeInt32(out, -1);
        struct stat st; fstat(fd, &st);
        dprintf(fd, "service pid %d got fd %d (mode %o) and wrote this line through it\n", getpid(), fd, st.st_mode & S_IFMT);
        close(fd); return AParcel_writeInt32(out, 0);
    }
    if (code == 2) {   // NEST: call the caller's callback while the caller waits for this reply
        AIBinder *cb = NULL; AParcel_readStrongBinder(in, &cb); if (!cb) return AParcel_writeInt32(out, -2);
        AIBinder_associateClass(cb, g_cb_class);
        AParcel *pin = NULL, *pout = NULL; AIBinder_prepareTransaction(cb, &pin); AParcel_writeInt32(pin, 7);
        binder_status_t s = AIBinder_transact(cb, 1, &pin, &pout, 0); int32_t v = -3; if (!s) AParcel_readInt32(pout, &v);
        if (pout) AParcel_delete(pout);
        return AParcel_writeInt32(out, s ? -4 : v);
    }
    if (code == 3) { usleep(200000); return AParcel_writeInt32(out, gettid()); }   // SLEEP: thread-pool test
    if (code == 7) {   // ONEWAY sequence check: must arrive in order and never overlap
        int32_t seq = -1; AParcel_readInt32(in, &seq);
        if (__atomic_add_fetch(&g_ow_active, 1, __ATOMIC_SEQ_CST) > 1) g_ow_overlap++;
        if (seq != g_ow_next) g_ow_bad++; g_ow_next = seq + 1; usleep(200);
        __atomic_sub_fetch(&g_ow_active, 1, __ATOMIC_SEQ_CST); return 0;
    }
    if (code == 8) { AParcel_writeInt32(out, g_ow_next); AParcel_writeInt32(out, g_ow_bad); return AParcel_writeInt32(out, g_ow_overlap); }
    if (code == 5) { AIBinder *cb = NULL; AParcel_readStrongBinder(in, &cb); g_stored = cb; return AParcel_writeInt32(out, cb ? 0 : -1); }   // STORE
    if (code == 6) {   // CALL the stored callback (its creator dropped every local reference after STORE)
        if (!g_stored) return AParcel_writeInt32(out, -2);
        AIBinder_associateClass(g_stored, g_cb_class); AParcel *pin = NULL, *pout = NULL; AIBinder_prepareTransaction(g_stored, &pin); AParcel_writeInt32(pin, 5);
        binder_status_t s = AIBinder_transact(g_stored, 1, &pin, &pout, 0); int32_t v = -3; if (!s) AParcel_readInt32(pout, &v); if (pout) AParcel_delete(pout);
        return AParcel_writeInt32(out, s ? -4 : v);
    }
    return -1;
}
static binder_status_t svc_dump(AIBinder *b, int fd, const char **args, uint32_t n) {
    dprintf(fd, "rhbench_svc dump: pid %d tid %d, %u args, fd %d arrived and is writable\n", getpid(), gettid(), n, fd); return 0;
}
static AIBinder *g_svc; static AIBinder_Class *g_class;
struct pr { int tid; int status; };
static void *pool_call(void *arg) {
    struct pr *r = arg; AParcel *in = NULL, *out = NULL; AIBinder_prepareTransaction(g_svc, &in);
    r->status = AIBinder_transact(g_svc, 3, &in, &out, 0); if (!r->status) AParcel_readInt32(out, &r->tid);
    if (out) AParcel_delete(out); return NULL;
}
static volatile int g_died;
static void on_died(void *c) { g_died = 1; printf("  obituary received for %s on tid %d\n", (const char *)c, gettid()); fflush(stdout); }
static int cmpd(const void *x, const void *y) { double p = *(const double *)x, q = *(const double *)y; return p < q ? -1 : p > q; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 3) { printf("usage: rhbench_svc serve|client|watch NAME\n"); return 2; }
    load();
    g_class = AIBinder_Class_define("rh.test.IRhTest", cr, de, svc_transact);
    g_cb_class = AIBinder_Class_define("rh.test.IRhCallback", cr, de, cb_transact);
    if (!strcmp(argv[1], "serve")) {
        AIBinder_Class_setOnDump(g_class, svc_dump);
        AIBinder *b = AIBinder_new(g_class, NULL);
        ABinderProcess_setThreadPoolMaxThreadCount(4);
        int32_t e = AServiceManager_addService(b, argv[2]);
        printf("serve: addService(%s) -> %d, pid %d\n", argv[2], e, getpid());
        if (e) return 3;
        ABinderProcess_startThreadPool(); ABinderProcess_joinThreadPool(); return 0;
    }
    if (!strcmp(argv[1], "hostalias") && argc > 3) {   // publish host service argv[2] in the guest servicemanager as argv[3]
        int (*alias)(const char *) = (int (*)(const char *))dlsym(RTLD_DEFAULT, "rh_binder_host_alias");
        ABinderProcess_setThreadPoolMaxThreadCount(0);   // opens the (emulated) driver so the broker knows this PID
        int k = alias ? alias(argv[2]) : -999;
        AIBinder_Class *c = AIBinder_Class_define("rh.host.alias", cr, de, cb_transact); AIBinder *b = AIBinder_new(c, NULL);
        int r = k >= 0 ? AServiceManager_addService(b, argv[3]) : -1;
        printf("hostalias: host %s as guest %s: broker %d, addService %d, pid %d\n", argv[2], argv[3], k, r, getpid());
        if (r) return 1;
        ABinderProcess_joinThreadPool(); return 0;
    }
    if (!strcmp(argv[1], "hostping") && argc > 3) {   // AIBinder_ping latency to service argv[2], argv[3] times
        AIBinder *b = AServiceManager_checkService(argv[2]); if (!b) { printf("FAIL hostping: %s not found\n", argv[2]); return 1; }
        int n = atoi(argv[3]); double *us = calloc(n, sizeof *us); int fails = 0;
        for (int i = 0; i < 20; i++) AIBinder_ping(b);
        for (int i = 0; i < n; i++) { double t0 = now(); if (AIBinder_ping(b)) fails++; us[i] = (now() - t0) * 1e6; }
        qsort(us, n, sizeof *us, cmpd);
        printf("hostping %s n=%d fails=%d min=%.1f p50=%.1f p90=%.1f p99=%.1f max=%.1f us\n", argv[2], n, fails, us[0], us[n / 2], us[n * 9 / 10], us[n * 99 / 100], us[n - 1]);
        return fails ? 1 : 0;
    }
    if (!strcmp(argv[1], "hostsm") && argc > 3) {   // argv[2] = guest alias of the HOST servicemanager: checkService(argv[3]), then ping the result
        AIBinder *sm = AServiceManager_checkService(argv[2]); if (!sm) { printf("FAIL hostsm: %s not found\n", argv[2]); return 1; }
        AIBinder_Class *smc = AIBinder_Class_define("android.os.IServiceManager", cr, de, cb_transact);
        if (!AIBinder_associateClass(sm, smc)) { printf("FAIL hostsm: %s does not report android.os.IServiceManager\n", argv[2]); return 1; }
        AParcel *in = NULL, *out = NULL;   // the interface token (strict mode, work source, 'SYST', descriptor) is written for us
        if (AIBinder_prepareTransaction(sm, &in) || !in) { printf("FAIL hostsm: prepareTransaction\n"); return 1; }
        AParcel_writeString(in, argv[3], (int32_t)strlen(argv[3]));
        binder_status_t s = AIBinder_transact(sm, 2, &in, &out, 0); int32_t st = -1; AIBinder *svc = NULL;
        if (!s) { AParcel_readInt32(out, &st); AParcel_readStrongBinder(out, &svc); } if (out) AParcel_delete(out);
        binder_status_t p = svc ? AIBinder_ping(svc) : -1;
        printf("%s host object in a reply: transact %d, status %d, binder %s, ping on it %d\n", (!s && !st && svc && !p) ? "PASS" : "FAIL", s, st, svc ? "received" : "null", p);
        return (!s && !st && svc && !p) ? 0 : 1;
    }
    g_svc = AServiceManager_checkService(argv[2]);
    if (!g_svc) { printf("FAIL checkService(%s) returned null\n", argv[2]); return 4; }
    AIBinder_associateClass(g_svc, g_class);
    if (!strcmp(argv[1], "watch")) {
        ABinderProcess_setThreadPoolMaxThreadCount(1); ABinderProcess_startThreadPool();
        binder_status_t s = AIBinder_linkToDeath(g_svc, AIBinder_DeathRecipient_new(on_died), argv[2]);
        printf("watch: linkToDeath(%s) -> %d; waiting\n", argv[2], s);
        for (double t0 = now(); !g_died && now() - t0 < 30;) usleep(20000);
        printf("%s death notification\n", g_died ? "PASS" : "FAIL"); return g_died ? 0 : 5;
    }
    int fails = 0;
    {   // FD object: pipe write end travels to the service, which writes through it
        int p[2]; pipe(p); AParcel *in = NULL, *out = NULL; AIBinder_prepareTransaction(g_svc, &in);
        AParcel_writeParcelFileDescriptor(in, p[1]);
        binder_status_t s = AIBinder_transact(g_svc, 1, &in, &out, 0); int32_t r = -9; if (!s) AParcel_readInt32(out, &r);
        close(p[1]); char buf[256] = { 0 }; ssize_t n = read(p[0], buf, sizeof buf - 1); close(p[0]); if (out) AParcel_delete(out);
        printf("%s fd object: status %d reply %d, pipe got %zd bytes: %s", (s == 0 && r == 0 && n > 0) ? "PASS" : "FAIL", s, r, n, n > 0 ? buf : "\n");
        fails += !(s == 0 && r == 0 && n > 0);
    }
    {   // nested call: the service calls our callback while this thread waits for its reply
        AIBinder *cb = AIBinder_new(g_cb_class, NULL); AParcel *in = NULL, *out = NULL; AIBinder_prepareTransaction(g_svc, &in);
        AParcel_writeStrongBinder(in, cb); printf("  caller tid %d\n", gettid());
        binder_status_t s = AIBinder_transact(g_svc, 2, &in, &out, 0); int32_t r = -9; if (!s) AParcel_readInt32(out, &r); if (out) AParcel_delete(out);
        printf("%s nested call: status %d reply %d (expect 42)\n", (s == 0 && r == 42) ? "PASS" : "FAIL", s, r); fails += !(s == 0 && r == 42);
    }
    {   // lifetime: the only strong reference to our callback is the service's (BR_ACQUIRE must keep it alive)
        ABinderProcess_setThreadPoolMaxThreadCount(1); ABinderProcess_startThreadPool();
        AIBinder *cb = AIBinder_new(g_cb_class, NULL); AParcel *in = NULL, *out = NULL; AIBinder_prepareTransaction(g_svc, &in);
        AParcel_writeStrongBinder(in, cb); binder_status_t s1 = AIBinder_transact(g_svc, 5, &in, &out, 0); if (out) AParcel_delete(out);
        AIBinder_decStrong(cb); cb = NULL; usleep(100000);
        in = NULL; out = NULL; AIBinder_prepareTransaction(g_svc, &in);
        binder_status_t s2 = AIBinder_transact(g_svc, 6, &in, &out, 0); int32_t r = -9; if (!s2) AParcel_readInt32(out, &r); if (out) AParcel_delete(out);
        printf("%s remote-only strong reference: store %d, later call %d, reply %d (expect 30)\n", (s1 == 0 && s2 == 0 && r == 30) ? "PASS" : "FAIL", s1, s2, r);
        fails += !(s1 == 0 && s2 == 0 && r == 30);
    }
    {   // one-way ordering: 300 one-way calls to one node, served by a 4-thread pool
        int sendfail = 0;
        for (int i = 0; i < 300; i++) { AParcel *in = NULL, *out = NULL; AIBinder_prepareTransaction(g_svc, &in); AParcel_writeInt32(in, i);
            if (AIBinder_transact(g_svc, 7, &in, &out, 1 /*FLAG_ONEWAY*/)) sendfail++; if (out) AParcel_delete(out); }
        if (sendfail) printf("  %d one-way sends failed\n", sendfail);
        usleep(300000);
        AParcel *in = NULL, *out = NULL; AIBinder_prepareTransaction(g_svc, &in); binder_status_t s = AIBinder_transact(g_svc, 8, &in, &out, 0);
        int32_t n = -1, bad = -1, ov = -1; if (!s) { AParcel_readInt32(out, &n); AParcel_readInt32(out, &bad); AParcel_readInt32(out, &ov); } if (out) AParcel_delete(out);
        printf("%s one-way ordering: %d calls received, %d out of order, %d overlapped\n", (n == 300 && bad == 0 && ov == 0) ? "PASS" : "FAIL", n, bad, ov);
        fails += !(n == 300 && bad == 0 && ov == 0);
    }
    {   // thread pool: 4 concurrent 200 ms calls must be served by several service threads (BR_SPAWN_LOOPER)
        pthread_t th[4]; struct pr r[4] = { { 0 } }; double t0 = now();
        for (int i = 0; i < 4; i++) pthread_create(&th[i], NULL, pool_call, &r[i]);
        for (int i = 0; i < 4; i++) pthread_join(th[i], NULL);
        double el = now() - t0; int distinct = 0;
        for (int i = 0; i < 4; i++) { int seen = 0; for (int j = 0; j < i; j++) if (r[j].tid == r[i].tid) seen = 1; if (!seen && r[i].tid > 0) distinct++; }
        printf("%s thread pool: 4 calls x 200 ms took %.0f ms on %d distinct service threads (tids %d %d %d %d)\n",
               distinct >= 2 ? "PASS" : "FAIL", el * 1000, distinct, r[0].tid, r[1].tid, r[2].tid, r[3].tid);
        fails += distinct < 2;
    }
    return fails;
}
