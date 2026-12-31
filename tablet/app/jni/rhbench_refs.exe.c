// Run librhbench_refs.so on Android. The state machine runs in a private arena.
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include "rhbroker_core.h"

static struct rh_arena arena;
static struct rh_arena *a = &arena;
static struct rh_wake wakes;
enum { OWNER = 0, CLIENT = 1, RELAY = 2 };

static void setup(void) {
    rh_arena_init(a);
    memset(&wakes, 0, sizeof wakes);
    for (int i = OWNER; i <= RELAY; i++) {
        a->p[i].alive = a->p[i].used = 1;
        a->p[i].usize = RH_SLICE;
        a->p[i].next_handle = 1;
        a->t[i] = (struct rh_thread){ .used = 1, .proc = i, .looper = 1,
            .th = -1, .tt = -1, .serving = -1, .waiting = -1 };
    }
}

static void event(int32_t nd, int thread, uint32_t first, uint32_t second) {
    struct rh_node *n = &a->n[nd];
    assert(n->work_queue == thread);
    int32_t w = thread == NODE_PROC_QUEUE ?
        q_pop(a, &a->p[OWNER].ph, &a->p[OWNER].pt) :
        q_pop(a, &a->t[thread].th, &a->t[thread].tt);
    assert(w == RH_MAXW + nd);
    struct binder_ptr_cookie pc;
    size_t stride = sizeof(uint32_t) + sizeof pc;
    uint8_t out[2 * (sizeof(uint32_t) + sizeof pc)];
    uint32_t held = n->held, pending = n->pending;
    assert(node_write(n, out, stride - 1) == -ENOSPC);
    assert(n->held == held && n->pending == pending);
    int len = node_write(n, out, sizeof out);
    assert(len == (int)(stride * (second ? 2 : 1)));
    uint32_t cmd;
    memcpy(&cmd, out, sizeof cmd);
    memcpy(&pc, out + sizeof cmd, sizeof pc);
    assert(cmd == first && pc.ptr == n->ptr && pc.cookie == n->cookie);
    if (second) {
        memcpy(&cmd, out + stride, sizeof cmd);
        assert(cmd == second);
    }
    work_free(a, w);
    node_reap(a, nd);
}

static void ack(int32_t nd, uint32_t kind) {
    struct rh_node *n = &a->n[nd];
    struct binder_ptr_cookie pc = { n->ptr, n->cookie };
    assert(node_ack(a, OWNER, pc, kind, &wakes) == 0);
}

static uint32_t export(int32_t nd, int receiver, uint32_t kind, int exporter, uint64_t *off) {
    struct rh_alloc *buf = balloc(&a->p[receiver], 96);
    uint32_t handle = 0;
    assert(buf && buffer_hold(a, receiver, buf, nd, kind, &handle) == 0);
    buffer_publish_refs(a, buf, exporter, &wakes);
    *off = buf->off;
    buf->delivered = 1;
    return handle;
}

static void free_buffer(int pi, uint64_t off) {
    assert(buffer_free(a, pi, off, 1, &wakes, NULL) == 0);
}

static void command(int pi, uint32_t handle, uint32_t cmd) {
    assert(ref_command(a, pi, handle, cmd, &wakes) == 0);
}

