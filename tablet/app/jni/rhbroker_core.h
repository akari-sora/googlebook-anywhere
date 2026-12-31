// rhbroker_core.h: shared-memory userspace Binder core ("broker-less fast path").
// One arena (memfd) per binder domain (binder / hwbinder / vndbinder), mapped read-write by every guest process
// of that domain and by the broker. It holds all binder state (procs, threads, nodes, refs, work queues,
// transactions, death records) and every process's 1 MiB receive slice. A sending thread copies the transaction
// straight into the receiver's slice and wakes it with a futex (thread-pool / waiting threads) or the receiver's
// eventfd (Looper-polled processes). The broker only registers processes (identity bound by PID), computes the
// guest-policy matrix, relays file descriptors, and cleans up after process death.
#pragma once
#include <errno.h>
#include <linux/android/binder.h>
#include <linux/futex.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#define RH_MAXP 256
#define RH_MAXT 2048    /* desktop boot reaches >1200 live threads across Binder clients */
#define RH_MAXN 16384   /* boot worker: system_server publishes and holds far more objects than the benches */
#define RH_NODE_HASH (RH_MAXN * 2)
#define RH_MAXREF 4096  /* boot worker: servicemanager alone holds a ref per service (>512 at boot) */
#define RH_MAXW 8192
#define RH_MAXTX 4096
#define RH_MAXDEATH 4096
#define RH_MAXALLOC 1024
#define RH_MAXHOLD 65536
#define RH_SLICE (1024u * 1024u)
#define RH_HDR_SIZE (48u << 20)
#define RH_ARENA_SIZE ((uint64_t)RH_HDR_SIZE + (uint64_t)RH_MAXP * RH_SLICE)
#define RH_MAGIC 0x52484235u   // 5: rh_proc.hole (4: freeze state, 3: rh_txn.snice); a shim built against another layout refuses the arena

// A sender writes into the receiver's records, and it can be killed at any instruction. What it leaves may hold memory too long or a count too
// high, never the reverse: then a call would be read with another one's contents, or an object let go that somebody uses. No store moves across
// RH_STEP, so the broker finds one of the states that its repair knows. The test puts a stop here.
#ifndef RH_STEP
#define RH_STEP() __atomic_signal_fence(__ATOMIC_SEQ_CST)
#endif

enum { W_TC = 1, W_TXN, W_REPLY, W_FAILED, W_DEAD_REPLY, W_DEAD_BINDER, W_CLEAR_DONE, W_NODE, W_FROZEN };
enum { POL_CALL = 1, POL_TRANSFER = 2 };
enum { REF_WEAK = 1, REF_STRONG = 2, REF_LOCAL = 4 };
enum { NODE_UNQUEUED = -2, NODE_PROC_QUEUE = -1 };
enum { DEATH_ARMED = 1, DEATH_QUEUED, DEATH_DELIVERED, DEATH_ACKED, DEATH_CLEAR_QUEUED };

// Queued transaction work must carry the generation of its recycled transaction slot. A delayed work item that
// names only the slot can otherwise deliver the new occupant's Parcel as the reply to an older call.
struct rh_work {
    int32_t next, type, txn, node, death;
    uint64_t cookie;
    uint32_t txn_gen, death_gen;
};
struct rh_txn {
    int32_t used, next_free, from_thread, from_proc, to_proc, node, from_parent, stack_next;
    uint32_t code, flags; int32_t spid; uint32_t seuid;
    uint64_t off, dsz, osz, sctx_off; int32_t has_sctx, is_reply; uint32_t fd_token; int32_t nfds;
    int32_t wait_at; uint32_t wait_gen;   // received synchronous call: wait_at is the call its thread was waiting on (-2: none)
    int32_t snice;   // synchronous call with priority inheritance (ro.rh.binder_pi=1): 100 + the caller's nice, else 0
};
struct rh_thread {
    int32_t used, proc, tid, looper, th, tt, serving, waiting;
    uint32_t waiting_gen, futex;
    int32_t sleeping, polling;
};
// host: 0 = guest object; >0 = host-backed well-known service hs[host-1] (looked up by name in each process);
//       <0 = host handle -(host+1) that exists only in process hpid (an object returned by a host service)
struct rh_node {
    int32_t used, owner;
    uint64_t ptr, cookie;
    uint32_t flags;
    int32_t async_busy, ah, at, host, hpid;
    int32_t work_queue, hash_next;
    uint32_t refs, strong_refs, local_weak, local_strong;
    uint32_t held, pending;  // refs delivered to the owner and acquisitions awaiting *_DONE
};
struct rh_ref { uint32_t handle; int32_t node; uint32_t strong, weak, buffer_strong, buffer_weak; int32_t death; };
struct rh_hold { int32_t next, node; uint32_t kind; };
struct rh_alloc {
    uint64_t off, size, host_buf;  // host binder buffer to free with this copy, if present
    int32_t async_node, holds, delivered;
};
struct rh_proc {
    int32_t used, alive, gen, pid, vuid, can_cm; char ctx[96];
    int32_t frozen, sync_recv, async_recv;   // BINDER_FREEZE state (guest freezer, ro.rh.freezer=1)
    uint64_t slice_off, ubase, usize; int32_t ph, pt; uint32_t next_handle; int32_t nrefs;
    int32_t max_threads, requested, started, nalloc;
    int32_t hole, ref_hole;   // al_cut(), ref_cut()
    struct rh_ref refs[RH_MAXREF]; struct rh_alloc al[RH_MAXALLOC];   // al: by offset, no two overlap
};
struct rh_death {
    int32_t used, proc, node, state, clear_pending, work, queue;
    uint64_t cookie;
    uint32_t gen;
};
#define RH_MAXHS 32
struct rh_hostsvc { int32_t used, slot; char name[128]; };   // a host service the broker allowed `slot` to publish
struct rh_arena {
    uint32_t magic, lock; int32_t lock_pid, ctx_mgr, free_work, free_txn, free_hold, nnodes;
    uint32_t fd_token_seq, wait_gen_seq;
    uint8_t pol[RH_MAXP][RH_MAXP];
    struct rh_proc p[RH_MAXP]; struct rh_thread t[RH_MAXT]; struct rh_node n[RH_MAXN];
    int32_t node_hash[RH_NODE_HASH];
    // Each node owns a reserved queue entry, so drops and final acknowledgements can always queue work.
    struct rh_work w[RH_MAXW + RH_MAXN]; struct rh_txn x[RH_MAXTX]; struct rh_death d[RH_MAXDEATH];
    struct rh_hold holds[RH_MAXHOLD];
    uint32_t host_sm_check_code; struct rh_hostsvc hs[RH_MAXHS];
};
_Static_assert(sizeof(struct rh_arena) <= RH_HDR_SIZE, "arena header too large");

// ---------- lock (process-shared futex mutex with atomic single-word PID ownership) ----------
#define RH_LOCK_WAITERS  0x80000000u
#define RH_LOCK_PID_MASK 0x3fffffffu

