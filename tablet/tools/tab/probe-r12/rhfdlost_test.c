// rhfdlost_test: what the receiver of a call does when the descriptors of the call never come (the sender was killed between queuing the call
// and sending them), and when many calls with descriptors wait at once. Raw binder ioctls under the userspace broker, as rhfreeze_test.
// Every call carries its own number and a sum over its data. The server compares both when it gets the call and again before it gives the buffer
// back, and the answer repeats the number. Build it with app/jni in the include path: "ask" also looks at the broker's lists.
//   serve           context manager with three threads
//   ask [seconds]   one call with a descriptor: is it answered in time (default 10 s), did the descriptor arrive. Exit status 1: no,
//                   2: some call had wrong contents so far, 4: a list in the arena is damaged, 6: both. With "idle" behind the seconds
//                   it also counts the server's threads that count as awake for 1 s although nothing is to do
//   watch           prints its pid; two threads of a program that nobody kills call without end; at SIGTERM: how often, how many answers were not theirs
//   lose            a one-way call whose descriptor cannot be sent (no room for the socket), then this process ends
//   crowd           the server is busy for 1 s while 40 one-way calls with descriptors queue up, then "ask"
//   storm           prints its pid, then one-way calls with descriptors without end, to be killed at any moment
//   storm2          the same with two-way calls from eight threads, as many apps ask one service (the key store) at once
//   drip            prints its pid, then calls with a pause after each, so that the server is asleep when the next one comes; to be killed
//   ring [seconds]  prints its pid; eight threads call until the server is gone. Exit status 0: every one of them was told (default 3 s)
//   leave US        as storm2, but nobody kills it: the program returns from main after US microseconds, while its other threads call
//   time N          the time of one call with a descriptor, N calls: median and 95th percentile, the same without a descriptor, and of a one-way call
//   press S         8 threads send one-way calls with descriptors for S seconds, with the same signals: prints how many went out and the longest wait
//   batch           six one-way calls in one write, five of them with a descriptor, the fifth without
//   crew N          8 threads at once, N calls with a descriptor each, while a ninth sends them signals; prints as "time" does
//   stat GOOD       all descriptors the server has seen: GOOD of them were files at least, the rest must be -1, never a wrong number
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/android/binder.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "rhbroker_core.h"

enum { GIVE = 1, STAT = 2, BUSY = 4, MARK = 0x4d41524b };
struct counts { int good, none, wrong, contents; uint64_t nr; };   // contents: calls that did not carry their own data; nr: of the call it answers
struct mark { uint32_t magic, tid; uint64_t nr; uint32_t len, hold, sum; uint8_t body[236]; };   // hold: how long the server works on it, us
#define MARK_HEAD offsetof(struct mark, body)
static int fd, hold; static int foreign;   // foreign: answers to another call than ours
static struct counts seen;

static uint32_t mark_sum(const struct mark *m) { uint32_t h = 2166136261u; struct mark c = *m; c.sum = 0; for (size_t i = 0; i < MARK_HEAD + c.len; i++) h = (h ^ ((uint8_t *)&c)[i]) * 16777619u; return h; }
static uint32_t mark_code(uint64_t nr) { return (uint32_t)((nr ^ nr >> 16 ^ nr >> 32) & 0xffff) << 8; }   // the call's record carries this beside the data
static void mark_fill(struct mark *m) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); memset(m, 0, sizeof *m); m->magic = MARK; m->tid = (uint32_t)gettid(); m->hold = (uint32_t)hold;
    m->nr = (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec; m->len = (uint32_t)(m->nr / 1000 % (sizeof m->body + 1)); memset(m->body, (int)(m->nr >> 10), m->len); m->sum = mark_sum(m);
}

static int bwr(void *w, size_t wn, void *r, size_t rn, size_t *got) {
    struct binder_write_read b = { wn, 0, (uintptr_t)w, rn, 0, (uintptr_t)r };
    while (ioctl(fd, BINDER_WRITE_READ, &b)) if (errno != EINTR) return -errno;
    if (got) *got = b.read_consumed;
    return 0;
}