static void strong_and_weak_refs(void) {
    setup();
    uint64_t weak_off, strong_off, relay_off, local_off;
    int32_t nd = node_get(a, OWNER, 16, 32, 0);
    uint32_t h = export(nd, CLIENT, REF_WEAK, OWNER, &weak_off);
    assert(h && node_for_handle(a, CLIENT, h, 1) < 0);
    event(nd, OWNER, BR_INCREFS, 0);
    ack(nd, REF_WEAK);
    command(CLIENT, h, BC_INCREFS);
    free_buffer(CLIENT, weak_off);
    assert(a->n[nd].refs == 1 && !a->n[nd].strong_refs);

    assert(export(nd, CLIENT, REF_STRONG, OWNER, &strong_off) == h);
    event(nd, OWNER, BR_ACQUIRE, 0);
    ack(nd, REF_STRONG);
    command(CLIENT, h, BC_ACQUIRE);
    free_buffer(CLIENT, strong_off);
    assert(node_for_handle(a, CLIENT, h, 1) == nd);
    uint32_t forwarded = export(nd, RELAY, REF_STRONG, CLIENT, &relay_off);
    command(RELAY, forwarded, BC_ACQUIRE);
    free_buffer(RELAY, relay_off);
    export(nd, OWNER, REF_STRONG | REF_LOCAL, CLIENT, &local_off);
    assert(a->n[nd].strong_refs == 2 && a->n[nd].local_strong == 1);
    command(CLIENT, h, BC_RELEASE);
    command(RELAY, forwarded, BC_RELEASE);
    assert(a->p[OWNER].ph < 0);
    free_buffer(OWNER, local_off);
    event(nd, NODE_PROC_QUEUE, BR_RELEASE, 0);
    command(CLIENT, h, BC_DECREFS);
    event(nd, NODE_PROC_QUEUE, BR_DECREFS, 0);
    assert(!a->n[nd].used && node_for_handle(a, CLIENT, h, 0) < 0);
}

static void pending_acks_and_rollback(void) {
    setup();
    uint64_t off;
    int32_t nd = node_get(a, OWNER, 24, 40, 0);
    export(nd, CLIENT, REF_STRONG, OWNER, &off);
    event(nd, OWNER, BR_INCREFS, BR_ACQUIRE);
    free_buffer(CLIENT, off);
    assert(a->p[OWNER].ph < 0);
    ack(nd, REF_WEAK);
    assert(a->p[OWNER].ph < 0);
    a->free_work = -1;
    ack(nd, REF_STRONG);
    event(nd, NODE_PROC_QUEUE, BR_RELEASE, BR_DECREFS);
    assert(!a->n[nd].used);

    nd = node_get(a, OWNER, 24, 48, 0);
    struct rh_alloc *buf = balloc(&a->p[CLIENT], 96);
    uint32_t handle = 0;
    assert(buf && buffer_hold(a, CLIENT, buf, nd, REF_STRONG, &handle) == 0);
    assert(buffer_free(a, CLIENT, buf->off, 1, &wakes, NULL) == -EINVAL);
    assert(buffer_free(a, CLIENT, buf->off, 0, &wakes, NULL) == 0);
    assert(!a->n[nd].used && !a->p[CLIENT].nrefs && a->t[OWNER].th < 0);
}

static void process_death_and_context_manager(void) {
    setup();
    a->ctx_mgr = node_get(a, OWNER, 16, 32, 0);
    command(CLIENT, 0, BC_INCREFS);
    command(CLIENT, 0, BC_ACQUIRE);
    command(CLIENT, 0, BC_RELEASE);
    command(CLIENT, 0, BC_DECREFS);
    assert(node_for_handle(a, CLIENT, 0, 1) == a->ctx_mgr && a->p[OWNER].ph < 0);

    uint64_t off;
    int32_t nd = node_get(a, OWNER, 40, 56, 0);
    export(nd, CLIENT, REF_STRONG, OWNER, &off);
    event(nd, OWNER, BR_INCREFS, BR_ACQUIRE);
    ack(nd, REF_WEAK);
    ack(nd, REF_STRONG);
    rh_proc_dead(a, CLIENT, &wakes);
    event(nd, NODE_PROC_QUEUE, BR_RELEASE, BR_DECREFS);
    assert(!a->p[CLIENT].nrefs && !a->p[CLIENT].nalloc && !a->n[nd].used);

    nd = node_get(a, OWNER, 40, 56, 0);
    uint32_t h = export(nd, RELAY, REF_STRONG, OWNER, &off);
    event(nd, OWNER, BR_INCREFS, BR_ACQUIRE);
    ack(nd, REF_WEAK);
    ack(nd, REF_STRONG);
    command(RELAY, h, BC_ACQUIRE);
    free_buffer(RELAY, off);
    assert(death_request(a, RELAY, h, 42, &wakes) == 0);
    rh_proc_dead(a, OWNER, &wakes);
    int32_t w = q_pop(a, &a->p[RELAY].ph, &a->p[RELAY].pt);
    assert(w >= 0 && a->w[w].type == W_DEAD_BINDER && a->w[w].cookie == 42);
    assert(death_mark_delivered(a, w) == 0);
    work_free(a, w);
    assert(a->ctx_mgr == -1 && a->n[nd].used && a->n[nd].owner < 0);
    command(RELAY, h, BC_RELEASE);
    assert(!a->n[nd].used && a->p[RELAY].ph < 0);
}

