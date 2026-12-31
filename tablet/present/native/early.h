#pragma once
// Early present: pure bookkeeping for showing a guest app's buffer on its host layer before the guest
// SurfaceFlinger latches it. No Android dependencies, so early_test.cpp runs it on any host.
//
// Producer side: the guest's Turnip (QueueSignalReleaseImageANDROID) sends Op::EarlyBuffer with the dma-buf identity
// (st_dev, st_ino) of the swapchain image and its acquire fence. The presenter maps the identity to the host layer and
// buffer slot it learned from earlier guest commits (Op::LayerBuffer), and sets that buffer on the host layer at once.
// The guest SurfaceFlinger commits the same buffer about one guest deadline later; reconcileCommit() decides whether
// that commit's buffer is stale (already shown, or older than a buffer already shown) so it applies geometry only.
#include <cstdint>
#include <deque>

namespace rhearly {

// debug.rh.early_present (guest property, read by Turnip; carried in Message::slot of every Op::EarlyBuffer)
enum Mode : uint32_t { kOff = 0, kTrace = 1, kEarly = 2, kEarlyPaced = 3 };

struct Entry {
    uint32_t slot;   // host buffer slot of the layer (guest SurfaceFlinger's HWC slot)
    bool applied;    // set on the host layer early (false: announced, but the presenter declined)
};

// A guest commit sets `slot` on a layer whose early FIFO is `q` (oldest first). Pops every entry up to and including
// the first entry for `slot`. Returns true when the commit's buffer must NOT be set: it was already set early, or a
// newer buffer (a later entry) was. A slot that is not in the FIFO was never announced: normal path (returns false,
// FIFO unchanged).
inline bool reconcileCommit(std::deque<Entry>& q, uint32_t slot) {
    size_t i = 0;
    while (i < q.size() && q[i].slot != slot) ++i;
    if (i == q.size()) return false;
    bool skip = false;
    for (size_t j = i; j < q.size(); ++j) skip |= q[j].applied;
    q.erase(q.begin(), q.begin() + long(i) + 1);
    return skip;
}

// The whole commit-path decision for one buffer layer of a guest commit (presenter commitLayersRequest).
//   changed   : the commit carries another buffer than the previous commit of this layer
//   dirtyProto: the HAL marks new buffers (kLayerDirtyProto); shownValid: the host layer holds a buffer
// Returns true when setBuffer must be skipped. When the commit does set its buffer, any 'applied' flag left in the
// FIFO is cleared: those early frames were overwritten on the host, so their own guest commits must set them again
// (heals a lost EarlyBuffer record instead of leaving the host on an older frame).
inline bool skipCommitBuffer(std::deque<Entry>& q, uint32_t slot, bool changed, bool dirtyProto, bool newBuffer,
                             bool shownValid) {
    if (changed && !q.empty() && reconcileCommit(q, slot)) return true;
    if (dirtyProto && !newBuffer && !changed && shownValid) return true;   // same buffer as the last commit: host has it or newer
    for (auto& e : q) e.applied = false;
    return false;
}

// Bounded FIFO: an announced frame the guest SurfaceFlinger never commits (hidden layer, dropped frame) must not grow
// it without bound. Dropping the oldest entry only loses the ability to recognise that one stale commit.
inline void push(std::deque<Entry>& q, Entry e, size_t cap = 16) {
    q.push_back(e);
    while (q.size() > cap) q.pop_front();
}

// Pacing guard (kEarlyPaced). Host model from the s6/s7 fences: the host SurfaceFlinger latches at the hardware vsync
// phase and presents one period later. `vsyncNs` is any recent hardware vsync (a host present-fence signal time),
// `periodNs` the period. A buffer arriving at `nowNs` is aimed at the first latch at least `marginNs` away, and never
// at a present time earlier than one period after the previous early frame of the same layer (one frame per vsync, no
// overtaking). If that would put it more than two periods past its earliest latch, it shares the previous frame's
// target instead: the host shows the newer buffer and drops the older one (a drop beats a growing latency, and the
// order never reverses). Returns the target present time; the caller sets desiredPresentTime = target - period/2, which the
// host SurfaceFlinger holds until the frame whose expected present time is the target.
struct Pace {
    int64_t lastTargetNs = 0;
};
inline int64_t nextAtOrAfter(int64_t t, int64_t vsyncNs, int64_t periodNs) {
    if (t <= vsyncNs) return vsyncNs - ((vsyncNs - t) / periodNs) * periodNs;
    int64_t k = (t - vsyncNs + periodNs - 1) / periodNs;
    return vsyncNs + k * periodNs;
}
inline int64_t pacedTarget(Pace& p, int64_t nowNs, int64_t vsyncNs, int64_t periodNs, int64_t marginNs) {
    int64_t latch = nextAtOrAfter(nowNs + marginNs, vsyncNs, periodNs);
    int64_t target = latch + periodNs;
    if (p.lastTargetNs && target < p.lastTargetNs + periodNs) target = p.lastTargetNs + periodNs;
    if (target > latch + 2 * periodNs) target = p.lastTargetNs;
    p.lastTargetNs = target;
    return target;
}

}  // namespace rhearly