// what: GIVE with a descriptor of this program, else none. Returns the BR_* that ended the call.
static int64_t transact(uint32_t what, int give, int oneway, struct counts *out) {
    static const binder_size_t off0 = 0;
    struct { struct binder_fd_object o; struct mark m; } d = { .o = { .hdr = { BINDER_TYPE_FD } } }; mark_fill(&d.m);
    struct { uint32_t cmd; struct binder_transaction_data tr; } __attribute__((packed)) w;
    int f = give ? open("/proc/self/exe", O_RDONLY | O_CLOEXEC) : -1;
    memset(&w, 0, sizeof w);
    w.cmd = BC_TRANSACTION; w.tr.code = what | mark_code(d.m.nr); w.tr.flags = (oneway ? TF_ONE_WAY : 0) | TF_ACCEPT_FDS;
    w.tr.data_size = MARK_HEAD + d.m.len; w.tr.data.ptr.buffer = (uintptr_t)&d.m;
    if (give) { d.o.fd = (uint32_t)f; w.tr.data_size += sizeof d.o; w.tr.offsets_size = sizeof off0;
        w.tr.data.ptr.buffer = (uintptr_t)&d; w.tr.data.ptr.offsets = (uintptr_t)&off0; }
    uint8_t rb[512]; size_t got; void *wp = &w; size_t wn = sizeof w; int64_t end = 0;
    while (!end) {
        int e = bwr(wp, wn, rb, sizeof rb, &got);
        if (e) { end = e; break; }
        wp = NULL; wn = 0;
        for (size_t p = 0; p + 4 <= got && !end;) {
            uint32_t cmd; memcpy(&cmd, rb + p, 4); p += 4;
            if (cmd == BR_TRANSACTION_COMPLETE && oneway) end = cmd;
            if (cmd == BR_DEAD_REPLY || cmd == BR_FAILED_REPLY || cmd == BR_FROZEN_REPLY) end = cmd;
            if (cmd == BR_REPLY) { struct binder_transaction_data tr; memcpy(&tr, rb + p, sizeof tr);
                struct counts c = { 0 }; if (tr.data_size == sizeof c) memcpy(&c, (void *)(uintptr_t)tr.data.ptr.buffer, sizeof c);
                if (c.nr != d.m.nr) __atomic_add_fetch(&foreign, 1, __ATOMIC_SEQ_CST);
                if (out) *out = c;
                struct { uint32_t cmd; binder_uintptr_t ptr; } __attribute__((packed)) fr = { BC_FREE_BUFFER, tr.data.ptr.buffer };
                bwr(&fr, sizeof fr, NULL, 0, NULL); end = cmd; }
            p += _IOC_SIZE(cmd);
        }
    }
    if (f >= 0) close(f);
    return end;
}

// The call's data: its number, kept in nr[], or NULL and what is wrong with it. first: the number must be newer than the last one of that thread
// and kind; two-way calls may pass one-way ones.
static struct { uint32_t tid; uint64_t nr; } last[4096]; static pthread_mutex_t last_lock = PTHREAD_MUTEX_INITIALIZER;
static const char *wrong_data(const struct binder_transaction_data *tr, struct mark *m, int first) {
    size_t at = tr->offsets_size ? sizeof(struct binder_fd_object) : 0; const char *e = NULL; memset(m, 0, sizeof *m);
    if (tr->data_size < at + MARK_HEAD || tr->data_size > at + sizeof *m) return "size";
    memcpy(m, (const char *)(uintptr_t)tr->data.ptr.buffer + at, tr->data_size - at);
    if (m->magic != MARK || m->len != tr->data_size - at - MARK_HEAD || m->sum != mark_sum(m)) return "sum";
    if ((tr->code & 0xffff00) != mark_code(m->nr)) return "data of another call";
    if (!first) return NULL;
    pthread_mutex_lock(&last_lock); uint32_t who = m->tid * 2 | (tr->flags & TF_ONE_WAY); typeof(last[0]) *l = &last[who % 4096];
    if (l->tid == who && l->nr >= m->nr) e = "seen before"; else { l->tid = who; l->nr = m->nr; }
    pthread_mutex_unlock(&last_lock); return e;
}
static void contents(const char *e, const struct binder_transaction_data *tr, const struct mark *m) {
    if (!e) return;
    __atomic_add_fetch(&seen.contents, 1, __ATOMIC_SEQ_CST);
    printf("WRONG contents: %s (code %x, thread %u, number %llu, %llu bytes)\n", e, tr->code, m->tid, (unsigned long long)m->nr, (unsigned long long)tr->data_size);
}