static void reentrant_work_boundaries(void) {
    setup();
    assert(work_stops_read(W_DEAD_BINDER));
    assert(!work_stops_read(W_CLEAR_DONE));
    assert(!work_stops_read(W_NODE));
    assert(thread_takes_proc_work(a, OWNER));
    a->t[OWNER].serving = 0;
    assert(!thread_takes_proc_work(a, OWNER));
    a->t[OWNER].serving = -1;
    assert(thread_takes_proc_work(a, OWNER));
}

static void wait_cookie_survives_slot_reuse(void) {
    setup();
    int32_t first = txn_new(a);
    assert(first >= 0);
    uint64_t stale = rh_waitcookie(a, first);
    txn_free(a, first);

    int32_t reused = txn_new(a);
    assert(reused == first);
    assert(rh_waitcookie(a, reused) != stale);
}

static void answer_work_preserves_parent_wait(void) {
    setup();
    int32_t outer = txn_new(a);
    int32_t inner = txn_new(a);
    assert(outer >= 0 && inner >= 0);
    a->x[inner].from_parent = outer;
    a->t[CLIENT].waiting = inner;
    a->t[CLIENT].waiting_gen = a->x[inner].wait_gen;
    answer_to(a, CLIENT, inner, W_DEAD_REPLY, &wakes);
    int32_t work = q_pop(a, &a->t[CLIENT].th, &a->t[CLIENT].tt);
    assert(work >= 0);
    assert(a->w[work].node == outer);
    assert(a->w[work].cookie == rh_waitcookie(a, inner));
}

static void transaction_work_rejects_recycled_slot(void) {
    setup();
    int32_t first = txn_new(a);
    int32_t work = work_new(a, W_REPLY);
    assert(first >= 0 && work >= 0);
    a->w[work].txn = first;
    a->w[work].txn_gen = a->x[first].wait_gen;
    assert(txn_work_live(a, &a->w[work]));
    txn_free(a, first);

    int32_t reused = txn_new(a);
    assert(reused == first);
    assert(!txn_work_live(a, &a->w[work]));
}

static int only_tid_22_is_alive(int32_t pid, int32_t tid, void *opaque) {
    (void)pid;
    (void)opaque;
    return tid == 22;
}

static void stale_thread_slots_are_reclaimed(void) {
    setup();
    a->p[OWNER].pid = 100;
    a->p[CLIENT].pid = 200;
    a->p[RELAY].pid = 300;
    a->t[OWNER].tid = 11;
    a->t[CLIENT].tid = 22;
    a->t[RELAY].tid = 33;

    assert(rh_reclaim_thread_slot(a, OWNER, 11, NULL, NULL, &wakes) == OWNER);
    assert(!a->t[OWNER].used);
    assert(a->t[CLIENT].used && a->t[RELAY].used);

    assert(rh_reclaim_thread_slot(a, -1, -1, only_tid_22_is_alive, NULL, &wakes) == RELAY);
    assert(a->t[CLIENT].used && !a->t[RELAY].used);
    assert(rh_reclaim_thread_slot(a, -1, -1, only_tid_22_is_alive, NULL, &wakes) == -1);
}