static inline long rh_futex_to(uint32_t *a, int op, uint32_t v, const struct timespec *ts) { return syscall(__NR_futex, a, op, v, ts, NULL, 0); }
static inline long rh_futex(uint32_t *a, int op, uint32_t v) { return rh_futex_to(a, op, v, NULL); }
static inline uint32_t rh_lock_self_id(void) {
    uint32_t pid = (uint32_t)getpid() & RH_LOCK_PID_MASK;
    return pid ? pid : 1u;
}
static inline void rh_lock(struct rh_arena *a) {
    uint32_t me = rh_lock_self_id();
    for (int i = 0; i < 100; i++) {
        uint32_t c = 0;
        if (__atomic_compare_exchange_n(&a->lock, &c, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            __atomic_store_n(&a->lock_pid, (int32_t)me, __ATOMIC_RELAXED);
            return;
        }
    }
    int waited = 0;
    for (;;) {
        uint32_t c = __atomic_load_n(&a->lock, __ATOMIC_RELAXED);
        if (c == 0) {
            uint32_t want = waited ? (me | RH_LOCK_WAITERS) : me;
            if (__atomic_compare_exchange_n(&a->lock, &c, want, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
                __atomic_store_n(&a->lock_pid, (int32_t)me, __ATOMIC_RELAXED);
                return;
            }
            continue;
        }
        if (!(c & RH_LOCK_WAITERS)) {
            uint32_t marked = c | RH_LOCK_WAITERS;
            if (!__atomic_compare_exchange_n(&a->lock, &c, marked, 0, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
                continue;
            c = marked;
        }
        waited = 1;
        rh_futex(&a->lock, FUTEX_WAIT, c);
    }
}
static inline void rh_unlock(struct rh_arena *a) {
    __atomic_store_n(&a->lock_pid, 0, __ATOMIC_RELAXED);
    uint32_t old = __atomic_exchange_n(&a->lock, 0, __ATOMIC_RELEASE);
    if (old & RH_LOCK_WAITERS) rh_futex(&a->lock, FUTEX_WAKE, 1);
}
// Broker: atomically release a lock ONLY if currently held by dead_pid. Returns 1 iff released.
static inline int rh_lock_recover(struct rh_arena *a, int dead_pid) {
    if (dead_pid <= 0) return 0;
    uint32_t target = (uint32_t)dead_pid & RH_LOCK_PID_MASK;
    if (!target) return 0;
    for (;;) {
        uint32_t c = __atomic_load_n(&a->lock, __ATOMIC_ACQUIRE);
        if ((c & RH_LOCK_PID_MASK) != target) return 0;
        if (__atomic_compare_exchange_n(&a->lock, &c, 0, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            __atomic_store_n(&a->lock_pid, 0, __ATOMIC_RELAXED);
            rh_futex(&a->lock, FUTEX_WAKE, INT32_MAX);
            return 1;
        }
    }
}
// Broker: atomically transfer lock ownership from dead_pid to self (keeping RH_LOCK_WAITERS so waiters wake on rh_unlock).
static inline int rh_lock_steal_dead(struct rh_arena *a, int dead_pid) {
    if (dead_pid <= 0) return 0;
    uint32_t target = (uint32_t)dead_pid & RH_LOCK_PID_MASK;
    uint32_t me = rh_lock_self_id();
    if (!target) return 0;
    for (;;) {
        uint32_t c = __atomic_load_n(&a->lock, __ATOMIC_ACQUIRE);
        if ((c & RH_LOCK_PID_MASK) != target) return 0;
        if (__atomic_compare_exchange_n(&a->lock, &c, me | RH_LOCK_WAITERS, 0, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            __atomic_store_n(&a->lock_pid, (int32_t)me, __ATOMIC_RELAXED);
            return 1;
        }
    }
}

// ---------- a process's lists of buffers and references ----------
// hole: 1 + the index that is being written, 0: none. Without that entry the list is right at every moment, so after a kill the broker takes it
// out. A memmove that is cut off loses one entry and doubles another: memory in use is then given to the next call.
static inline void al_cut(struct rh_proc *p, int k) {
    p->hole = k + 1; RH_STEP();
    for (; k < p->nalloc - 1; k++) { p->al[k] = p->al[k + 1]; RH_STEP(); p->hole = k + 2; RH_STEP(); }
    p->nalloc--; RH_STEP(); p->hole = 0; RH_STEP();
}
static inline void al_add(struct rh_proc *p, int at, struct rh_alloc e) {
    int i = p->nalloc; p->hole = i + 1; RH_STEP(); p->nalloc = i + 1; RH_STEP();
    for (; i > at; i--) { p->al[i] = p->al[i - 1]; RH_STEP(); p->hole = i; RH_STEP(); }
    p->al[at] = e; RH_STEP(); p->hole = 0; RH_STEP();
}
// The last reference takes the place of the one that goes. ref_hole says which two, so that the same can be done again.
static inline void ref_move(struct rh_proc *p) {
    int i = (p->ref_hole - 1) % RH_MAXREF, last = (p->ref_hole - 1) / RH_MAXREF;
    p->refs[i] = p->refs[last]; RH_STEP(); p->nrefs = last; RH_STEP(); p->ref_hole = 0; RH_STEP();
}
static inline void ref_cut(struct rh_proc *p, int i) { p->ref_hole = (p->nrefs - 1) * RH_MAXREF + i + 1; RH_STEP(); ref_move(p); }
static inline void lists_mend(struct rh_proc *p) {
    if (p->hole && p->hole <= p->nalloc) al_cut(p, p->hole - 1);
    p->hole = 0;
    if (p->ref_hole) ref_move(p);
}

// Broker: called ONLY while holding exclusive arena lock after stealing from a dead process.
// Audits and rebuilds free_hold and free_txn in case a SIGKILL interrupted a mutation mid-update.
static inline void rh_arena_repair_freelists(struct rh_arena *a, int *repaired_holds, int *repaired_txns) {
    uint64_t live_hold_bm[(RH_MAXHOLD + 63) / 64];
    memset(live_hold_bm, 0, sizeof live_hold_bm);
    for (int pi = 0; pi < RH_MAXP; pi++) if (a->p[pi].used) lists_mend(&a->p[pi]);   // first: the rest walks them
    int live_holds = 0;
    int torn_chains = 0;
    for (int pi = 0; pi < RH_MAXP; pi++) {
        struct rh_proc *p = &a->p[pi];
        if (!p->used) continue;
        int nalloc = p->nalloc;
        if (nalloc < 0) nalloc = 0;
        if (nalloc > RH_MAXALLOC) nalloc = RH_MAXALLOC;
        for (int j = 0; j < nalloc; j++) {
            int32_t *link = &p->al[j].holds;
            int steps = 0;
            while (*link >= 0) {
                int32_t hi = *link;
                if (hi >= RH_MAXHOLD || steps++ >= RH_MAXHOLD) {
                    *link = -1;
                    torn_chains++;
                    break;
                }
                uint64_t bit = 1ULL << (hi & 63);
                if (live_hold_bm[hi >> 6] & bit) {
                    *link = -1;
                    torn_chains++;
                    break;
                }
                live_hold_bm[hi >> 6] |= bit;
                live_holds++;
                link = &a->holds[hi].next;
            }
        }
    }
    int prev_free_holds = 0;
    int free_broken = 0;
    uint64_t seen_bm[(RH_MAXHOLD + 63) / 64];
    memcpy(seen_bm, live_hold_bm, sizeof seen_bm);
    for (int32_t cur = a->free_hold; cur >= 0;) {
        if (cur >= RH_MAXHOLD || prev_free_holds >= RH_MAXHOLD) { free_broken = 1; break; }
        uint64_t bit = 1ULL << (cur & 63);
        if (seen_bm[cur >> 6] & bit) { free_broken = 1; break; }
        seen_bm[cur >> 6] |= bit;
        prev_free_holds++;
        cur = a->holds[cur].next;
    }
    int expected_free_holds = RH_MAXHOLD - live_holds;
    int missing_holds = expected_free_holds - prev_free_holds;
    if (free_broken || missing_holds != 0 || torn_chains != 0) {
        int32_t head = -1;
        for (int32_t i = RH_MAXHOLD - 1; i >= 0; i--) {
            if (live_hold_bm[i >> 6] & (1ULL << (i & 63))) continue;
            a->holds[i].next = head;
            head = i;
        }
        a->free_hold = head;
        if (repaired_holds) *repaired_holds = missing_holds != 0 ? missing_holds : (torn_chains + free_broken);
    } else if (repaired_holds) {
        *repaired_holds = 0;
    }

    int live_txns = 0;
    for (int i = 0; i < RH_MAXTX; i++) if (a->x[i].used) live_txns++;
    int prev_free_txns = 0, txn_broken = 0;
    uint64_t seen_tx[(RH_MAXTX + 63) / 64];
    memset(seen_tx, 0, sizeof seen_tx);
    for (int32_t cur = a->free_txn; cur >= 0;) {
        if (cur >= RH_MAXTX || a->x[cur].used || prev_free_txns >= RH_MAXTX) { txn_broken = 1; break; }
        uint64_t bit = 1ULL << (cur & 63);
        if (seen_tx[cur >> 6] & bit) { txn_broken = 1; break; }
        seen_tx[cur >> 6] |= bit;
        prev_free_txns++;
        cur = a->x[cur].next_free;
    }
    int expected_free_txns = RH_MAXTX - live_txns;
    int missing_txns = expected_free_txns - prev_free_txns;
    if (txn_broken || missing_txns != 0) {
        int32_t head = -1;
        for (int32_t i = RH_MAXTX - 1; i >= 0; i--) {
            if (a->x[i].used) continue;
            a->x[i].next_free = head;
            head = i;
        }
        a->free_txn = head;
        if (repaired_txns) *repaired_txns = missing_txns != 0 ? missing_txns : 1;
    } else if (repaired_txns) {
        *repaired_txns = 0;
    }
}

static inline int proc_generation_live(const struct rh_arena *a, int32_t pi, int32_t gen) {
    return pi >= 0 && pi < RH_MAXP && a->p[pi].used && a->p[pi].alive && a->p[pi].gen == gen;
}

// ---------- wake set: collected under the lock, performed after unlock ----------
#define RH_WAKE_TWORDS ((RH_MAXT + 63) / 64)
#define RH_WAKE_PWORDS ((RH_MAXP + 63) / 64)
struct rh_wake {
    int nt, np;
    uint64_t tmask[RH_WAKE_TWORDS];
    uint64_t pmask[RH_WAKE_PWORDS];
};
static inline void wake_add_t(struct rh_wake *wk, int32_t t) {
    if (t < 0 || t >= RH_MAXT) return;
    uint64_t bit = 1ULL << (t & 63);
    if (wk->tmask[t >> 6] & bit) return;
    wk->tmask[t >> 6] |= bit;
    wk->nt++;
}
static inline void wake_add_p(struct rh_wake *wk, int32_t p) {
    if (p < 0 || p >= RH_MAXP) return;
    uint64_t bit = 1ULL << (p & 63);
    if (wk->pmask[p >> 6] & bit) return;
    wk->pmask[p >> 6] |= bit;
    wk->np++;
}
static inline int32_t wake_pop_t(struct rh_wake *wk) {
    if (!wk->nt) return -1;
    for (int i = 0; i < RH_WAKE_TWORDS; i++) {
        uint64_t m = wk->tmask[i];
        if (!m) continue;
        int b = __builtin_ctzll(m);
        wk->tmask[i] = m & (m - 1);
        return (i << 6) + b;
    }
    return -1;
}
static inline int32_t wake_pop_p(struct rh_wake *wk) {
    if (!wk->np) return -1;
    for (int i = 0; i < RH_WAKE_PWORDS; i++) {
        uint64_t m = wk->pmask[i];
        if (!m) continue;
        int b = __builtin_ctzll(m);
        wk->pmask[i] = m & (m - 1);
        return (i << 6) + b;
    }
    return -1;
}

// ---------- free lists ----------
static inline void rh_arena_init(struct rh_arena *a) {
    memset(a, 0, sizeof *a); a->magic = RH_MAGIC; a->ctx_mgr = -1;
    for (int i = 0; i < RH_NODE_HASH; i++) a->node_hash[i] = -1;
    for (int i = 0; i < RH_MAXW; i++) a->w[i].next = i + 1 < RH_MAXW ? i + 1 : -1;
    a->free_work = 0;
    for (int i = 0; i < RH_MAXTX; i++) a->x[i].next_free = i + 1 < RH_MAXTX ? i + 1 : -1;
    a->free_txn = 0;
    for (int i = 0; i < RH_MAXHOLD; i++) a->holds[i].next = i + 1 < RH_MAXHOLD ? i + 1 : -1;
    a->free_hold = 0;
    for (int i = 0; i < RH_MAXP; i++) { a->p[i].slice_off = RH_HDR_SIZE + (uint64_t)i * RH_SLICE; a->p[i].ph = a->p[i].pt = -1; }
}
static inline int32_t work_new(struct rh_arena *a, int type) {
    int32_t i = a->free_work; if (i < 0) return -1; a->free_work = a->w[i].next; RH_STEP();
    memset(&a->w[i], 0, sizeof a->w[i]); a->w[i].type = type; a->w[i].txn = -1; a->w[i].node = -1;
    a->w[i].death = -1; a->w[i].next = -1; return i;
}
static inline void work_free(struct rh_arena *a, int32_t i) {
    if (i >= RH_MAXW) { a->n[i - RH_MAXW].work_queue = NODE_UNQUEUED; return; }
    a->w[i].next = a->free_work; RH_STEP(); a->free_work = i; RH_STEP();
}
static inline int32_t txn_new(struct rh_arena *a) {
    int32_t i = a->free_txn; if (i < 0) return -1; a->free_txn = a->x[i].next_free; RH_STEP();
    memset(&a->x[i], 0, sizeof a->x[i]); a->x[i].used = 1; a->x[i].from_thread = a->x[i].from_proc = a->x[i].node = -1;
    a->x[i].from_parent = a->x[i].stack_next = -1; a->x[i].wait_at = -2;
    if (!(a->x[i].wait_gen = ++a->wait_gen_seq)) a->x[i].wait_gen = ++a->wait_gen_seq;
    return i;
}
static inline void txn_free(struct rh_arena *a, int32_t i) { a->x[i].used = 0; a->x[i].next_free = a->free_txn; RH_STEP(); a->free_txn = i; RH_STEP(); }
static inline void work_set_txn(struct rh_arena *a, int32_t w, int32_t xi) {
    a->w[w].txn = xi;
    a->w[w].txn_gen = xi >= 0 ? a->x[xi].wait_gen : 0;
}
static inline int txn_work_live(const struct rh_arena *a, const struct rh_work *w) {
    return w->txn >= 0 && w->txn < RH_MAXTX && a->x[w->txn].used && a->x[w->txn].wait_gen == w->txn_gen;
}
static inline void q_push(struct rh_arena *a, int32_t *h, int32_t *t, int32_t w) { a->w[w].next = -1; RH_STEP(); if (*t >= 0) a->w[*t].next = w; else *h = w; RH_STEP(); *t = w; }
static inline int32_t q_pop(struct rh_arena *a, int32_t *h, int32_t *t) { int32_t w = *h; if (w >= 0) { *h = a->w[w].next; RH_STEP(); if (*h < 0) *t = -1; RH_STEP(); } return w; }
static inline void q_unpop(struct rh_arena *a, int32_t *h, int32_t *t, int32_t w) { a->w[w].next = *h; RH_STEP(); *h = w; RH_STEP(); if (*t < 0) *t = w; RH_STEP(); }
static inline void q_remove(struct rh_arena *a, int32_t *h, int32_t *t, int32_t w) {
    int32_t prev = -1;
    for (int32_t i = *h; i >= 0; i = a->w[i].next) {
        if (i != w) { prev = i; continue; }
        if (prev < 0) *h = a->w[i].next;
        else a->w[prev].next = a->w[i].next;
        RH_STEP(); if (*t == i) *t = prev;
        RH_STEP(); return;
    }
}

// ---------- buffers in a proc's slice ----------
static inline struct rh_alloc *balloc(struct rh_proc *p, uint64_t size) {
    if (size > p->usize) return NULL;
    size = (size + 7) & ~7ULL; if (!size) size = 8; uint64_t cur = 0; int at = 0;
    for (; at < p->nalloc; at++) { if (p->al[at].off - cur >= size) break; cur = p->al[at].off + p->al[at].size; }
    if (cur + size > p->usize || p->nalloc >= RH_MAXALLOC) return NULL;
    al_add(p, at, (struct rh_alloc){ .off = cur, .size = size, .async_node = -1, .holds = -1 });
    return &p->al[at];
}
static inline struct rh_alloc *bfind(struct rh_proc *p, uint64_t off) {
    for (int i = 0; i < p->nalloc; i++) if (p->al[i].off == off) return &p->al[i];
    return NULL;
}

// ---------- nodes / refs ----------
static inline uint32_t node_hash_key(int32_t owner, uint64_t ptr) {
    uint64_t x = ptr ^ ((uint64_t)(uint32_t)owner * 0x9e3779b97f4a7c15ULL);
    x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ULL;
    x ^= x >> 27; x *= 0x94d049bb133111ebULL;
    x ^= x >> 31;
    return (uint32_t)x & (RH_NODE_HASH - 1);
}

static inline int32_t node_find(struct rh_arena *a, int32_t owner, uint64_t ptr) {
    for (int32_t nd = a->node_hash[node_hash_key(owner, ptr)]; nd >= 0; nd = a->n[nd].hash_next)
        if (a->n[nd].used && a->n[nd].owner == owner && a->n[nd].ptr == ptr) return nd;
    return -1;
}

static inline void node_hash_insert(struct rh_arena *a, int32_t nd) {
    struct rh_node *n = &a->n[nd];
    uint32_t bucket = node_hash_key(n->owner, n->ptr);
    n->hash_next = a->node_hash[bucket]; RH_STEP();
    a->node_hash[bucket] = nd; RH_STEP();
}

static inline void node_hash_remove(struct rh_arena *a, int32_t nd) {
    struct rh_node *n = &a->n[nd];
    int32_t *link = &a->node_hash[node_hash_key(n->owner, n->ptr)];
    while (*link >= 0) {
        if (*link == nd) { *link = n->hash_next; RH_STEP(); n->hash_next = -1; return; }
        link = &a->n[*link].hash_next;
    }
    n->hash_next = -1;
}

static inline int32_t node_get(struct rh_arena *a, int32_t owner, uint64_t ptr, uint64_t cookie, uint32_t flags) {
    int32_t existing = node_find(a, owner, ptr);
    if (existing >= 0) {
        if (a->n[existing].cookie == cookie) return existing;
        return -1;
    }
    int32_t freei = -1, i;
    for (i = 0; i < a->nnodes; i++) if (!a->n[i].used) { freei = i; break; }
    if (freei < 0) {
        if (i >= RH_MAXN) return -1;
        freei = a->nnodes++;
    }
    a->n[freei] = (struct rh_node){ .used = 1, .owner = owner, .ptr = ptr, .cookie = cookie,
        .flags = flags, .ah = -1, .at = -1, .work_queue = NODE_UNQUEUED, .hash_next = -1 };
    node_hash_insert(a, freei);
    return freei;
}
static inline struct rh_ref *ref_find_node(struct rh_proc *p, int32_t node) {
    for (int i = 0; i < p->nrefs; i++) if (p->refs[i].node == node) return &p->refs[i];
    return NULL;
}
static inline struct rh_ref *ref_find_handle(struct rh_proc *p, uint32_t h) {
    for (int i = 0; i < p->nrefs; i++) if (p->refs[i].handle == h) return &p->refs[i];
    return NULL;
}
static inline int32_t node_for_handle(struct rh_arena *a, int32_t proc, uint32_t h, int strong) {
    if (!h) return a->ctx_mgr;
    struct rh_ref *r = ref_find_handle(&a->p[proc], h);
    return r && (!strong || r->strong) ? r->node : -1;
}

// Linux exposes this only to the context manager. servicemanager uses the strong count to decide whether a service
// still has clients; returning EINVAL made it retry and log continuously during boot.
static inline int node_info_for_ref(struct rh_arena *a, int32_t proc, struct binder_node_info_for_ref *info) {
    if (info->strong_count || info->weak_count || info->reserved1 || info->reserved2 || info->reserved3) return -EINVAL;
    if (a->ctx_mgr < 0 || a->n[a->ctx_mgr].owner != proc) return -EPERM;
    struct rh_ref *r = ref_find_handle(&a->p[proc], info->handle);
    if (!r || !r->strong) return -EINVAL;
    struct rh_node *n = &a->n[r->node];
    info->strong_count = n->local_strong + n->strong_refs;
    info->weak_count = n->local_weak;
    return 0;
}

// ---------- queueing + wakeups ----------
static inline int thread_takes_proc_work(struct rh_arena *a, int32_t ti) {
    struct rh_thread *t = &a->t[ti]; return t->waiting < 0 && t->serving < 0 && t->th < 0 && (t->looper & 3);
}
static inline void enqueue_thread(struct rh_arena *a, int32_t ti, int32_t w, struct rh_wake *wk) {
    struct rh_thread *t = &a->t[ti]; q_push(a, &t->th, &t->tt, w); t->futex++; RH_STEP();
    if (t->sleeping) wake_add_t(wk, ti); else if (t->polling) wake_add_p(wk, t->proc);   // a Looper thread waits on the eventfd
    // otherwise the thread is running and re-checks its queue under the lock before it sleeps (futex value changed)
}
static inline void enqueue_proc(struct rh_arena *a, int32_t pi, int32_t w, struct rh_wake *wk) {
    struct rh_proc *p = &a->p[pi]; q_push(a, &p->ph, &p->pt, w);
    for (int i = 0; i < RH_MAXT; i++) {
        struct rh_thread *t = &a->t[i];
        if (t->used && t->proc == pi && t->sleeping && thread_takes_proc_work(a, i)) { t->futex++; RH_STEP(); t->sleeping = 0; RH_STEP(); wake_add_t(wk, i); return; }
    }
    for (int i = 0; i < RH_MAXT; i++) if (a->t[i].used && a->t[i].proc == pi && a->t[i].polling) { wake_add_p(wk, pi); return; }   // Looper (eventfd)
}
static inline void queue_simple(struct rh_arena *a, int32_t ti, int type, uint64_t cookie, struct rh_wake *wk) {
    int32_t w = work_new(a, type); if (w < 0) return; a->w[w].cookie = cookie; enqueue_thread(a, ti, w, wk);
}

// Death notifications retain their record from registration through BR_DEAD_BINDER_DONE. This mirrors the kernel's
// DEAD_BINDER_AND_CLEAR ordering: unlinking a fired notification marks it for clearing but cannot queue CLEAR_DONE
// ahead of its obituary. Work carries a record generation so a recycled slot cannot acknowledge another link.
static inline int death_work_live(const struct rh_arena *a, int32_t wi) {
    if (wi < 0 || wi >= RH_MAXW) return 0;
    const struct rh_work *w = &a->w[wi];
    if (w->death < 0 || w->death >= RH_MAXDEATH) return 0;
    const struct rh_death *d = &a->d[w->death];
    return d->used && d->gen == w->death_gen && d->work == wi;
}

static inline void death_release(struct rh_arena *a, int32_t di) {
    if (di < 0 || di >= RH_MAXDEATH || !a->d[di].used) return;
    struct rh_death *d = &a->d[di];
    if (d->proc >= 0 && d->proc < RH_MAXP) {
        struct rh_ref *r = ref_find_node(&a->p[d->proc], d->node);
        if (r && r->death == di) r->death = -1;
    }
    uint32_t gen = d->gen;
    memset(d, 0, sizeof *d);
    d->gen = gen; d->work = -1; d->queue = NODE_UNQUEUED;
}

static inline void death_withdraw_work(struct rh_arena *a, int32_t di) {
    struct rh_death *d = &a->d[di];
    int32_t w = d->work;
    if (w < 0 || !death_work_live(a, w)) { d->work = -1; d->queue = NODE_UNQUEUED; return; }
    if (d->queue == NODE_PROC_QUEUE) q_remove(a, &a->p[d->proc].ph, &a->p[d->proc].pt, w);
    else if (d->queue >= 0 && d->queue < RH_MAXT && a->t[d->queue].used)
        q_remove(a, &a->t[d->queue].th, &a->t[d->queue].tt, w);
    d->work = -1; d->queue = NODE_UNQUEUED;
    work_free(a, w);
}

static inline int death_queue(struct rh_arena *a, int32_t di, int type, int32_t queue, struct rh_wake *wk) {
    struct rh_death *d = &a->d[di];
    if (!d->used || d->work >= 0) return -EINVAL;
    int32_t w = work_new(a, type);
    if (w < 0) return -ENOSPC;
    a->w[w].cookie = d->cookie; a->w[w].death = di; a->w[w].death_gen = d->gen;
    d->work = w; d->queue = queue;
    if (type == W_DEAD_BINDER) d->state = DEATH_QUEUED;
    else d->state = DEATH_CLEAR_QUEUED;
    if (queue >= 0) enqueue_thread(a, queue, w, wk);
    else enqueue_proc(a, d->proc, w, wk);
    return 0;
}

static inline int death_request(struct rh_arena *a, int32_t pi, uint32_t handle, uint64_t cookie,
                                struct rh_wake *wk) {
    struct rh_ref *r = ref_find_handle(&a->p[pi], handle);
    if (!r || r->death >= 0) return -EINVAL;
    int32_t di = -1;
    for (int i = 0; i < RH_MAXDEATH; i++) if (!a->d[i].used) { di = i; break; }
    if (di < 0) return -ENOSPC;
    uint32_t gen = a->d[di].gen + 1; if (!gen) gen++;
    a->d[di] = (struct rh_death){ .used = 1, .proc = pi, .node = r->node, .state = DEATH_ARMED,
        .work = -1, .queue = NODE_UNQUEUED, .cookie = cookie, .gen = gen };
    r->death = di;
    struct rh_node *n = &a->n[r->node];
    if (n->owner < 0 || !a->p[n->owner].alive) {
        int e = death_queue(a, di, W_DEAD_BINDER, NODE_PROC_QUEUE, wk);
        if (e) { death_release(a, di); return e; }
    }
    return 0;
}

static inline int death_clear(struct rh_arena *a, int32_t pi, uint32_t handle, uint64_t cookie,
                              int32_t ti, struct rh_wake *wk) {
    struct rh_ref *r = ref_find_handle(&a->p[pi], handle);
    if (!r || r->death < 0 || r->death >= RH_MAXDEATH) return -EINVAL;
    struct rh_death *d = &a->d[r->death];
    if (!d->used || d->proc != pi || d->node != r->node || d->cookie != cookie) return -EINVAL;
    d->clear_pending = 1;
    if (d->state == DEATH_QUEUED || d->state == DEATH_DELIVERED || d->state == DEATH_CLEAR_QUEUED) return 0;
    if (d->state != DEATH_ARMED && d->state != DEATH_ACKED) return -EINVAL;
    return death_queue(a, r->death, W_CLEAR_DONE, ti, wk);
}

static inline int death_ack(struct rh_arena *a, int32_t pi, uint64_t cookie, int32_t ti,
                            struct rh_wake *wk) {
    for (int i = 0; i < RH_MAXDEATH; i++) {
        struct rh_death *d = &a->d[i];
        if (!d->used || d->proc != pi || d->cookie != cookie || d->state != DEATH_DELIVERED) continue;
        if (d->clear_pending) return death_queue(a, i, W_CLEAR_DONE, ti, wk);
        d->state = DEATH_ACKED;
        return 0;
    }
    return -EINVAL;
}

static inline int death_mark_delivered(struct rh_arena *a, int32_t wi) {
    if (!death_work_live(a, wi)) return -EINVAL;
    struct rh_work *w = &a->w[wi]; struct rh_death *d = &a->d[w->death];
    d->work = -1; d->queue = NODE_UNQUEUED;
    if (w->type == W_DEAD_BINDER) d->state = DEATH_DELIVERED;
    else if (w->type == W_CLEAR_DONE) death_release(a, w->death);
    else return -EINVAL;
    return 0;
}

// The kernel ends binder_thread_read immediately after BR_DEAD_BINDER because an obituary callback may transact.
// Returning another death in the same read buffer lets that callback run recursively inside its own transaction.
static inline int work_stops_read(int type) { return type == W_DEAD_BINDER; }

// ---------- Binder reference lifecycle (under the arena lock) ----------
static inline uint32_t node_wanted(const struct rh_node *n) {
    uint32_t want = n->pending;
    if (n->strong_refs || n->local_strong) want |= REF_STRONG;
    if (n->refs || n->local_weak || (want & REF_STRONG)) want |= REF_WEAK;
    return want;
}

static inline void node_reap(struct rh_arena *a, int32_t nd) {
    struct rh_node *n = &a->n[nd];
    if (nd != a->ctx_mgr && !node_wanted(n) && !n->held &&
        n->work_queue == NODE_UNQUEUED && !n->async_busy && n->ah < 0) {
        node_hash_remove(a, nd);
        n->used = 0;
        while (a->nnodes && !a->n[a->nnodes - 1].used) a->nnodes--;
    }
}

static inline void node_withdraw_work(struct rh_arena *a, int32_t nd) {
    struct rh_node *n = &a->n[nd];
    if (n->work_queue == NODE_UNQUEUED) return;
    int32_t w = RH_MAXW + nd;
    if (n->work_queue == NODE_PROC_QUEUE) {
        if (n->owner >= 0 && n->owner < RH_MAXP) q_remove(a, &a->p[n->owner].ph, &a->p[n->owner].pt, w);
    } else if (n->work_queue >= 0 && n->work_queue < RH_MAXT && a->t[n->work_queue].used) {
        struct rh_thread *t = &a->t[n->work_queue];
        q_remove(a, &t->th, &t->tt, w);
    }
    work_free(a, w);
}

static inline void node_schedule(struct rh_arena *a, int32_t nd, int32_t exporter, struct rh_wake *wk) {
    struct rh_node *n = &a->n[nd];
    uint32_t want = node_wanted(n);
    // Host-backed proxies returned by the host kernel have no owner-side BBinder in the guest.
    if (nd == a->ctx_mgr || n->host < 0 || n->owner < 0 || !a->p[n->owner].alive) {
        node_withdraw_work(a, nd);
        node_reap(a, nd);
        return;
    }
    if (want == n->held) {
        node_withdraw_work(a, nd);
        node_reap(a, nd);
        return;
    }
    int32_t w = RH_MAXW + nd;
    int32_t target = NODE_PROC_QUEUE;
    if (exporter >= 0 && exporter < RH_MAXT && a->t[exporter].used &&
        a->t[exporter].proc == n->owner && (want & ~n->held)) target = exporter;
    else if (n->work_queue >= 0 && n->work_queue < RH_MAXT &&
             a->t[n->work_queue].used && a->t[n->work_queue].proc == n->owner)
        target = n->work_queue;
    if (n->work_queue == target && (target == NODE_PROC_QUEUE || exporter < 0 || a->t[target].th == w)) return;
    node_withdraw_work(a, nd);
    if (target >= 0) {
        // The exporting Parcel still owns the object. Handle its acquires before this thread's completion.
        struct rh_thread *t = &a->t[target];
        n->work_queue = target;
        a->w[w] = (struct rh_work){ .type = W_NODE, .node = nd, .txn = -1 };
        q_unpop(a, &t->th, &t->tt, w);
        t->futex++;
        if (t->sleeping) wake_add_t(wk, target);
        else if (t->polling) wake_add_p(wk, t->proc);
    } else {
        n->work_queue = NODE_PROC_QUEUE;
        a->w[w] = (struct rh_work){ .type = W_NODE, .node = nd, .txn = -1 };
        enqueue_proc(a, n->owner, w, wk);
    }
}

// Commit an entire node transition to the return stream, or leave it queued for the next read.
static inline int node_write(struct rh_node *n, uint8_t *out, size_t cap) {
    uint32_t want = node_wanted(n), add = want & ~n->held, drop = n->held & ~want;
    uint32_t cmds[4];
    size_t count = 0;
    if (add & REF_WEAK) cmds[count++] = BR_INCREFS;
    if (add & REF_STRONG) cmds[count++] = BR_ACQUIRE;
    if (drop & REF_STRONG) cmds[count++] = BR_RELEASE;
    if (drop & REF_WEAK) cmds[count++] = BR_DECREFS;
    struct binder_ptr_cookie pc = { n->ptr, n->cookie };
    size_t stride = sizeof(uint32_t) + sizeof pc;
    if (count * stride > cap) return -ENOSPC;
    for (size_t i = 0; i < count; i++) {
        memcpy(out + i * stride, &cmds[i], sizeof cmds[i]);
        memcpy(out + i * stride + sizeof cmds[i], &pc, sizeof pc);
    }
    n->held = want;
    n->pending |= add;
    return (int)(count * stride);
}

static inline int node_ack(struct rh_arena *a, int32_t pi, struct binder_ptr_cookie pc,
                           uint32_t kind, struct rh_wake *wk) {
    int32_t nd = node_find(a, pi, pc.ptr);
    if (nd < 0 || a->n[nd].cookie != pc.cookie || !(a->n[nd].pending & kind)) return -EINVAL;
    a->n[nd].pending &= ~kind;
    node_schedule(a, nd, -1, wk);
    return 0;
}

static inline struct rh_ref *ref_take(struct rh_arena *a, int32_t pi, int32_t nd, uint32_t kind, int buffer) {
    struct rh_proc *p = &a->p[pi];
    struct rh_node *n = &a->n[nd];
    struct rh_ref *r = ref_find_node(p, nd);
    if (!r) {
        if (p->nrefs >= RH_MAXREF || (nd != a->ctx_mgr && !p->next_handle)) return NULL;
        if (nd == a->ctx_mgr && ref_find_handle(p, 0)) return NULL;
        n->refs++; RH_STEP();
        r = &p->refs[p->nrefs];
        *r = (struct rh_ref){ .node = nd, .handle = nd == a->ctx_mgr ? 0 : p->next_handle++, .death = -1 }; RH_STEP();
        p->nrefs++; RH_STEP();
    }
    uint32_t *count = kind == REF_STRONG ? &r->strong : &r->weak;
    if (*count == UINT32_MAX) return NULL;
    if (*count == 0 && kind == REF_STRONG) n->strong_refs++;
    RH_STEP(); (*count)++; RH_STEP();
    if (buffer) {
        if (kind == REF_STRONG) r->buffer_strong++;
        else r->buffer_weak++;
    }
    return r;
}

static inline void death_ref_removed(struct rh_arena *a, int32_t pi, struct rh_ref *r, struct rh_wake *wk) {
    int32_t di = r->death;
    if (di < 0 || di >= RH_MAXDEATH || !a->d[di].used) { r->death = -1; return; }
    struct rh_death *d = &a->d[di];
    if (d->proc != pi || d->node != r->node) { r->death = -1; return; }
    if (!a->p[pi].alive) { death_withdraw_work(a, di); death_release(a, di); return; }
    if (d->state == DEATH_ARMED) { death_release(a, di); return; }
    if (d->state == DEATH_QUEUED) { death_withdraw_work(a, di); death_release(a, di); return; }
    r->death = -1;
    d->clear_pending = 1;
    if (d->state == DEATH_ACKED) (void)death_queue(a, di, W_CLEAR_DONE, NODE_PROC_QUEUE, wk);
}

static inline void ref_remove(struct rh_arena *a, int32_t pi, struct rh_ref *r, struct rh_wake *wk) {
    struct rh_proc *p = &a->p[pi];
    struct rh_node *n = &a->n[r->node];
    death_ref_removed(a, pi, r, wk);
    int strong = r->strong != 0;
    ref_cut(p, (int)(r - p->refs));
    if (strong) n->strong_refs--;
    RH_STEP(); n->refs--;
}

static inline int ref_drop(struct rh_arena *a, int32_t pi, struct rh_ref *r, uint32_t kind, int buffer, struct rh_wake *wk) {
    int32_t nd = r->node;
    uint32_t *count = kind == REF_STRONG ? &r->strong : &r->weak;
    uint32_t *buffers = kind == REF_STRONG ? &r->buffer_strong : &r->buffer_weak;
    if (buffer) {
        if (!*buffers) return -EINVAL;
        (*buffers)--;
    } else if (*count == *buffers) return -EINVAL;
    --*count; RH_STEP();
    if (*count == 0 && kind == REF_STRONG) a->n[nd].strong_refs--;
    RH_STEP();
    if (!r->strong && !r->weak) ref_remove(a, pi, r, wk);
    node_schedule(a, nd, -1, wk);
    return 0;
}

static inline void context_manager_set(struct rh_arena *a, int32_t nd, struct rh_wake *wk) {
    if (a->ctx_mgr == nd) return;
    a->ctx_mgr = nd;
    for (int32_t pi = 0; pi < RH_MAXP; pi++) {
        struct rh_proc *p = &a->p[pi];
        if (!p->used) continue;
        struct rh_ref *r = ref_find_handle(p, 0);
        if (!r || r->node == nd) continue;
        int32_t old = r->node;
        ref_remove(a, pi, r, wk);
        node_schedule(a, old, -1, wk);
    }
}

static inline int ref_command(struct rh_arena *a, int32_t pi, uint32_t handle, uint32_t cmd, struct rh_wake *wk) {
    struct rh_ref *r = ref_find_handle(&a->p[pi], handle);
    if (handle == 0 && r && r->node != a->ctx_mgr) {
        int32_t old = r->node;
        ref_remove(a, pi, r, wk);
        node_schedule(a, old, -1, wk);
        r = NULL;
    }
    uint32_t kind = (cmd == BC_ACQUIRE || cmd == BC_RELEASE) ? REF_STRONG : REF_WEAK;
    if (cmd == BC_RELEASE || cmd == BC_DECREFS)
        return r ? ref_drop(a, pi, r, kind, 0, wk) : -EINVAL;
    int32_t nd = r ? r->node : handle == 0 ? a->ctx_mgr : -1;
    if (nd < 0 || (nd == a->ctx_mgr && a->n[nd].owner == pi)) return -EINVAL;
    // An explicit acquire can extend an existing strong lifetime. The initial strong hold comes from a Parcel.
    if (kind == REF_STRONG && nd != a->ctx_mgr && !a->n[nd].strong_refs) return -EINVAL;
    if (!ref_take(a, pi, nd, kind, 0)) return -ENOSPC;
    node_schedule(a, nd, -1, wk);
    return 0;
}

// Receive-buffer holds are recorded separately from the copied Parcel so rollback and free use the same metadata.
static inline int buffer_hold(struct rh_arena *a, int32_t pi, struct rh_alloc *buf,
                              int32_t nd, uint32_t kind, uint32_t *handle) {
    int32_t i = a->free_hold;
    if (i < 0) return -ENOSPC;
    if (kind & REF_LOCAL) {
        if (kind & REF_STRONG) a->n[nd].local_strong++;
        else a->n[nd].local_weak++;
    } else {
        struct rh_ref *r = ref_take(a, pi, nd, kind, 1);
        if (!r) return -ENOSPC;
        *handle = r->handle;
    }
    a->free_hold = a->holds[i].next; RH_STEP();
    a->holds[i] = (struct rh_hold){ .next = buf->holds, .node = nd, .kind = kind }; RH_STEP();
    buf->holds = i; RH_STEP();
    return 0;
}

static inline void buffer_publish_refs(struct rh_arena *a, const struct rh_alloc *buf, int32_t exporter, struct rh_wake *wk) {
    for (int32_t i = buf->holds; i >= 0; i = a->holds[i].next)
        node_schedule(a, a->holds[i].node, exporter, wk);
}

static inline int buffer_free(struct rh_arena *a, int32_t pi, uint64_t off, int user,
                              struct rh_wake *wk, uint64_t *host_buf) {
    struct rh_proc *p = &a->p[pi];
    struct rh_alloc *at = bfind(p, off);
    if (!at || (user && !at->delivered)) return -EINVAL;
    struct rh_alloc buf = *at;
    al_cut(p, (int)(at - p->al));
    if (host_buf) *host_buf = buf.host_buf;
    if (buf.async_node >= 0) {
        struct rh_node *n = &a->n[buf.async_node];
        int32_t next = p->alive ? q_pop(a, &n->ah, &n->at) : -1;
        if (next >= 0) enqueue_proc(a, pi, next, wk);
        else n->async_busy = 0;
    }
    for (int32_t i = buf.holds; i >= 0;) {
        struct rh_hold h = a->holds[i];
        if (h.kind & REF_LOCAL) {
            struct rh_node *n = &a->n[h.node];
            if (h.kind & REF_STRONG) n->local_strong--;
            else n->local_weak--;
            node_schedule(a, h.node, -1, wk);
        } else {
            struct rh_ref *r = ref_find_node(p, h.node);
            if (r) ref_drop(a, pi, r, h.kind, 1, wk);
        }
        a->holds[i].next = a->free_hold;
        a->free_hold = i;
        i = h.next;
    }
    return 0;
}

// Broker, after rh_arena_repair_freelists and under the same lock: the buffers of calls the dead process had begun and never queued go back,
// and a queue of one-way calls whose turn it was moves on. Without that the receiver takes no one-way call any more, its buffer fills up, and
// then it takes no call at all. Returns how many of both.
static inline void q_mend(struct rh_arena *a, int32_t h, int32_t *t, uint64_t (*named)[RH_MAXALLOC / 64]) {
    int32_t last = -1; int n = 0;
    for (int32_t w = h; w >= 0 && n++ < RH_MAXW + RH_MAXN; w = a->w[w].next) {
        last = w;
        if ((a->w[w].type != W_TXN && a->w[w].type != W_REPLY) || !txn_work_live(a, &a->w[w])) continue;
        const struct rh_txn *x = &a->x[a->w[w].txn]; struct rh_alloc *b = bfind(&a->p[x->to_proc], x->off);
        if (b) { int j = (int)(b - a->p[x->to_proc].al); named[x->to_proc][j >> 6] |= 1ULL << (j & 63); }
    }
    *t = last;
}
static inline int rh_arena_repair_calls(struct rh_arena *a, struct rh_wake *wk) {
    uint64_t next[RH_MAXP][RH_MAXALLOC / 64], later[RH_MAXP][RH_MAXALLOC / 64]; int n = 0;   // queued for a thread; waiting behind another one
    memset(next, 0, sizeof next); memset(later, 0, sizeof later);
    for (int i = 0; i < RH_MAXP; i++) if (a->p[i].used) q_mend(a, a->p[i].ph, &a->p[i].pt, next);
    for (int i = 0; i < RH_MAXT; i++) if (a->t[i].used) q_mend(a, a->t[i].th, &a->t[i].tt, next);
    for (int i = 0; i < a->nnodes; i++) if (a->n[i].used) q_mend(a, a->n[i].ah, &a->n[i].at, later);
#define RH_BIT(m) (m[pi][j >> 6] >> (j & 63) & 1)
    for (int i = 0; i < a->nnodes; i++) {
        struct rh_node *nd = &a->n[i]; int32_t pi = nd->owner; int j;
        if (!nd->used || !nd->async_busy || pi < 0 || !a->p[pi].alive) continue;
        const struct rh_proc *p = &a->p[pi];
        for (j = 0; j < p->nalloc; j++) if (p->al[j].async_node == i && (p->al[j].delivered || RH_BIT(next))) break;
        if (j < p->nalloc) continue;   // the one whose turn it is
        int32_t w = q_pop(a, &nd->ah, &nd->at); n++;
        if (w >= 0) enqueue_proc(a, pi, w, wk); else nd->async_busy = 0;
    }
    for (int pi = 0; pi < RH_MAXP; pi++) {
        struct rh_proc *p = &a->p[pi]; if (!p->used || !p->alive) continue;
        for (int j = p->nalloc - 1; j >= 0; j--) if (!p->al[j].delivered && !RH_BIT(next) && !RH_BIT(later)) {
            p->al[j].async_node = -1; n++; buffer_free(a, pi, p->al[j].off, 0, wk, NULL); }
    }
#undef RH_BIT
    return n;
}

static inline int reply_work_discard(struct rh_arena *a, int32_t pi, const struct rh_work *w,
                                     struct rh_wake *wk) {
    if (w->type != W_REPLY || !txn_work_live(a, w)) return -EINVAL;
    int32_t xi = w->txn;
    int e = buffer_free(a, pi, a->x[xi].off, 0, wk, NULL);
    txn_free(a, xi);
    return e;
}

static inline int proc_has_idle_looper(struct rh_arena *a, int32_t pi, int32_t except) {
    for (int i = 0; i < RH_MAXT; i++) if (i != except && a->t[i].used && a->t[i].proc == pi && a->t[i].sleeping && thread_takes_proc_work(a, i)) return 1;
    return 0;
}
// Answers to a synchronous call carry a generation as well as the recycled transaction slot. The parent wait lives
// in work.node. Matching both fields prevents a delayed answer for an old occupant of a slot from completing a newer
// call (the slot-reuse ABA that otherwise strands Binder threads).
static inline uint64_t rh_waitcookie(struct rh_arena *a, int32_t xi) {
    return (uint32_t)xi | ((uint64_t)a->x[xi].wait_gen << 32);
}
static inline void answer_to(struct rh_arena *a, int32_t ti, int32_t xi, int type, struct rh_wake *wk) {
    if (ti < 0 || !a->t[ti].used || !a->p[a->t[ti].proc].alive) return;
    if (xi >= 0 && (a->t[ti].waiting != xi || a->t[ti].waiting_gen != a->x[xi].wait_gen)) return;
    int32_t w = work_new(a, type); if (w < 0) return;
    if (xi >= 0) { a->w[w].node = a->x[xi].from_parent; a->w[w].cookie = rh_waitcookie(a, xi); }
    enqueue_thread(a, ti, w, wk);
}
static inline void dead_reply_to(struct rh_arena *a, int32_t ti, int32_t xi, struct rh_wake *wk) { answer_to(a, ti, xi, W_DEAD_REPLY, wk); }

static inline void rh_thread_dead(struct rh_arena *a, int32_t ti, struct rh_wake *wk) {
    struct rh_thread *t = &a->t[ti];
    struct rh_proc *p = &a->p[t->proc];
    int32_t pi = t->proc, w;
    if ((t->looper & 2) && p->started > 0) p->started--;
    t->looper = 0;
    while ((w = q_pop(a, &t->th, &t->tt)) >= 0) {
        struct rh_work wo = a->w[w];
        int death_live = (wo.type == W_DEAD_BINDER || wo.type == W_CLEAR_DONE) && death_work_live(a, w);
        int32_t di = death_live ? wo.death : -1;
        if (death_live) { a->d[di].work = -1; a->d[di].queue = NODE_UNQUEUED; }
        work_free(a, w);
        if (death_live) {
            if (!p->alive) death_release(a, di);
            else {
                a->d[di].state = wo.type == W_DEAD_BINDER ? DEATH_ARMED : DEATH_ACKED;
                (void)death_queue(a, di, wo.type, NODE_PROC_QUEUE, wk);
            }
        } else if (wo.type == W_NODE) node_schedule(a, wo.node, -1, wk);
        else if ((wo.type == W_TXN || wo.type == W_REPLY) && txn_work_live(a, &wo)) {
            struct rh_txn *x = &a->x[wo.txn];
            if (wo.type == W_TXN && !(x->flags & TF_ONE_WAY)) dead_reply_to(a, x->from_thread, wo.txn, wk);
            if (p->alive) buffer_free(a, pi, x->off, 0, wk, NULL);
            txn_free(a, wo.txn);
        }
    }
    for (int32_t s = t->serving; s >= 0;) {
        int32_t next = a->x[s].stack_next;
        dead_reply_to(a, a->x[s].from_thread, s, wk);
        txn_free(a, s);
        s = next;
    }
    memset(t, 0, sizeof *t);
    t->th = t->tt = t->serving = t->waiting = -1;
}

typedef int (*rh_thread_alive_fn)(int32_t pid, int32_t tid, void *opaque);

// A userspace Binder client does not always issue BINDER_THREAD_EXIT before a short-lived Linux thread exits.
// Reclaim a recycled current TID first; under arena pressure, the caller may also supply a Linux liveness probe and
// reclaim one dead slot globally. One-at-a-time cleanup keeps the bounded wake set sufficient for dead replies.
static inline int32_t rh_reclaim_thread_slot(struct rh_arena *a, int32_t current_proc, int32_t current_tid,
                                             rh_thread_alive_fn alive, void *opaque, struct rh_wake *wk) {
    if (current_proc >= 0 && current_tid > 0) {
        for (int32_t i = 0; i < RH_MAXT; i++) {
            struct rh_thread *t = &a->t[i];
            if (!t->used || t->proc != current_proc || t->tid != current_tid) continue;
            rh_thread_dead(a, i, wk);
            return i;
        }
    }
    if (!alive) return -1;
    for (int32_t i = 0; i < RH_MAXT; i++) {
        struct rh_thread *t = &a->t[i];
        if (!t->used) continue;
        if (t->proc < 0 || t->proc >= RH_MAXP || !a->p[t->proc].used) {
            memset(t, 0, sizeof *t);
            t->th = t->tt = t->serving = t->waiting = -1;
            return i;
        }
        struct rh_proc *p = &a->p[t->proc];
        if (p->alive && alive(p->pid, t->tid, opaque)) continue;
        rh_thread_dead(a, i, wk);
        return i;
    }
    return -1;
}

// Process death (called by the broker when the process's main connection closes).
static inline void rh_proc_dead(struct rh_arena *a, int32_t pi, struct rh_wake *wk) {
    struct rh_proc *p = &a->p[pi]; if (!p->used) return;
    p->alive = 0; int32_t w;
    for (int i = 0; i < RH_MAXHS; i++) if (a->hs[i].used && a->hs[i].slot == pi) a->hs[i].used = 0;
    while ((w = q_pop(a, &p->ph, &p->pt)) >= 0) {       // undelivered incoming work
        struct rh_work *wo = &a->w[w];
        if ((wo->type == W_DEAD_BINDER || wo->type == W_CLEAR_DONE) && death_work_live(a, w)) {
            int32_t di = wo->death; a->d[di].work = -1; a->d[di].queue = NODE_UNQUEUED; death_release(a, di);
        }
        if (wo->type == W_TXN && txn_work_live(a, wo)) { struct rh_txn *x = &a->x[wo->txn];
            if (!(x->flags & TF_ONE_WAY)) dead_reply_to(a, x->from_thread, wo->txn, wk);
            txn_free(a, wo->txn); }
        work_free(a, w);
    }
    for (int i = 0; i < RH_MAXT; i++) {
        struct rh_thread *t = &a->t[i]; if (!t->used || t->proc != pi) continue;
        rh_thread_dead(a, i, wk);
    }
    for (int i = 0; i < RH_MAXTX; i++) {   // calls it was just taking or answering: they are in no queue, and nobody else would tell the caller
        struct rh_txn *x = &a->x[i]; if (!x->used || x->to_proc != pi) continue;
        if (!x->is_reply && !(x->flags & TF_ONE_WAY)) dead_reply_to(a, x->from_thread, i, wk);
        txn_free(a, i);
    }
    for (int i = 0; i < RH_MAXDEATH; i++) {
        struct rh_death *d = &a->d[i]; if (!d->used) continue;
        if (d->proc == pi) { death_withdraw_work(a, i); death_release(a, i); continue; }
        if (a->n[d->node].owner == pi && d->state == DEATH_ARMED && a->p[d->proc].alive)
            (void)death_queue(a, i, W_DEAD_BINDER, NODE_PROC_QUEUE, wk);
    }
    if (a->ctx_mgr >= 0 && a->n[a->ctx_mgr].owner == pi) a->ctx_mgr = -1;
    for (int i = 0; i < a->nnodes; i++) if (a->n[i].used && a->n[i].owner == pi) {
        int32_t ww; while ((ww = q_pop(a, &a->n[i].ah, &a->n[i].at)) >= 0) { if (txn_work_live(a, &a->w[ww])) txn_free(a, a->w[ww].txn); work_free(a, ww); }
        node_hash_remove(a, i);
        a->n[i].owner = -2; a->n[i].held = a->n[i].pending = 0;
        a->n[i].async_busy = 0;
        node_reap(a, i);
    }
    while (p->nalloc) buffer_free(a, pi, p->al[p->nalloc - 1].off, 0, wk, NULL);
    while (p->nrefs) {
        struct rh_ref *r = &p->refs[p->nrefs - 1];
        int32_t nd = r->node;
        ref_remove(a, pi, r, wk);
        node_schedule(a, nd, -1, wk);
    }
    p->used = 0; p->gen++; p->nrefs = 0; p->nalloc = 0; p->ph = p->pt = -1; p->ubase = 0; p->usize = 0;
    p->max_threads = p->requested = p->started = 0;
    // The wake-ups it still owed: a sender wakes after it has let the lock go, so a kill in between leaves a thread asleep that counts as awake.
    // Which ones is not known any more. A thread that is woken for nothing looks at its queue and sleeps again. The value changes too: one that
    // has let the lock go but is not asleep yet would miss the wake-up.
    for (int i = 0; i < RH_MAXT; i++) {
        struct rh_thread *t = &a->t[i]; if (!t->used || !a->p[t->proc].alive) continue;
        int work = t->th >= 0 || a->p[t->proc].ph >= 0;
        if (!t->sleeping || work) { t->futex++; wake_add_t(wk, i); }
        if (t->polling && work) wake_add_p(wk, t->proc);
    }
}