static void look(const struct binder_transaction_data *tr) {
    if (tr->offsets_size != sizeof(binder_size_t)) return;
    struct binder_fd_object o; memcpy(&o, (void *)(uintptr_t)tr->data.ptr.buffer, sizeof o);
    struct stat a, b; int f = (int)o.fd;
    if (f == -1) { __atomic_add_fetch(&seen.none, 1, __ATOMIC_SEQ_CST); return; }
    int same = !fstat(f, &a) && !stat("/proc/self/exe", &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev;
    __atomic_add_fetch(same ? &seen.good : &seen.wrong, 1, __ATOMIC_SEQ_CST);
    if (same) close(f);
}

static void *loop(void *v) {
    uint32_t enter = BC_ENTER_LOOPER; uint8_t rb[1024]; size_t got; (void)v;
    bwr(&enter, 4, NULL, 0, NULL);
    for (;;) {
        if (bwr(NULL, 0, rb, sizeof rb, &got)) continue;
        for (size_t p = 0; p + 4 <= got;) {
            uint32_t cmd; memcpy(&cmd, rb + p, 4); p += 4;
            if (cmd == BR_TRANSACTION || cmd == BR_TRANSACTION_SEC_CTX) {
                struct binder_transaction_data tr; memcpy(&tr, rb + p, sizeof tr);
                struct mark m, m2; const char *e = wrong_data(&tr, &m, 1); contents(e, &tr, &m);
                look(&tr);
                if ((tr.code & 255) == BUSY) usleep(1000000);
                if (!e && m.hold && m.nr % 4 == 0) usleep(m.hold);
                if (!e) { e = wrong_data(&tr, &m2, 0); contents(e ? e : m2.nr != m.nr ? "changed while in work" : NULL, &tr, &m2); }
                struct counts now = seen; now.nr = m.nr;
                struct { uint32_t c1; binder_uintptr_t ptr; uint32_t c2; struct binder_transaction_data r; } __attribute__((packed)) w;
                memset(&w, 0, sizeof w); w.c1 = BC_FREE_BUFFER; w.ptr = tr.data.ptr.buffer; w.c2 = BC_REPLY;
                w.r.data_size = sizeof now; w.r.data.ptr.buffer = (uintptr_t)&now;
                bwr(&w, tr.flags & TF_ONE_WAY ? 12 : sizeof w, NULL, 0, NULL);
            }
            p += _IOC_SIZE(cmd);
        }
    }
}

static void *lose(void *v) {   // a thread of its own: it has no connection to the broker yet and cannot make one
    int hi = 0; char p[32]; (void)v;
    for (int i = 0; i < 1024; i++) { snprintf(p, sizeof p, "/proc/self/fd/%d", i); if (fcntl(i, F_GETFD) >= 0) hi = i; }
    for (int f = 0; f >= 0 && f < hi;) f = open("/dev/null", O_RDONLY);   // no free number below
    struct rlimit r; getrlimit(RLIMIT_NOFILE, &r); r.rlim_cur = (rlim_t)hi + 3; setrlimit(RLIMIT_NOFILE, &r);
    int spare = open("/dev/null", O_RDONLY); (void)spare;   // one is left for the file itself
    int64_t e = transact(GIVE, 1, 1, NULL);
    printf("lose: %s\n", e == BR_TRANSACTION_COMPLETE ? "queued" : "NOT QUEUED");
    _exit(e != BR_TRANSACTION_COMPLETE);
}

static void late(int s) { (void)s; static const char m[] = "FAIL no answer: the server waits for descriptors that never come\n"; (void)!write(1, m, sizeof m - 1); _exit(1); }
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

// The lists in the arena, read under its lock: what a kill damaged without anybody noticing yet.
static int lists(int idle) {
    char l[256]; void *at = NULL; FILE *f = fopen("/proc/self/maps", "r"); if (!f) return 1;
    while (!at && fgets(l, sizeof l, f)) { unsigned long lo, hi; if (strstr(l, "rh-binder-arena") && sscanf(l, "%lx-%lx", &lo, &hi) == 2 && hi - lo >= sizeof(struct rh_arena)) at = (void *)lo; }
    fclose(f); struct rh_arena *a = at; if (!a || a->magic != RH_MAGIC) { printf("lists: no arena\n"); return 1; }
    static uint8_t named[RH_MAXP][RH_MAXALLOC], next[RH_MAXP][RH_MAXALLOC]; static uint32_t refs[RH_MAXN]; int shared = 0, lost = 0, left = 0, still = 0, low = 0, calls = 0, awake = 0;
    // A thread that has a call in hand is awake for a while: 250 ms when the descriptors of a killed sender are missing. A lost one stays so.
    for (int n = 0; idle && n < 100 && (!n || awake); n++) { usleep(10000); awake = 0; rh_lock(a);
        for (int i = 0; i < RH_MAXT; i++) { const struct rh_thread *t = &a->t[i]; awake += t->used && a->ctx_mgr >= 0 && t->proc == a->n[a->ctx_mgr].owner && (t->looper & 3) && !t->sleeping; }
        rh_unlock(a); }
    rh_lock(a);
    for (int k = 0; k < RH_MAXP + RH_MAXT + a->nnodes; k++) {
        int32_t w = k < RH_MAXP ? (a->p[k].used ? a->p[k].ph : -1) : k < RH_MAXP + RH_MAXT ? (a->t[k - RH_MAXP].used ? a->t[k - RH_MAXP].th : -1) : a->n[k - RH_MAXP - RH_MAXT].used ? a->n[k - RH_MAXP - RH_MAXT].ah : -1;
        for (int n = 0; w >= 0 && n < RH_MAXW + RH_MAXN; w = a->w[w].next, n++) {
            if ((a->w[w].type != W_TXN && a->w[w].type != W_REPLY) || !txn_work_live(a, &a->w[w])) continue;
            const struct rh_txn *x = &a->x[a->w[w].txn]; const struct rh_proc *p = &a->p[x->to_proc]; int here = 0; calls++;
            for (int j = 0; j < p->nalloc; j++) if (p->al[j].off == x->off) { here++; named[x->to_proc][j] = 1; if (k < RH_MAXP + RH_MAXT) next[x->to_proc][j] = 1; }
            lost += here != 1; } }
    for (int i = 0; i < RH_MAXP; i++) if (a->p[i].used && a->p[i].alive) { const struct rh_proc *p = &a->p[i];
        for (int j = 0; j < p->nalloc; j++) { shared += j + 1 < p->nalloc && p->al[j].off + p->al[j].size > p->al[j + 1].off; left += !p->al[j].delivered && !named[i][j]; }
        for (int j = 0; j < p->nrefs; j++) refs[p->refs[j].node]++; }
    for (int i = 0; i < a->nnodes; i++) if (a->n[i].used) { low += a->n[i].refs < refs[i]; int o = a->n[i].owner, j; if (!a->n[i].async_busy || o < 0 || !a->p[o].alive) continue;
        for (j = 0; j < a->p[o].nalloc; j++) if (a->p[o].al[j].async_node == i && (a->p[o].al[j].delivered || next[o][j])) break;
        still += j == a->p[o].nalloc; }
    rh_unlock(a); int bad = shared || lost || left || still || low || awake;
    printf("%s lists: %d calls wait; %d buffers share memory, %d calls without their one buffer, %d buffers without a call, %d queues stand still, %d counts too low, %d threads count as awake\n",
           bad ? "FAIL" : "PASS", calls, shared, lost, left, still, low, awake);
    return bad;
}
static int ask(int give, struct counts *c, int idle) {
    double t0 = ms(); int64_t e;
    while ((e = transact(give ? GIVE : STAT, give, 0, c)) == BR_FAILED_REPLY) usleep(5000);   // the server's buffer is full of a storm's calls
    int other = c->contents || foreign;
    printf("%s a call %s a descriptor is answered after %.0f ms; the server has seen %d files, %d missing, %d wrong numbers, %d calls with wrong contents\n",
           e == BR_REPLY && !c->wrong && !other ? "PASS" : "FAIL", give ? "with" : "without", ms() - t0, c->good, c->none, c->wrong, c->contents);
    return e != BR_REPLY || c->wrong ? 1 : (other ? 2 : 0) + (lists(idle) ? 4 : 0);
}

static int watched;
static void *watcher(void *v) { (void)v; for (struct counts c; transact(watched & 1 ? GIVE : STAT, watched & 1, 0, &c);) __atomic_add_fetch(&watched, 1, __ATOMIC_SEQ_CST); return NULL; }
static void watch_end(int s) { char b[128]; (void)s; int n = snprintf(b, sizeof b, "watch: %d calls, %d answers that belong to another call\n", watched, foreign); (void)!write(1, b, (size_t)n); _exit(foreign != 0); }

static int by_size(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static int how_long(int n) {
    double *t = calloc((size_t)n, sizeof *t); struct counts c;
    for (int give = 1; give >= 0; give--) {
        for (int i = 0; i < n; i++) { double t0 = ms(); if (transact(give ? GIVE : STAT, give, 0, &c) != BR_REPLY) return 1; t[i] = (ms() - t0) * 1000; }
        qsort(t, (size_t)n, sizeof *t, by_size);
        printf("time: %d calls %s a descriptor: median %.1f us, p95 %.1f us\n", n, give ? "with" : "without", t[n / 2], t[n * 95 / 100]); }
    for (int i = 0; i < n; i++) { double t0 = ms(); if (transact(STAT, 0, 1, NULL) != BR_TRANSACTION_COMPLETE) return 1; t[i] = (ms() - t0) * 1000;
        if (transact(STAT, 0, 0, &c) != BR_REPLY) return 1; }   // so that the server's queue is empty again
    qsort(t, (size_t)n, sizeof *t, by_size); printf("time: %d one-way calls: median %.1f us, p95 %.1f us\n", n, t[n / 2], t[n * 95 / 100]);
    return 0;
}

static int told, ringing;
static void *ringer(void *v) { (void)v; int64_t e; while ((e = transact(GIVE, 1, 0, NULL)) == BR_REPLY) __atomic_add_fetch(&ringing, 1, __ATOMIC_SEQ_CST);
    if (e == BR_DEAD_REPLY || e == BR_FAILED_REPLY) __atomic_add_fetch(&told, 1, __ATOMIC_SEQ_CST); return NULL; }
static void ring_end(int s) { char b[128]; (void)s; int n = snprintf(b, sizeof b, "ring: %d calls, %d of 8 threads were told that the server is gone\n", ringing, told); (void)!write(1, b, (size_t)n); _exit(told != 8); }

static int crew_n; static double *crew_t; static volatile int crew_run = 1, crew_bad, crew_tid[8];
static void nothing(int s) { (void)s; }
static void *member(void *v) {
    long k = (long)v; struct counts c; crew_tid[k] = gettid();
    for (int i = 0; i < crew_n; i++) { double t0 = ms(); int64_t e = transact(GIVE, 1, 0, &c); crew_t[k * crew_n + i] = (ms() - t0) * 1000;
        if (e != BR_REPLY) __atomic_add_fetch(&crew_bad, 1, __ATOMIC_SEQ_CST); }
    crew_tid[k] = 0; return NULL;
}
static void *asker(void *v) { (void)v; for (struct counts c;;) transact(GIVE, 1, 0, &c); return NULL; }
static double press_go, press_end; static int press_n[8]; static double press_long[8];
static void *presser(void *v) {
    long k = (long)v; crew_tid[k] = gettid();
    for (double t0; (t0 = ms()) < press_end;) {
        int64_t e = transact(GIVE, 1, 1, NULL); double d = ms() - t0; if (d > press_long[k]) press_long[k] = d;
        if (e == BR_TRANSACTION_COMPLETE) press_n[k]++;
        else if (e == BR_FAILED_REPLY) usleep(2000);   // the server's buffer is full
        else { __atomic_add_fetch(&crew_bad, 1, __ATOMIC_SEQ_CST); break; }
        while (press_n[k] == 1 && ms() < press_go) usleep(10000); }   // one call, then nothing: the broker is stopped while the server's queue is empty
    crew_tid[k] = 0; return NULL;
}
static void *drummer(void *v) { (void)v; while (crew_run) { for (int i = 0; i < 8; i++) if (crew_tid[i]) syscall(SYS_tgkill, getpid(), crew_tid[i], SIGUSR1); usleep(1000); } return NULL; }
static int press(int secs) {
    struct sigaction sa = { .sa_handler = nothing }; sigaction(SIGUSR1, &sa, NULL);   // no SA_RESTART
    pthread_t t[8], d; int n = 0, waited = 0; double longest = 0; press_end = ms() + secs * 1000.0; press_go = ms() + 1500;
    for (long i = 0; i < 8; i++) pthread_create(&t[i], NULL, presser, (void *)i);
    pthread_create(&d, NULL, drummer, NULL);
    for (int i = 0; i < 8; i++) { pthread_join(t[i], NULL); n += press_n[i]; waited += press_long[i] > 1500; if (press_long[i] > longest) longest = press_long[i]; }
    crew_run = 0; pthread_join(d, NULL);
    printf("press: sent %d calls, errors %d, longest wait %.0f ms, threads that waited more than 1.5 s: %d\n", n, crew_bad, longest, waited);
    return crew_bad != 0;
}
static int batch(void) {   // what no program does today: more calls in one write than the library keeps lists for
    static const binder_size_t off0 = 0; struct { struct binder_fd_object o; struct mark m; } o[6]; uint8_t rb[1024]; size_t got; int done = 0, f = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
    struct { uint32_t cmd; struct binder_transaction_data tr; } __attribute__((packed)) w[6]; memset(w, 0, sizeof w); memset(o, 0, sizeof o);
    for (int i = 0; i < 6; i++) { mark_fill(&o[i].m); w[i].cmd = BC_TRANSACTION; w[i].tr.code = GIVE | mark_code(o[i].m.nr); w[i].tr.flags = TF_ONE_WAY | TF_ACCEPT_FDS;
        w[i].tr.data_size = MARK_HEAD + o[i].m.len; w[i].tr.data.ptr.buffer = (uintptr_t)&o[i].m; if (i == 4) continue;
        o[i].o.hdr.type = BINDER_TYPE_FD; o[i].o.fd = (uint32_t)f; w[i].tr.data_size += sizeof o[i].o; w[i].tr.offsets_size = sizeof off0;
        w[i].tr.data.ptr.buffer = (uintptr_t)&o[i]; w[i].tr.data.ptr.offsets = (uintptr_t)&off0; }
    void *wp = w; size_t wn = sizeof w;
    while (done < 6 && !bwr(wp, wn, rb, sizeof rb, &got)) { wp = NULL; wn = 0;
        for (size_t p = 0; p + 4 <= got;) { uint32_t cmd; memcpy(&cmd, rb + p, 4); p += 4 + _IOC_SIZE(cmd); done += cmd == BR_TRANSACTION_COMPLETE; if (cmd == BR_FAILED_REPLY) return 1; } }
    printf("batch: %d of 6 calls of one write went out\n", done); return done != 6;
}
static int crew(int n) {
    struct sigaction sa = { .sa_handler = nothing }; sigaction(SIGUSR1, &sa, NULL);   // no SA_RESTART
    pthread_t t[8], d; crew_n = n; crew_t = calloc((size_t)n * 8, sizeof *crew_t); double t0 = ms();
    for (long i = 0; i < 8; i++) pthread_create(&t[i], NULL, member, (void *)i);
    pthread_create(&d, NULL, drummer, NULL);
    for (int i = 0; i < 8; i++) pthread_join(t[i], NULL);
    crew_run = 0; pthread_join(d, NULL); qsort(crew_t, (size_t)n * 8, sizeof *crew_t, by_size);
    printf("%s crew: %d calls with a descriptor from 8 threads in %.0f ms, %d without an answer: median %.1f us, p95 %.1f us, longest %.1f ms\n",
           crew_bad ? "FAIL" : "PASS", n * 8, ms() - t0, crew_bad, crew_t[n * 4], crew_t[n * 8 * 95 / 100], crew_t[n * 8 - 1] / 1000);
    return crew_bad != 0;
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    const char *m = argc > 1 ? argv[1] : ""; struct counts c = { 0 };
    fd = open("/dev/binder", O_RDWR | O_CLOEXEC);
    if (fd < 0 || mmap(NULL, 1 << 20, PROT_READ, MAP_PRIVATE, fd, 0) == MAP_FAILED) { perror("/dev/binder"); return 2; }
    signal(SIGALRM, late);
    if (!strcmp(m, "serve")) {
        if (ioctl(fd, BINDER_SET_CONTEXT_MGR, 0)) { perror("SET_CONTEXT_MGR"); return 2; }
        printf("serve: context manager pid %d\n", getpid());
        pthread_t t; for (int i = 0; i < 2; i++) pthread_create(&t, NULL, loop, NULL);
        loop(NULL);
    }
    if (!strcmp(m, "ask")) { alarm(argc > 2 ? (unsigned)atoi(argv[2]) : 10); return ask(1, &c, argc > 3); }
    if (!strcmp(m, "stat")) { alarm(10); int bad = ask(0, &c, 0); int want = argc > 2 ? atoi(argv[2]) : 0;
        printf("%s at least %d files\n", c.good >= want ? "PASS" : "FAIL", want); return bad || c.good < want; }
    if (!strcmp(m, "crowd")) { alarm(10); transact(BUSY, 0, 1, NULL); usleep(100000); for (int i = 0; i < 40; i++) transact(GIVE, 1, 1, NULL);
        int bad = ask(1, &c, 0); usleep(2000000); return bad; }
    if (!strcmp(m, "time")) return how_long(argc > 2 ? atoi(argv[2]) : 2000);
    if (!strcmp(m, "press")) { alarm(60); return press(argc > 2 ? atoi(argv[2]) : 5); }
    if (!strcmp(m, "batch")) { alarm(10); return batch(); }
    if (!strcmp(m, "crew")) { alarm(60); return crew(argc > 2 ? atoi(argv[2]) : 2000); }
    if (!strcmp(m, "watch")) { printf("%d\n", getpid()); signal(SIGTERM, watch_end); hold = 300; pthread_t t; pthread_create(&t, NULL, watcher, NULL); watcher(NULL); }
    if (!strncmp(m, "storm", 5)) hold = 300;
    if (!strcmp(m, "storm")) { printf("%d\n", getpid()); for (;;) transact(GIVE, 1, 1, NULL); }
    if (!strcmp(m, "storm2")) { printf("%d\n", getpid()); pthread_t t; for (int i = 0; i < 7; i++) pthread_create(&t, NULL, asker, NULL); asker(NULL); }
    if (!strcmp(m, "drip")) { printf("%d\n", getpid()); for (int i = 0;; i++) { transact(GIVE, 1, i & 1, NULL); usleep(200 + (useconds_t)(rand() % 300)); } }
    if (!strcmp(m, "ring")) { printf("%d\n", getpid()); signal(SIGALRM, ring_end); alarm(argc > 2 ? (unsigned)atoi(argv[2]) : 3); pthread_t t[8];
        for (int i = 0; i < 8; i++) pthread_create(&t[i], NULL, ringer, NULL); for (int i = 0; i < 8; i++) pthread_join(t[i], NULL); ring_end(0); }
    if (!strcmp(m, "leave")) { hold = 300; pthread_t t; for (int i = 0; i < 8; i++) pthread_create(&t, NULL, asker, NULL); usleep(argc > 2 ? (useconds_t)atoi(argv[2]) : 5000); return 0; }
    if (!strcmp(m, "lose")) { pthread_t t; pthread_create(&t, NULL, lose, NULL); pthread_join(t, NULL); }
    fprintf(stderr, "usage: rhfdlost_test serve | ask [SECONDS] | lose | crowd | storm | storm2 | drip | leave US | ring [S] | watch | crew [N] | press [S] | batch | time [N] | stat FILES\n");
    return 2;
}