static void context_manager_can_query_node_counts(void) {
    setup();
    a->ctx_mgr = node_get(a, OWNER, 16, 32, 0);
    uint64_t off;
    int32_t service = node_get(a, CLIENT, 64, 80, 0);
    uint32_t handle = export(service, OWNER, REF_STRONG, CLIENT, &off);
    struct binder_node_info_for_ref info = { .handle = handle };
    assert(node_info_for_ref(a, OWNER, &info) == 0);
    assert(info.strong_count == 1 && info.weak_count == 0);

    info = (struct binder_node_info_for_ref){ .handle = handle, .reserved1 = 1 };
    assert(node_info_for_ref(a, OWNER, &info) == -EINVAL);
    info = (struct binder_node_info_for_ref){ .handle = handle };
    assert(node_info_for_ref(a, RELAY, &info) == -EPERM);
}

static void dead_binder_state_survives_delivery(void) {
    setup();
    int32_t nd = node_get(a, OWNER, 96, 112, 0);
    struct rh_ref *r = nd >= 0 ? ref_take(a, CLIENT, nd, REF_WEAK, 0) : NULL;
    assert(r && death_request(a, CLIENT, r->handle, 0x1234, &wakes) == 0);

    rh_proc_dead(a, OWNER, &wakes);

    int32_t di = r->death;
    assert(di >= 0 && a->d[di].used && a->d[di].state == DEATH_QUEUED);
    assert(death_clear(a, CLIENT, r->handle, 0x1234, CLIENT, &wakes) == 0);
    assert(a->d[di].clear_pending && a->t[CLIENT].th < 0);
    int32_t work = q_pop(a, &a->p[CLIENT].ph, &a->p[CLIENT].pt);
    assert(work >= 0 && a->w[work].type == W_DEAD_BINDER && a->w[work].cookie == 0x1234);
    assert(death_mark_delivered(a, work) == 0);
    work_free(a, work);
    assert(a->d[di].state == DEATH_DELIVERED && a->t[CLIENT].th < 0);

    assert(death_ack(a, CLIENT, 0x1234, CLIENT, &wakes) == 0);
    work = q_pop(a, &a->t[CLIENT].th, &a->t[CLIENT].tt);
    assert(work >= 0 && a->w[work].type == W_CLEAR_DONE && a->w[work].cookie == 0x1234);
    assert(death_mark_delivered(a, work) == 0);
    work_free(a, work);
    assert(!a->d[di].used);
}

static void ref_removal_withdraws_queued_death(void) {
    setup();
    int32_t nd = node_get(a, OWNER, 224, 240, 0);
    struct rh_ref *r = nd >= 0 ? ref_take(a, CLIENT, nd, REF_WEAK, 0) : NULL;
    assert(r && death_request(a, CLIENT, r->handle, 0x5678, &wakes) == 0);
    int32_t di = r->death;
    rh_proc_dead(a, OWNER, &wakes);
    assert(a->p[CLIENT].ph >= 0 && a->d[di].state == DEATH_QUEUED);

    command(CLIENT, r->handle, BC_DECREFS);

    assert(a->p[CLIENT].ph < 0);
    assert(!a->d[di].used);
}

static void context_manager_change_replaces_handle_zero(void) {
    setup();
    int32_t old = node_get(a, OWNER, 120, 136, 0);
    int32_t replacement = node_get(a, RELAY, 152, 168, 0);
    assert(old >= 0 && replacement >= 0);

    a->ctx_mgr = old;
    command(CLIENT, 0, BC_INCREFS);
    assert(ref_find_handle(&a->p[CLIENT], 0)->node == old);

    context_manager_set(a, replacement, &wakes);
    command(CLIENT, 0, BC_INCREFS);
    assert(ref_find_handle(&a->p[CLIENT], 0)->node == replacement);
}

static void cancelled_exporter_node_work_is_withdrawn(void) {
    setup();
    uint64_t off;
    int32_t nd = node_get(a, OWNER, 176, 192, 0);
    assert(nd >= 0);
    export(nd, CLIENT, REF_STRONG, OWNER, &off);
    assert(a->n[nd].work_queue == OWNER && a->t[OWNER].th == RH_MAXW + nd);

    free_buffer(CLIENT, off);

    assert(a->t[OWNER].th < 0);
    assert(!a->n[nd].used);
}

static void node_work_requeues_after_exporter_thread_exit(void) {
    setup();
    uint64_t off;
    int32_t nd = node_get(a, OWNER, 200, 216, 0);
    assert(nd >= 0);
    export(nd, CLIENT, REF_STRONG, OWNER, &off);
    assert(a->n[nd].work_queue == OWNER);

    rh_thread_dead(a, OWNER, &wakes);

    assert(a->n[nd].work_queue == NODE_PROC_QUEUE);
    assert(a->p[OWNER].ph == RH_MAXW + nd);
}

static void node_work_can_move_to_another_exporter(void) {
    setup();
    int other = 3;
    a->t[other] = (struct rh_thread){ .used = 1, .proc = OWNER, .looper = 1,
        .th = -1, .tt = -1, .serving = -1, .waiting = -1 };
    uint64_t off;
    int32_t nd = node_get(a, OWNER, 248, 264, 0);
    assert(nd >= 0);
    export(nd, CLIENT, REF_STRONG, OWNER, &off);
    assert(a->n[nd].work_queue == OWNER);

    node_schedule(a, nd, other, &wakes);

    assert(a->t[OWNER].th < 0);
    assert(a->n[nd].work_queue == other && a->t[other].th == RH_MAXW + nd);
    rh_thread_dead(a, other, &wakes);
    assert(a->n[nd].work_queue == NODE_PROC_QUEUE && a->p[OWNER].ph == RH_MAXW + nd);
}

static void stale_reply_releases_buffer_refs(void) {
    setup();
    int32_t nd = node_get(a, OWNER, 272, 288, 0);
    struct rh_alloc *buf = balloc(&a->p[CLIENT], 96);
    uint32_t handle = 0;
    assert(nd >= 0 && buf && buffer_hold(a, CLIENT, buf, nd, REF_STRONG, &handle) == 0);
    int32_t xi = txn_new(a), work = work_new(a, W_REPLY);
    assert(xi >= 0 && work >= 0);
    a->x[xi].to_proc = CLIENT; a->x[xi].off = buf->off;
    work_set_txn(a, work, xi);

    assert(reply_work_discard(a, CLIENT, &a->w[work], &wakes) == 0);

    assert(!a->x[xi].used && !a->p[CLIENT].nalloc && !a->p[CLIENT].nrefs);
    assert(!a->n[nd].used);
    work_free(a, work);
}

static void node_hash_tracks_reap_and_reuse(void) {
    setup();
    uint64_t first_ptr = 296, collision_ptr = first_ptr + 1;
    while (node_hash_key(OWNER, collision_ptr) != node_hash_key(OWNER, first_ptr)) collision_ptr++;
    int32_t first = node_get(a, OWNER, first_ptr, 312, 0);
    int32_t collision = node_get(a, OWNER, collision_ptr, 313, 0);
    assert(first >= 0 && collision >= 0 && node_find(a, OWNER, first_ptr) == first);
    assert(node_find(a, OWNER, collision_ptr) == collision);
    node_reap(a, first);
    assert(node_find(a, OWNER, first_ptr) < 0 && node_find(a, OWNER, collision_ptr) == collision);
    node_reap(a, collision);
    assert(node_find(a, OWNER, collision_ptr) < 0);
    int32_t reused = node_get(a, OWNER, 328, 344, 0);
    assert(reused == first && node_find(a, OWNER, 328) == reused);
}

static void process_generation_rejects_reused_owner(void) {
    setup();
    int32_t gen = a->p[OWNER].gen;
    assert(proc_generation_live(a, OWNER, gen));
    a->p[OWNER].gen++;
    assert(!proc_generation_live(a, OWNER, gen));
    assert(proc_generation_live(a, OWNER, a->p[OWNER].gen));
    a->p[OWNER].alive = 0;
    assert(!proc_generation_live(a, OWNER, a->p[OWNER].gen));
}

static void remote_acquire_does_not_steal_exporter_node_work(void) {
    setup();
    uint64_t off;
    int32_t nd = node_get(a, OWNER, 360, 376, 0);
    assert(nd >= 0);
    uint32_t h = export(nd, CLIENT, REF_STRONG, OWNER, &off);
    assert(a->n[nd].work_queue == OWNER && a->t[OWNER].th == RH_MAXW + nd);

    // Concurrent client BC_ACQUIRE / BC_INCREFS / buffer release before the exporter drains its
    // own thread queue must keep W_NODE on OWNER's thread rather than moving it to the proc queue.
    command(CLIENT, h, BC_ACQUIRE);
    command(CLIENT, h, BC_INCREFS);
    free_buffer(CLIENT, off);
    assert(a->n[nd].work_queue == OWNER && a->t[OWNER].th == RH_MAXW + nd);
    assert(a->p[OWNER].ph < 0);

    event(nd, OWNER, BR_INCREFS, BR_ACQUIRE);
    ack(nd, REF_WEAK);
    ack(nd, REF_STRONG);
    command(CLIENT, h, BC_RELEASE);
    command(CLIENT, h, BC_DECREFS);
    event(nd, NODE_PROC_QUEUE, BR_RELEASE, BR_DECREFS);
    assert(!a->n[nd].used);
}

static void proc_dead_wakes_all_clients_above_sixteen(void) {
    setup();
    int32_t nd = node_get(a, OWNER, 400, 416, 0);
    assert(nd >= 0);
    // Spawn 24 client processes (slots 3..26) each holding a ref + sleeping binder thread.
    const int nclients = 24;
    for (int i = 0; i < nclients; i++) {
        int32_t pi = 3 + i;
        int32_t ti = 3 + i;
        a->p[pi].alive = a->p[pi].used = 1;
        a->p[pi].usize = RH_SLICE;
        a->p[pi].next_handle = 1;
        a->t[ti] = (struct rh_thread){ .used = 1, .proc = pi, .looper = 2, .sleeping = 1,
            .th = -1, .tt = -1, .serving = -1, .waiting = -1 };
        uint64_t off;
        uint32_t h = export(nd, pi, REF_STRONG, OWNER, &off);
        command(pi, h, BC_ACQUIRE);
        free_buffer(pi, off);
        assert(death_request(a, pi, h, 0x1000ULL + (uint64_t)i, &wakes) == 0);
    }
    memset(&wakes, 0, sizeof wakes);
    rh_proc_dead(a, OWNER, &wakes);
    int woken = 0, total = wakes.nt;
    for (int32_t ti; (ti = wake_pop_t(&wakes)) >= 0;) {   // beside the clients only threads that count as awake: a wake-up may have died with the process
        assert(a->t[ti].sleeping == 0 && a->t[ti].futex != 0);
        if (ti >= 3 && ti < 3 + nclients) woken++; else total--;
    }
    assert(woken == nclients);
    assert(total == nclients);
}

int main(void) {
    strong_and_weak_refs();
    pending_acks_and_rollback();
    process_death_and_context_manager();
    reentrant_work_boundaries();
    answer_work_preserves_parent_wait();
    wait_cookie_survives_slot_reuse();
    transaction_work_rejects_recycled_slot();
    stale_thread_slots_are_reclaimed();
    context_manager_can_query_node_counts();
    dead_binder_state_survives_delivery();
    ref_removal_withdraws_queued_death();
    context_manager_change_replaces_handle_zero();
    cancelled_exporter_node_work_is_withdrawn();
    node_work_requeues_after_exporter_thread_exit();
    node_work_can_move_to_another_exporter();
    stale_reply_releases_buffer_refs();
    node_hash_tracks_reap_and_reuse();
    process_generation_rejects_reused_owner();
    remote_acquire_does_not_steal_exporter_node_work();
    proc_dead_wakes_all_clients_above_sixteen();
    puts("PASS: refs, relay, target pin, acknowledgements, rollback, context manager, node counts, process death/generation, death ordering and withdrawal, wait ABA, queued transaction ABA, stale thread reclaim and reply release, context manager replacement, node work cancellation/requeue/move/pin, node hash, >16 process-death wakeups");
    return 0;
}
