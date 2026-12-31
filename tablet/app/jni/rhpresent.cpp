// rhpresent: host end of the rehost presentation bridge inside the boot APK (dev.iml1s.googlebook.rehostboot).
// Wire format and roles from present/native/protocol.h; this end serves the guest's rh-graphics (guest/hal/graphics):
//   Allocate(slot, w, h, format) -> AHardwareBuffer_allocate, Allocated + the buffer (AHardwareBuffer_sendHandleTo-
//   UnixSocket). SurfaceFlinger in the guest renders into that buffer.
//   Submit(slot, seq, dataspace, acquire fence) -> ASurfaceTransaction_setBuffer on a child surface of the Activity's
//   SurfaceView (no copy), scaled to fit; Presented(seq, host present fence) from the completion callback.
//   Subscribe(1/0) -> Vsync(frame time) from the host Choreographer.
//   AllocateBuffer / CheckBuffer -> BufferReply with status, followed by a handle on allocation success.
//   ImportBuffer + 'GB01' handle packet -> host AHardwareBuffer_createFromHandle + host EGL / Vulkan import (+ optional
//   host ASurfaceTransaction present), replied via ImportReply (+ optional present fence fd).
// Only API 29 surface-control calls (Android 10 hosts such as the Note9). Listens on an abstract SOCK_SEQPACKET name;
// multiple concurrent guest clients are supported (detached thread per peer; display peer tracked separately).
#include "../../present/native/protocol.h"
#include "../../present/native/early.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define VK_USE_PLATFORM_ANDROID_KHR
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#include <algorithm>
#include <android/choreographer.h>
#include <android/hardware_buffer.h>
#include <android/looper.h>
#include <android/native_window_jni.h>
#include <android/surface_control.h>
#include <android/sync.h>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <jni.h>
#include <map>
#include <memory>
#include <mutex>
#include <poll.h>
#include <stddef.h>
#include <cstdio>
#include <string>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <vector>

using namespace rhpresent;
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RHPresent", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RHPresent", __VA_ARGS__)

namespace {
std::mutex mu;
ASurfaceControl* surface = nullptr;
ASurfaceControl* clientSurface = nullptr;
int32_t surfaceW = 0, surfaceH = 0;
int32_t guestW = 0, guestH = 0;
int peer = -1;                         // active display peer (owned by its serve thread)
AHardwareBuffer* slots[8] = {};
bool subscribed = false;
uint64_t frames = 0;

struct LayerSnapshot {
    uint32_t bufferSlot = 0;
    int32_t zOrder = 0;
    int32_t dstL = 0, dstT = 0, dstR = 0, dstB = 0;
    int32_t srcL = 0, srcT = 0, srcR = 0, srcB = 0;
    uint32_t blendMode = 1;
    int32_t transform = 0;
    float alpha = 1.0f, r = 0.0f, g = 0.0f, b = 0.0f;
    bool isSolidColor = false;
    bool visible = true;
};
bool sameGeometry(const LayerSnapshot& a, const LayerSnapshot& b) {
    return a.zOrder == b.zOrder && a.dstL == b.dstL && a.dstT == b.dstT && a.dstR == b.dstR && a.dstB == b.dstB &&
           a.srcL == b.srcL && a.srcT == b.srcT && a.srcR == b.srcR && a.srcB == b.srcB && a.blendMode == b.blendMode &&
           a.transform == b.transform && a.alpha == b.alpha && a.isSolidColor == b.isSolidColor && a.visible == b.visible;
}
// dma-buf identity of a guest buffer (st_dev, st_ino): the same in the guest producer, the guest HAL and here.
struct BufKey {
    uint64_t dev = 0, ino = 0;
    bool operator<(const BufKey& o) const { return dev != o.dev ? dev < o.dev : ino < o.ino; }
    explicit operator bool() const { return ino != 0; }
};
BufKey bufKey(int fd) {
    struct stat st{};
    if (fd < 0 || fstat(fd, &st)) return {};
    return {uint64_t(st.st_dev), uint64_t(st.st_ino)};
}
struct HostLayer {
    ASurfaceControl* control = nullptr;
    bool hasBuffer = false;
    bool hasColor = false;   // carries a colour with its crop and position
    bool hasSnapshot = false;
    LayerSnapshot snapshot{};
    std::map<uint32_t, AHardwareBuffer*> buffers;
    // what the host layer shows, geometry stability, early-present bookkeeping (early.h)
    std::map<uint32_t, BufKey> keys;
    bool shownValid = false;
    uint32_t shownSlot = 0;
    uint32_t lastCommitSlot = UINT32_MAX;
    bool dirtyProto = false;   // the HAL marks updated buffers (required for early present)
    int stable = 0;
    std::deque<rhearly::Entry> early;
    rhearly::Pace pace;
};
struct PendingLayer {
    uint64_t layerId = 0;
    uint32_t bufferSlot = 0;
    int32_t zOrder = 0;
    int32_t dstL = 0, dstT = 0, dstR = 0, dstB = 0;
    int32_t srcL = 0, srcT = 0, srcR = 0, srcB = 0;
    uint32_t blendMode = 1;
    int32_t transform = 0;
    float alpha = 1.0f, r = 0.0f, g = 0.0f, b = 0.0f;
    bool isSolidColor = false;
    bool visible = true;
    bool dirtyProto = false;
    bool bufferUpdated = false;
    Fd acquire;
};
std::map<uint64_t, HostLayer> hostLayers;
std::map<uint64_t, PendingLayer> pendingLayers;
uint64_t layerFrames = 0;
std::map<BufKey, std::vector<std::pair<uint64_t, uint32_t>>> bufferOwners;   // dma-buf -> (host layer, slot)

enum class TxKind : uint8_t { Commit = 0, Early = 1 };
struct Done { uint64_t seq; int peer; uint64_t gen = 0; bool sendPresented = true; TxKind kind = TxKind::Commit; };
constexpr uint64_t kEarlySeqBit = 1ull << 63;   // early transactions get their own sequence space
int inFlightCommits = 0;
uint64_t commitGeneration = 0;
std::condition_variable commitCv;
bool highRefreshVoted = false;
int64_t lastCommitNs = 0;
constexpr int64_t kIdleDropNs = 1500000000LL;  // drop 120Hz vote after 1.5s without layer commits
constexpr int64_t kVsyncIdleNs = 2000000000LL;  // stop host Choreographer VSync loop after 2.0s of no commits/input
constexpr int64_t kVsyncAdvanceNs = 0LL;  // constant phase offset (0ms avoids VSyncPredictor step discontinuity)
int maxInFlight = 0;
uint64_t bpWaits = 0;
int64_t lastHostVsyncNs = 0;
ALooper* vsyncLooper = nullptr;
bool vsyncCallbackPosted = false;
bool vsyncWakeRequested = false;
int64_t lastActivityNs = 0;

// activity page for the slot broker. The presenter stamps host input forwarded to the guest and every
// guest frame commit into a 4 KiB shared file; the broker reads it to keep its pool refill and keeper evictions out
// of login, app starts and scrolls (ro.rh.zb.quiet). Nothing is written until activityMap() maps the file.
struct RhActivityPage {
    uint32_t magic;       // 'RHAC'
    uint32_t version;     // 1
    int64_t lastInputNs;  // CLOCK_MONOTONIC of the last motion event sent to the guest
    int64_t lastFrameNs;  // CLOCK_MONOTONIC of the last guest frame commit
    uint64_t frames;      // guest frame commits since the page was mapped
};
RhActivityPage* activityPage = nullptr;

void activityMap(const char* path) {
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0) return;
    if (ftruncate(fd, 4096) == 0) {
        void* p = mmap(nullptr, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (p != MAP_FAILED) {
            activityPage = static_cast<RhActivityPage*>(p);
            activityPage->version = 1;
            __atomic_store_n(&activityPage->magic, 0x43414852u, __ATOMIC_RELEASE);
        }
    }
    close(fd);
}

inline void activityInput(int64_t ns) {
    if (activityPage) __atomic_store_n(&activityPage->lastInputNs, ns, __ATOMIC_RELAXED);
}

inline void activityFrame(int64_t ns) {
    if (!activityPage) return;
    __atomic_store_n(&activityPage->lastFrameNs, ns, __ATOMIC_RELAXED);
    __atomic_add_fetch(&activityPage->frames, 1, __ATOMIC_RELAXED);
}

void wakeVsyncLocked() {
    lastActivityNs = clockNs();
    if (!vsyncCallbackPosted && !vsyncWakeRequested && vsyncLooper) {
        vsyncWakeRequested = true;
        ALooper_wake(vsyncLooper);
    }
}
std::vector<double> hostVsyncDtsMs;
struct FrameFence { uint64_t seq; Fd fd; TxKind kind = TxKind::Commit; };
std::deque<FrameFence> frameFences;
std::map<uint64_t, int64_t> frameSendNs;
std::map<uint64_t, int64_t> frameApplyNs;
std::map<uint64_t, double> frameApplyPhaseMs;
int64_t appPresenterStartNs = 0;
int64_t firstFrameSignalNs = 0;
int64_t lastFrameSignalNs = 0;
uint64_t totalLayerImports = 0;
uint64_t steadyImportsStart = 0;
int64_t lastPerfLogNs = 0;
std::vector<double> frameLatenciesMs;
std::vector<double> steadyLatenciesMs;
struct WindowSample {
    int64_t signalNs = 0;
    double latMs = 0.0;
    double applyMs = 0.0;
    double phaseMs = -1.0;
};
std::vector<WindowSample> windowSamples;
int64_t lastWindowLogNs = 0;
int64_t lastPendingInputNs = 0;
int64_t lastPendingTouchEventNs = 0;
bool touchActive = false;
// files/touch-log of the host app, looked for once at start: the motion lines then carry the real positions (the harness's
// pace_move.py reads them). Without it 0.0: positions give away on-screen passwords and the lock PIN.
bool touchLog = false;
unsigned tracedFrames = 0;
constexpr unsigned kTraceFrames = 24;

void logPerfSummaryLocked(const char* tag) {
    if (frameLatenciesMs.empty()) return;
    auto summarize = [](std::vector<double> v, double& med, double& p95, double& mx) {
        if (v.empty()) { med = p95 = mx = 0.0; return; }
        std::sort(v.begin(), v.end());
        size_t n = v.size();
        med = (n % 2) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
        p95 = v[std::min(n - 1, (n * 95) / 100)];
        mx = v.back();
    };
    double allMed = 0, allP95 = 0, allMax = 0;
    double stMed = 0, stP95 = 0, stMax = 0;
    summarize(frameLatenciesMs, allMed, allP95, allMax);
    summarize(steadyLatenciesMs, stMed, stP95, stMax);
    double launchMs = (appPresenterStartNs > 0 && firstFrameSignalNs > appPresenterStartNs)
                          ? double(firstFrameSignalNs - appPresenterStartNs) / 1e6
                          : 0.0;
    double spanS = (lastFrameSignalNs > firstFrameSignalNs)
                       ? double(lastFrameSignalNs - firstFrameSignalNs) / 1e9
                       : 0.0;
    uint64_t importsAfterWarmup = totalLayerImports >= steadyImportsStart
                                      ? (totalLayerImports - steadyImportsStart)
                                      : 0;
    LOGI("perf_%s launch_to_first_ms=%.2f frames=%zu steady_frames=%zu span_s=%.3f "
         "imports_total=%llu imports_after_warmup=%llu "
         "all_med_ms=%.3f all_max_ms=%.3f steady_med_ms=%.3f steady_p95_ms=%.3f steady_max_ms=%.3f",
         tag, launchMs, frameLatenciesMs.size(), steadyLatenciesMs.size(), spanS,
         (unsigned long long)totalLayerImports, (unsigned long long)importsAfterWarmup,
         allMed, allMax, stMed, stP95, stMax);
}

void sendTo(int fd, Message m, int fence = -1) { if (fd >= 0) sendPacket(fd, m, fence); }

void tracePresentFences();

// ---------------------------------------------------------------------------------------------- trace
// One CSV per guest boot, files/slot-out/rh-frametrace.csv (the runner clears and pulls slot-out every boot). Written
// only after a producer announced trace mode (debug.rh.early_present >= 1), so control runs write nothing.
//   N,recv_ns,notify_ns,pid,tid,frame,dev,ino,layer,slot,action,early_seq   one per producer queue (Turnip)
//   C,seq,send_ns,apply_ns                                                  one per guest commit
//   L,seq,layer,slot,dev,ino,code      a commit that changed a layer's buffer: n = set, e = skipped (shown early)
//   T,seq,kind,apply_ns,present_ns     one per host transaction once its present fence resolved (kind C or E)
std::string traceDir;          // files/slot-out of the host app
FILE* traceFile = nullptr;
std::string tracePath;
int64_t traceLastFlushNs = 0;
int64_t traceRetryNs = 0;      // a failed open is retried at most once a second, logged once
bool traceEnabled = false;     // set by the first Op::EarlyBuffer with mode >= kTrace

void traceOpenLocked() {
    if (traceDir.empty()) return;
    struct stat st{};
    if (traceFile && stat(tracePath.c_str(), &st) == 0) return;   // still there (the runner deletes slot-out per boot)
    if (traceFile) { fclose(traceFile); traceFile = nullptr; }
    const int64_t now = clockNs();
    if (now < traceRetryNs) return;
    mkdir(traceDir.c_str(), 0700);
    tracePath = traceDir + "/rh-frametrace.csv";
    traceFile = fopen(tracePath.c_str(), "ae");
    if (!traceFile) {
        if (!traceRetryNs) LOGE("frametrace: cannot open %s: %s (retrying once a second)", tracePath.c_str(), strerror(errno));
        traceRetryNs = now + 1000000000LL;
        return;
    }
    setvbuf(traceFile, nullptr, _IOFBF, 1 << 16);
    fprintf(traceFile, "# rh-frametrace v1 open_ns=%lld\n", (long long)clockNs());
    LOGI("frametrace: writing %s", tracePath.c_str());
}
template <typename... A> void traceRow(const char* fmt, A... a) {
    if (!traceEnabled) return;
    if (!traceFile) traceOpenLocked();
    if (traceFile) fprintf(traceFile, fmt, a...);
}
void traceFlushLocked(bool force) {
    if (!traceFile) return;
    int64_t now = clockNs();
    if (!force && now - traceLastFlushNs < 1000000000LL) return;
    traceLastFlushNs = now;
    fflush(traceFile);
    traceOpenLocked();   // reopen if slot-out was cleared under us
}

// Early-present state. Host vsync model for the pacing guard: the latest present-fence signal time (a hardware vsync)
// and the host Choreographer period.
int64_t lastPresentSignalNs = 0;
int64_t hostPeriodNs = 8333333;
uint64_t earlySeq = 0;
struct EarlyStats {
    uint64_t notifies = 0, applied = 0, paced = 0, noOwner = 0, ambiguous = 0, notReady = 0, unstable = 0, alreadyShown = 0,
             dims = 0, noSurface = 0, staleSkips = 0, keptSkips = 0;
    std::vector<double> notifyToApplyMs, notifyToPresentMs, presentDtMs;
    int64_t lastEarlyPresentNs = 0;
} es;
std::map<uint64_t, int64_t> earlyNotifyNs;   // early seq -> producer queue time
std::map<uint64_t, int64_t> earlyApplyNs;    // early seq -> host apply (kept apart from the commit maps)
// Producer acquire fences awaiting their signal time (trace only): G,notify_ns,pid,frame,signal_ns. Tells whether an
// early frame that missed a host latch was still rendering at the latch.
struct PendingAcquire { int64_t notifyNs; uint32_t pid, frame; Fd fd; };
std::deque<PendingAcquire> pendingAcquires;

void releaseHostLayersLocked() {
    ASurfaceTransaction* t = nullptr;
    for (auto& [id, hl] : hostLayers) {
        if (hl.control) {
            if (!t) t = ASurfaceTransaction_create();
            ASurfaceTransaction_reparent(t, hl.control, nullptr);
        }
        for (auto& [slot, buf] : hl.buffers) {
            if (buf) AHardwareBuffer_release(buf);
        }
    }
    if (t) {
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
    }
    for (auto& [id, hl] : hostLayers) {
        if (hl.control) ASurfaceControl_release(hl.control);
    }
    hostLayers.clear();
    pendingLayers.clear();
    bufferOwners.clear();
    earlyNotifyNs.clear();
    earlyApplyNs.clear();
    layerFrames = 0;
    windowSamples.clear();
    lastWindowLogNs = 0;
    lastPendingInputNs = 0;
    lastPendingTouchEventNs = 0;
    touchActive = false;
}

void claimDisplayPeer(int fd) {
    if (peer == fd) return;
    logPerfSummaryLocked("peer_switch");
    traceFlushLocked(true);
    peer = fd;
    subscribed = false;
    inFlightCommits = 0;
    maxInFlight = 0;
    bpWaits = 0;
    highRefreshVoted = false;
    lastCommitNs = 0;
    lastHostVsyncNs = 0;
    hostVsyncDtsMs.clear();
    ++commitGeneration;
    commitCv.notify_all();
    guestW = guestH = tracedFrames = 0;
    firstFrameSignalNs = lastFrameSignalNs = lastPerfLogNs = 0;
    totalLayerImports = steadyImportsStart = 0;
    frameFences.clear();
    frameSendNs.clear();
    frameApplyNs.clear();
    frameApplyPhaseMs.clear();
    frameLatenciesMs.clear();
    steadyLatenciesMs.clear();
    for (auto& s : slots) { if (s) AHardwareBuffer_release(s); s = nullptr; }
    releaseHostLayersLocked();
}

void onComplete(void* context, ASurfaceTransactionStats* stats) {
    auto* d = static_cast<Done*>(context);
    int fence = ASurfaceTransactionStats_getPresentFenceFd(stats);
    {
        std::lock_guard l(mu);
        if (d->kind == TxKind::Commit && !d->sendPresented && d->gen == commitGeneration && inFlightCommits > 0) {
            --inFlightCommits;
            commitCv.notify_all();
        }
        static uint64_t done = 0;
        if (++done <= 20 || done % 600 == 0) LOGI("frame seq %llu completed (present fence %d)", (unsigned long long)d->seq, fence);
        if (d->peer == peer) {
            if (d->sendPresented) sendTo(peer, {.op = Op::Presented, .sequence = d->seq}, fence);
            if (fence >= 0) {
                const size_t cap = (traceEnabled || es.applied) ? 256 : 64;   // 64 = the base; the trace needs more
                while (frameFences.size() >= cap) frameFences.pop_front();
                Fd sample(dup(fence));
                if (sample) frameFences.push_back({d->seq, std::move(sample), d->kind});
            } else if (traceEnabled) {
                traceRow("T,%llu,%c,0,0\n", (unsigned long long)(d->seq & ~kEarlySeqBit),
                         d->kind == TxKind::Early ? 'E' : 'C');
            }
        }
    }
    if (fence >= 0) close(fence);
    delete d;
}

struct GuestViewport { float scale, left, top; };

GuestViewport fitGuest(int width, int height) {
    float scale = std::min(width / float(guestW), height / float(guestH));
    return {scale, (width - guestW * scale) * 0.5f, (height - guestH * scale) * 0.5f};
}

void submit(int fd, const Message& m, Fd acquire) {
    std::lock_guard l(mu);
    claimDisplayPeer(fd);
    if (m.slot >= 8 || !slots[m.slot]) { LOGE("submit for unknown slot %u", m.slot); sendTo(fd, {.op = Op::Presented, .sequence = m.sequence}); return; }
    if (!surface || !clientSurface) { sendTo(fd, {.op = Op::Presented, .sequence = m.sequence}); return; }   // no window: drop the frame
    lastCommitNs = clockNs();
    activityFrame(lastCommitNs);
    wakeVsyncLocked();
    AHardwareBuffer_Desc d{}; AHardwareBuffer_describe(slots[m.slot], &d);
    guestW = int32_t(d.width); guestH = int32_t(d.height);
    // fit the guest display into the window, keeping its aspect ratio
    auto [s, left, top] = fitGuest(surfaceW, surfaceH);
    int32_t w = int32_t(d.width * s), h = int32_t(d.height * s);
    int32_t x = int32_t(left), y = int32_t(top);
    ARect src{0, 0, int32_t(d.width), int32_t(d.height)}, dst{x, y, x + w, y + h};
    ASurfaceTransaction* t = ASurfaceTransaction_create();
    for (auto& [id, hl] : hostLayers) {
        if (hl.control) ASurfaceTransaction_setVisibility(t, hl.control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    }
    ASurfaceTransaction_setBuffer(t, clientSurface, slots[m.slot], acquire.take());
    ASurfaceTransaction_setGeometry(t, clientSurface, src, dst, ANATIVEWINDOW_TRANSFORM_IDENTITY);
    ASurfaceTransaction_setZOrder(t, clientSurface, 0);
    ASurfaceTransaction_setVisibility(t, clientSurface, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    ASurfaceTransaction_setBufferTransparency(t, clientSurface, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
    if (m.timeNs > 0) {
        frameSendNs[m.sequence] = m.timeNs;
        while (frameSendNs.size() > 512) frameSendNs.erase(frameSendNs.begin());
    }
    ASurfaceTransaction_setOnComplete(t, new Done{m.sequence, fd, 0, true}, onComplete);
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    if (++frames <= 20 || frames % 600 == 0) LOGI("frame %llu (slot %u, %ux%u -> %dx%d)", (unsigned long long)frames, m.slot, d.width, d.height, w, h);
}

void allocate(int fd, const Message& m) {
    AHardwareBuffer_Desc d{.width = m.data[0], .height = m.data[1], .layers = 1, .format = m.data[2],
                           .usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                                    AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY | AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY};
    AHardwareBuffer* b = nullptr;
    if (m.slot >= 8 || AHardwareBuffer_allocate(&d, &b) != 0) { LOGE("allocate slot %u %ux%u failed", m.slot, d.width, d.height); shutdown(fd, SHUT_RDWR); return; }
    // diagnostic fill (dark blue-grey): visible until the guest's GPU renders into the buffer
    void* px = nullptr;
    if (AHardwareBuffer_lock(b, AHARDWAREBUFFER_USAGE_CPU_WRITE_RARELY, -1, nullptr, &px) == 0 && px) {
        AHardwareBuffer_Desc o{}; AHardwareBuffer_describe(b, &o);
        for (uint32_t y = 0; y < o.height; ++y) { uint32_t* row = static_cast<uint32_t*>(px) + size_t(y) * o.stride;
            for (uint32_t x = 0; x < o.width; ++x) row[x] = 0xff604030u + ((m.slot * 40u) << 8); }
        AHardwareBuffer_unlock(b, nullptr);
    }
    {
        std::lock_guard l(mu);
        claimDisplayPeer(fd);
        if (slots[m.slot]) AHardwareBuffer_release(slots[m.slot]);
        slots[m.slot] = b;
        if (!sendPacket(fd, {.op = Op::Allocated, .slot = m.slot}) ||
            AHardwareBuffer_sendHandleToUnixSocket(b, fd) != 0) shutdown(fd, SHUT_RDWR);
    }
    LOGI("slot %u: %ux%u format %u allocated for the guest", m.slot, d.width, d.height, d.format);
}

void bufferRequest(int fd, const Message& m) {
    AHardwareBuffer_Desc desc{.width = m.data[0], .height = m.data[1], .layers = m.data[2],
                              .format = m.data[3], .usage = m.data[4] | (uint64_t(m.data[5]) << 32)};
    AHardwareBuffer* buffer = nullptr;
    int status;
    if (m.op == Op::CheckBuffer) {
        status = AHardwareBuffer_isSupported(&desc) ? 0 : -ENOTSUP;
    } else {
        status = AHardwareBuffer_allocate(&desc, &buffer);
        if (status) LOGE("AHB %ux%ux%u format %u usage %#llx: %d", desc.width, desc.height, desc.layers,
                         desc.format, (unsigned long long)desc.usage, status);
        else {
            static unsigned tracedAllocations = 0;
            if (tracedAllocations < 16) {
                ++tracedAllocations;
                AHardwareBuffer_describe(buffer, &desc);
                LOGI("AHB %ux%ux%u format %u usage %#llx stride %u", desc.width, desc.height, desc.layers,
                     desc.format, (unsigned long long)desc.usage, desc.stride);
            }
        }
    }
    {
        // Replies with a handle are two consecutive packets. Vsync and present callbacks share this lock when fd == peer.
        std::lock_guard l(mu);
        Message reply{.op = Op::BufferReply, .sequence = m.sequence, .data = {uint32_t(status)}};
        if (!sendPacket(fd, reply) || (buffer && AHardwareBuffer_sendHandleToUnixSocket(buffer, fd) != 0)) {
            shutdown(fd, SHUT_RDWR);
        }
    }
    if (buffer) AHardwareBuffer_release(buffer);
}

bool recvNativeBuffer(int s, AHardwareBuffer_Desc& desc, std::vector<Fd>& fds, std::vector<int32_t>& ints) {
    int32_t buf[256];
    alignas(cmsghdr) char ctl[CMSG_SPACE(sizeof(int) * 16)];
    iovec iov{buf, sizeof buf};
    msghdr m{};
    m.msg_iov = &iov;
    m.msg_iovlen = 1;
    m.msg_control = ctl;
    m.msg_controllen = sizeof ctl;
    ssize_t n;
    do n = recvmsg(s, &m, MSG_CMSG_CLOEXEC); while (n < 0 && errno == EINTR);
    fds.clear();
    ints.clear();
    for (cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS) {
            size_t bytes = c->cmsg_len - CMSG_LEN(0);
            for (size_t i = 0; i + sizeof(int) <= bytes; i += sizeof(int)) {
                int rfd = -1;
                std::memcpy(&rfd, CMSG_DATA(c) + i, sizeof(rfd));
                fds.emplace_back(rfd);
            }
        }
    }
    bool ok = n >= 13 * 4 && buf[0] == 0x47423031 /* 'GB01' */ &&
              buf[10] == int32_t(fds.size()) && buf[11] >= 0 &&
              buf[11] <= n / 4 - 13 && !(m.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
    if (!ok) {
        LOGE("bad incoming GB01 record (%zd bytes, %zu fds, magic 0x%x)", n, fds.size(), n >= 4 ? buf[0] : 0);
        fds.clear();
        return false;
    }
    desc = AHardwareBuffer_Desc{
        .width = uint32_t(buf[1]),
        .height = uint32_t(buf[2]),
        .layers = uint32_t(buf[5]),
        .format = uint32_t(buf[4]),
        .usage = uint64_t(uint32_t(buf[6])) | (uint64_t(uint32_t(buf[12])) << 32),
        .stride = uint32_t(buf[3]),
    };
    ints.assign(buf + 13, buf + 13 + buf[11]);
    return true;
}

class HostGpuImporter {
public:
    struct CheckRequest {
        AHardwareBuffer* buffer = nullptr;
        AHardwareBuffer_Desc desc{};
        uint32_t apiMask = 0;
        uint32_t passedMask = 0;
        uint32_t eglError = EGL_SUCCESS;
        int32_t vkResult = VK_SUCCESS;
        bool done = false;
    };

    static HostGpuImporter& get() {
        static HostGpuImporter instance;
        return instance;
    }

    void run(CheckRequest& req) {
        std::unique_lock l(callMu_);
        ensureThreadLocked();
        {
            std::lock_guard wl(workMu_);
            pending_ = &req;
        }
        workCv_.notify_one();
        std::unique_lock wl(workMu_);
        workCv_.wait(wl, [&] { return req.done; });
    }

private:
    HostGpuImporter() = default;

    void ensureThreadLocked() {
        if (started_) return;
        started_ = true;
        std::thread([this] { workerLoop(); }).detach();
    }

    bool initEgl() {
        if (eglReady_) return true;
        eglLib_ = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
        if (!eglLib_) {
            LOGE("dlopen libEGL.so failed: %s", dlerror());
            return false;
        }
        auto pGetDisplay = reinterpret_cast<EGLDisplay (*)(EGLNativeDisplayType)>(dlsym(eglLib_, "eglGetDisplay"));
        auto pInitialize = reinterpret_cast<EGLBoolean (*)(EGLDisplay, EGLint*, EGLint*)>(dlsym(eglLib_, "eglInitialize"));
        auto pChooseConfig = reinterpret_cast<EGLBoolean (*)(EGLDisplay, const EGLint*, EGLConfig*, EGLint, EGLint*)>(dlsym(eglLib_, "eglChooseConfig"));
        auto pCreatePbuffer = reinterpret_cast<EGLSurface (*)(EGLDisplay, EGLConfig, const EGLint*)>(dlsym(eglLib_, "eglCreatePbufferSurface"));
        auto pCreateContext = reinterpret_cast<EGLContext (*)(EGLDisplay, EGLConfig, EGLContext, const EGLint*)>(dlsym(eglLib_, "eglCreateContext"));
        auto pMakeCurrent = reinterpret_cast<EGLBoolean (*)(EGLDisplay, EGLSurface, EGLSurface, EGLContext)>(dlsym(eglLib_, "eglMakeCurrent"));
        auto pGetProcAddress = reinterpret_cast<__eglMustCastToProperFunctionPointerType (*)(const char*)>(dlsym(eglLib_, "eglGetProcAddress"));
        pEglGetError_ = reinterpret_cast<EGLint (*)()>(dlsym(eglLib_, "eglGetError"));
        if (!pGetDisplay || !pInitialize || !pChooseConfig || !pCreatePbuffer ||
            !pCreateContext || !pMakeCurrent || !pGetProcAddress || !pEglGetError_) {
            LOGE("missing EGL symbols on host");
            return false;
        }
        eglDpy_ = pGetDisplay(EGL_DEFAULT_DISPLAY);
        if (eglDpy_ == EGL_NO_DISPLAY || !pInitialize(eglDpy_, nullptr, nullptr)) {
            LOGE("host eglInitialize failed: %#x", pEglGetError_());
            return false;
        }
        const EGLint cfgAttr[] = {
            EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
            EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
            EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
            EGL_NONE
        };
        EGLConfig cfg = nullptr;
        EGLint numCfg = 0;
        if (!pChooseConfig(eglDpy_, cfgAttr, &cfg, 1, &numCfg) || numCfg < 1) {
            LOGE("host eglChooseConfig failed: %#x", pEglGetError_());
            return false;
        }
        const EGLint pbufAttr[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
        EGLSurface pbuf = pCreatePbuffer(eglDpy_, cfg, pbufAttr);
        const EGLint ctxAttr[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
        EGLContext ctx = pCreateContext(eglDpy_, cfg, EGL_NO_CONTEXT, ctxAttr);
        if (pbuf == EGL_NO_SURFACE || ctx == EGL_NO_CONTEXT || !pMakeCurrent(eglDpy_, pbuf, pbuf, ctx)) {
            LOGE("host eglMakeCurrent failed: %#x", pEglGetError_());
            return false;
        }
        pGetNativeClientBuffer_ = reinterpret_cast<PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC>(
            pGetProcAddress("eglGetNativeClientBufferANDROID"));
        pEglCreateImage_ = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(
            pGetProcAddress("eglCreateImageKHR"));
        pEglDestroyImage_ = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(
            pGetProcAddress("eglDestroyImageKHR"));
        if (!pGetNativeClientBuffer_ || !pEglCreateImage_ || !pEglDestroyImage_) {
            LOGE("host EGL AHB extensions unavailable");
            return false;
        }
        eglReady_ = true;
        LOGI("host EGL importer ready");
        return true;
    }

    bool importEgl(AHardwareBuffer* buffer, uint32_t& outErr) {
        if (!initEgl()) {
            outErr = pEglGetError_ ? uint32_t(pEglGetError_()) : EGL_NOT_INITIALIZED;
            return false;
        }
        EGLClientBuffer client = pGetNativeClientBuffer_(buffer);
        if (!client) {
            outErr = uint32_t(pEglGetError_());
            LOGE("eglGetNativeClientBufferANDROID failed: %#x", outErr);
            return false;
        }
        const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
        EGLImageKHR image = pEglCreateImage_(eglDpy_, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, client, attrs);
        if (image == EGL_NO_IMAGE_KHR) {
            outErr = uint32_t(pEglGetError_());
            LOGE("host eglCreateImageKHR failed: %#x", outErr);
            return false;
        }
        outErr = EGL_SUCCESS;
        pEglDestroyImage_(eglDpy_, image);
        return true;
    }

    bool initVulkan() {
        if (vkReady_) return true;
        vkLib_ = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
        if (!vkLib_) {
            LOGE("dlopen libvulkan.so failed: %s", dlerror());
            return false;
        }
        gipa_ = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(vkLib_, "vkGetInstanceProcAddr"));
        if (!gipa_) {
            LOGE("missing vkGetInstanceProcAddr");
            return false;
        }
        auto pCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(gipa_(VK_NULL_HANDLE, "vkCreateInstance"));
        if (!pCreateInstance) return false;
        uint32_t apiVer = VK_API_VERSION_1_1;
        if (auto pEnumVer = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(gipa_(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"))) {
            uint32_t v = 0;
            if (pEnumVer(&v) == VK_SUCCESS && v >= VK_API_VERSION_1_1) apiVer = v;
        }
        VkApplicationInfo appInfo{
            .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
            .pApplicationName = "rhpresent-import",
            .applicationVersion = 1,
            .apiVersion = apiVer,
        };
        VkInstanceCreateInfo ici{
            .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
            .pApplicationInfo = &appInfo,
        };
        VkResult res = pCreateInstance(&ici, nullptr, &vkInst_);
        if (res != VK_SUCCESS) {
            LOGE("host vkCreateInstance failed: %d", res);
            return false;
        }
        auto pEnumPd = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(gipa_(vkInst_, "vkEnumeratePhysicalDevices"));
        auto pEnumDevExt = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(gipa_(vkInst_, "vkEnumerateDeviceExtensionProperties"));
        auto pGetQfp = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(gipa_(vkInst_, "vkGetPhysicalDeviceQueueFamilyProperties"));
        auto pGetFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(gipa_(vkInst_, "vkGetPhysicalDeviceFeatures2"));
        auto pCreateDevice = reinterpret_cast<PFN_vkCreateDevice>(gipa_(vkInst_, "vkCreateDevice"));
        auto pGetDeviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(gipa_(vkInst_, "vkGetDeviceProcAddr"));
        if (!pEnumPd || !pEnumDevExt || !pGetQfp || !pCreateDevice || !pGetDeviceProc) return false;

        uint32_t pdCount = 0;
        if (pEnumPd(vkInst_, &pdCount, nullptr) != VK_SUCCESS || pdCount == 0) return false;
        std::vector<VkPhysicalDevice> pds(pdCount);
        if (pEnumPd(vkInst_, &pdCount, pds.data()) != VK_SUCCESS) return false;
        vkPd_ = pds[0];

        const char* exts[] = {
            VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
            VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
        };
        uint32_t extCount = 0;
        if (pEnumDevExt(vkPd_, nullptr, &extCount, nullptr) != VK_SUCCESS) return false;
        std::vector<VkExtensionProperties> supported(extCount);
        if (pEnumDevExt(vkPd_, nullptr, &extCount, supported.data()) != VK_SUCCESS) return false;
        int found = 0;
        for (const auto& prop : supported) {
            for (size_t j = 0; j < 2; ++j) {
                if (strcmp(exts[j], prop.extensionName) == 0) found |= (1 << j);
            }
        }
        if (found != 3) {
            LOGE("host Vulkan missing AHB/foreign extensions (found=%#x)", found);
            return false;
        }

        uint32_t qCount = 0;
        pGetQfp(vkPd_, &qCount, nullptr);
        std::vector<VkQueueFamilyProperties> queues(qCount);
        pGetQfp(vkPd_, &qCount, queues.data());
        uint32_t family = 0;
        while (family < qCount && !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) ++family;
        if (family == qCount) return false;

        float prio = 0.5f;
        VkDeviceQueueCreateInfo qci{
            .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
            .queueFamilyIndex = family,
            .queueCount = 1,
            .pQueuePriorities = &prio,
        };
        VkPhysicalDeviceSamplerYcbcrConversionFeatures ycbcr{
            .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SAMPLER_YCBCR_CONVERSION_FEATURES,
        };
        if (pGetFeatures2) {
            VkPhysicalDeviceFeatures2 f2{
                .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,
                .pNext = &ycbcr,
            };
            pGetFeatures2(vkPd_, &f2);
        }
        VkDeviceCreateInfo dci{
            .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
            .pNext = &ycbcr,
            .queueCreateInfoCount = 1,
            .pQueueCreateInfos = &qci,
            .enabledExtensionCount = 2,
            .ppEnabledExtensionNames = exts,
        };
        res = pCreateDevice(vkPd_, &dci, nullptr, &vkDev_);
        if (res != VK_SUCCESS) {
            LOGE("host vkCreateDevice failed: %d", res);
            return false;
        }
        pGetAhbProps_ = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
            pGetDeviceProc(vkDev_, "vkGetAndroidHardwareBufferPropertiesANDROID"));
        pVkCreateImage_ = reinterpret_cast<PFN_vkCreateImage>(pGetDeviceProc(vkDev_, "vkCreateImage"));
        pVkDestroyImage_ = reinterpret_cast<PFN_vkDestroyImage>(pGetDeviceProc(vkDev_, "vkDestroyImage"));
        pAllocMem_ = reinterpret_cast<PFN_vkAllocateMemory>(pGetDeviceProc(vkDev_, "vkAllocateMemory"));
        pFreeMem_ = reinterpret_cast<PFN_vkFreeMemory>(pGetDeviceProc(vkDev_, "vkFreeMemory"));
        pBindImgMem_ = reinterpret_cast<PFN_vkBindImageMemory>(pGetDeviceProc(vkDev_, "vkBindImageMemory"));
        if (!pGetAhbProps_ || !pVkCreateImage_ || !pVkDestroyImage_ || !pAllocMem_ || !pFreeMem_ || !pBindImgMem_) {
            LOGE("host Vulkan device procs unavailable");
            return false;
        }
        vkReady_ = true;
        LOGI("host Vulkan importer ready (api=%#x)", apiVer);
        return true;
    }

    bool importVulkan(AHardwareBuffer* buffer, const AHardwareBuffer_Desc& desc, int32_t& outRes) {
        if (!initVulkan()) {
            outRes = VK_ERROR_INITIALIZATION_FAILED;
            return false;
        }
        VkAndroidHardwareBufferFormatPropertiesANDROID fmtProps{
            .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
        };
        VkAndroidHardwareBufferPropertiesANDROID props{
            .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
            .pNext = &fmtProps,
        };
        VkResult res = pGetAhbProps_(vkDev_, buffer, &props);
        if (res != VK_SUCCESS || !props.memoryTypeBits ||
            (fmtProps.format == VK_FORMAT_UNDEFINED && !fmtProps.externalFormat)) {
            outRes = res != VK_SUCCESS ? res : VK_ERROR_FORMAT_NOT_SUPPORTED;
            LOGE("vkGetAndroidHardwareBufferPropertiesANDROID failed: res=%d types=%#x fmt=%d ext=%llu",
                 res, props.memoryTypeBits, fmtProps.format, (unsigned long long)fmtProps.externalFormat);
            return false;
        }
        VkExternalFormatANDROID extFmt{
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,
            .externalFormat = fmtProps.externalFormat,
        };
        VkExternalMemoryImageCreateInfo extImg{
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
            .pNext = fmtProps.format == VK_FORMAT_UNDEFINED ? &extFmt : nullptr,
            .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID,
        };
        VkImageCreateInfo ici{
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = &extImg,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = fmtProps.format,
            .extent = {desc.width, desc.height, 1},
            .mipLevels = 1,
            .arrayLayers = 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_OPTIMAL,
            .usage = VK_IMAGE_USAGE_SAMPLED_BIT,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkImage image = VK_NULL_HANDLE;
        res = pVkCreateImage_(vkDev_, &ici, nullptr, &image);
        if (res != VK_SUCCESS) {
            outRes = res;
            LOGE("vkCreateImage failed: %d", res);
            return false;
        }
        VkImportAndroidHardwareBufferInfoANDROID importInfo{
            .sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID,
            .buffer = buffer,
        };
        VkMemoryDedicatedAllocateInfo dedicated{
            .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
            .pNext = &importInfo,
            .image = image,
        };
        VkMemoryAllocateInfo mai{
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = &dedicated,
            .allocationSize = props.allocationSize,
            .memoryTypeIndex = uint32_t(__builtin_ctz(props.memoryTypeBits)),
        };
        VkDeviceMemory memory = VK_NULL_HANDLE;
        res = pAllocMem_(vkDev_, &mai, nullptr, &memory);
        if (res == VK_SUCCESS) {
            res = pBindImgMem_(vkDev_, image, memory, 0);
        }
        outRes = res;
        pVkDestroyImage_(vkDev_, image, nullptr);
        if (memory != VK_NULL_HANDLE) pFreeMem_(vkDev_, memory, nullptr);
        if (res != VK_SUCCESS) LOGE("host vulkan import failed: %d", res);
        return res == VK_SUCCESS;
    }

    void workerLoop() {
        for (;;) {
            CheckRequest* req = nullptr;
            {
                std::unique_lock l(workMu_);
                workCv_.wait(l, [&] { return pending_ != nullptr; });
                req = pending_;
                pending_ = nullptr;
            }
            uint32_t passed = 0;
            if (req->apiMask & kImportEgl) {
                if (importEgl(req->buffer, req->eglError)) passed |= kImportEgl;
            }
            if (req->apiMask & kImportVulkan) {
                if (importVulkan(req->buffer, req->desc, req->vkResult)) passed |= kImportVulkan;
            }
            {
                std::lock_guard l(workMu_);
                req->passedMask = passed;
                req->done = true;
            }
            workCv_.notify_all();
        }
    }

    std::mutex callMu_;
    std::mutex workMu_;
    std::condition_variable workCv_;
    bool started_ = false;
    CheckRequest* pending_ = nullptr;

    void* eglLib_ = nullptr;
    bool eglReady_ = false;
    EGLDisplay eglDpy_ = EGL_NO_DISPLAY;
    EGLint (*pEglGetError_)() = nullptr;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC pGetNativeClientBuffer_ = nullptr;
    PFNEGLCREATEIMAGEKHRPROC pEglCreateImage_ = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC pEglDestroyImage_ = nullptr;

    void* vkLib_ = nullptr;
    bool vkReady_ = false;
    PFN_vkGetInstanceProcAddr gipa_ = nullptr;
    VkInstance vkInst_ = VK_NULL_HANDLE;
    VkPhysicalDevice vkPd_ = VK_NULL_HANDLE;
    VkDevice vkDev_ = VK_NULL_HANDLE;
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID pGetAhbProps_ = nullptr;
    PFN_vkCreateImage pVkCreateImage_ = nullptr;
    PFN_vkDestroyImage pVkDestroyImage_ = nullptr;
    PFN_vkAllocateMemory pAllocMem_ = nullptr;
    PFN_vkFreeMemory pFreeMem_ = nullptr;
    PFN_vkBindImageMemory pBindImgMem_ = nullptr;
};

struct ImportPresentWaiter {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false;
    Fd fence;
};

struct ImportPresentCtx {
    std::shared_ptr<ImportPresentWaiter> waiter;
};

void onImportPresentComplete(void* context, ASurfaceTransactionStats* stats) {
    auto* ctx = static_cast<ImportPresentCtx*>(context);
    int fenceFd = ASurfaceTransactionStats_getPresentFenceFd(stats);
    {
        std::lock_guard l(ctx->waiter->mu);
        ctx->waiter->fence.reset(fenceFd);
        ctx->waiter->done = true;
    }
    ctx->waiter->cv.notify_all();
    delete ctx;
}

uint32_t presentImportedBuffer(AHardwareBuffer* ahb, const AHardwareBuffer_Desc& desc, Fd& outFence) {
    ASurfaceControl* target = clientSurface ? clientSurface : surface;
    int32_t sw = 0, sh = 0;
    {
        std::lock_guard l(mu);
        target = clientSurface ? clientSurface : surface;
        sw = surfaceW;
        sh = surfaceH;
    }
    if (!target || sw <= 0 || sh <= 0) {
        LOGE("ImportPresent: no active host surface (surface=%p %dx%d)", target, sw, sh);
        return 0;
    }
    auto waiter = std::make_shared<ImportPresentWaiter>();
    float scale = std::min(sw / float(desc.width), sh / float(desc.height));
    int32_t w = int32_t(desc.width * scale), h = int32_t(desc.height * scale);
    int32_t x = (sw - w) / 2, y = (sh - h) / 2;
    ARect src{0, 0, int32_t(desc.width), int32_t(desc.height)};
    ARect dst{x, y, x + w, y + h};

    ASurfaceTransaction* t = ASurfaceTransaction_create();
    ASurfaceTransaction_setBuffer(t, target, ahb, -1);
    ASurfaceTransaction_setGeometry(t, target, src, dst, ANATIVEWINDOW_TRANSFORM_IDENTITY);
    ASurfaceTransaction_setVisibility(t, target, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    ASurfaceTransaction_setBufferTransparency(t, target, ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE);
    ASurfaceTransaction_setOnComplete(t, new ImportPresentCtx{waiter}, onImportPresentComplete);
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);

    std::unique_lock wl(waiter->mu);
    if (!waiter->cv.wait_for(wl, std::chrono::milliseconds(1000), [&] { return waiter->done; })) {
        LOGE("ImportPresent: onComplete timed out");
        return 0;
    }
    outFence = std::move(waiter->fence);
    if (outFence) {
        pollfd pfd{outFence.get(), POLLIN, 0};
        if (poll(&pfd, 1, 200) > 0) {
            if (auto* info = sync_file_info(outFence.get())) {
                uint64_t signalNs = 0;
                if (info->status == 1) {
                    const auto* points = sync_get_fence_info(info);
                    for (uint32_t i = 0; i < info->num_fences; ++i)
                        signalNs = std::max(signalNs, uint64_t(points[i].timestamp_ns));
                }
                sync_file_info_free(info);
                LOGI("ImportPresent completed with fence fd=%d signalNs=%llu",
                     outFence.get(), (unsigned long long)signalNs);
            }
        } else {
            LOGI("ImportPresent completed with pending fence fd=%d", outFence.get());
        }
        return 1;
    }
    LOGI("ImportPresent callback fired without fence fd");
    return 2;
}

AHardwareBuffer* importRawHandle(const AHardwareBuffer_Desc& wireDesc, const std::vector<Fd>& fds,
                                   const std::vector<int32_t>& ints, int32_t& ahbRc) {
    struct RawNativeHandle {
        int version;
        int numFds;
        int numInts;
        int data[1];
    };
    using CreateFromHandleFn = int (*)(const AHardwareBuffer_Desc*, const void*, int32_t, AHardwareBuffer**);
    static CreateFromHandleFn createFromHandle = []() -> CreateFromHandleFn {
        void* nw = dlopen("libnativewindow.so", RTLD_NOW | RTLD_LOCAL);
        return nw ? reinterpret_cast<CreateFromHandleFn>(dlsym(nw, "AHardwareBuffer_createFromHandle")) : nullptr;
    }();
    if (!createFromHandle) {
        ahbRc = -ENOSYS;
        return nullptr;
    }
    std::vector<int> handleStorage(3 + fds.size() + ints.size());
    auto* native = reinterpret_cast<RawNativeHandle*>(handleStorage.data());
    native->version = int(offsetof(RawNativeHandle, data));
    native->numFds = int(fds.size());
    native->numInts = int(ints.size());
    for (size_t i = 0; i < fds.size(); ++i) native->data[i] = fds[i].get();
    for (size_t i = 0; i < ints.size(); ++i) native->data[fds.size() + i] = ints[i];

    AHardwareBuffer_Desc reqDesc{
        .width = wireDesc.width,
        .height = wireDesc.height,
        .layers = wireDesc.layers,
        .format = wireDesc.format,
        .usage = wireDesc.usage,
        .stride = wireDesc.stride,
    };
    AHardwareBuffer* ahb = nullptr;
    constexpr int32_t kCloneAndImport = 3;
    ahbRc = createFromHandle(&reqDesc, native, kCloneAndImport, &ahb);
    if (ahbRc != 0 || !ahb) {
        LOGE("host AHardwareBuffer_createFromHandle failed: %d (%ux%u fmt=%u stride=%u fds=%zu ints=%zu)",
             ahbRc, reqDesc.width, reqDesc.height, reqDesc.format, reqDesc.stride, fds.size(), ints.size());
        return nullptr;
    }
    return ahb;
}

void layerBufferRequest(int fd, const Message& m) {
    AHardwareBuffer_Desc wireDesc{};
    std::vector<Fd> fds;
    std::vector<int32_t> ints;
    if (!recvNativeBuffer(fd, wireDesc, fds, ints)) {
        shutdown(fd, SHUT_RDWR);
        return;
    }
    int32_t ahbRc = 0;
    const BufKey key = bufKey(fds.empty() ? -1 : fds[0].get());
    AHardwareBuffer* ahb = importRawHandle(wireDesc, fds, ints, ahbRc);
    if (!ahb) return;

    std::lock_guard l(mu);
    claimDisplayPeer(fd);
    auto& hl = hostLayers[m.sequence];
    auto it = hl.buffers.find(m.slot);
    if (it != hl.buffers.end() && it->second) AHardwareBuffer_release(it->second);
    hl.buffers[m.slot] = ahb;
    // the slot now holds another buffer: forget the old identity, and never treat the slot as already shown
    if (auto kit = hl.keys.find(m.slot); kit != hl.keys.end()) {
        auto oit = bufferOwners.find(kit->second);
        if (oit != bufferOwners.end()) {
            std::erase(oit->second, std::make_pair(m.sequence, m.slot));
            if (oit->second.empty()) bufferOwners.erase(oit);
        }
        hl.keys.erase(kit);
    }
    if (hl.shownSlot == m.slot) hl.shownValid = false;
    std::erase_if(hl.early, [&](const rhearly::Entry& e) { return e.slot == m.slot; });
    if (key) {
        hl.keys[m.slot] = key;
        bufferOwners[key].emplace_back(m.sequence, m.slot);
    }
    ++totalLayerImports;
    if (totalLayerImports <= 16) {
        AHardwareBuffer_Desc hd{};
        AHardwareBuffer_describe(ahb, &hd);
        LOGI("LayerBuffer imported layer=%llu slot=%u %ux%u fmt=%u stride=%u (total=%llu)",
             (unsigned long long)m.sequence, m.slot, hd.width, hd.height, hd.format, hd.stride,
             (unsigned long long)totalLayerImports);
    }
}

void layerStateUpdate(int fd, const Message& m, Fd acquire) {
    PendingLayer pl;
    pl.layerId = m.sequence;
    pl.bufferSlot = m.data[0];
    pl.zOrder = int32_t(m.data[1]);
    pl.dstL = unpack16Lo(m.data[2]);
    pl.dstT = unpack16Hi(m.data[2]);
    pl.dstR = unpack16Lo(m.data[3]);
    pl.dstB = unpack16Hi(m.data[3]);
    pl.blendMode = m.slot & 0xffu;
    pl.transform = int32_t((m.slot >> 8) & 0xffu);
    pl.isSolidColor = (m.slot & kLayerSolidColor) != 0;
    pl.visible = (m.slot & kLayerVisible) != 0;
    pl.dirtyProto = (m.slot & kLayerDirtyProto) != 0;
    pl.bufferUpdated = (m.slot & kLayerBufferUpdated) != 0;
    pl.alpha = m.coords[0];
    pl.r = m.coords[1];
    pl.g = m.coords[2];
    if (pl.isSolidColor) {
        std::memcpy(&pl.b, &m.data[5], sizeof(float));
    } else {
        pl.srcL = unpack16Lo(m.data[4]);
        pl.srcT = unpack16Hi(m.data[4]);
        pl.srcR = unpack16Lo(m.data[5]);
        pl.srcB = unpack16Hi(m.data[5]);
    }
    pl.acquire = std::move(acquire);
    std::lock_guard l(mu);
    claimDisplayPeer(fd);
    pendingLayers[pl.layerId] = std::move(pl);
}

void layerDestroyRequest(int fd, const Message& m) {
    std::lock_guard l(mu);
    claimDisplayPeer(fd);
    pendingLayers.erase(m.sequence);
    auto it = hostLayers.find(m.sequence);
    if (it == hostLayers.end()) return;
    if (it->second.control) {
        ASurfaceTransaction* t = ASurfaceTransaction_create();
        ASurfaceTransaction_reparent(t, it->second.control, nullptr);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
        ASurfaceControl_release(it->second.control);
    }
    for (auto& [slot, buf] : it->second.buffers) {
        if (buf) AHardwareBuffer_release(buf);
    }
    for (auto& [slot, key] : it->second.keys) {
        auto oit = bufferOwners.find(key);
        if (oit == bufferOwners.end()) continue;
        std::erase_if(oit->second, [&](const auto& o) { return o.first == m.sequence; });
        if (oit->second.empty()) bufferOwners.erase(oit);
    }
    hostLayers.erase(it);
}

// skipBuffer: the host layer already shows this buffer or a newer one; set geometry only. Ignored when
// the control is new or holds no buffer, so a recreated surface always gets its buffer back.
bool applyHostLayerLocked(ASurfaceTransaction* t, HostLayer& hl, const LayerSnapshot& pl,
                          float s, float xOff, float yOff, int acquireFd, bool skipBuffer = false) {
    if (!hl.control) {
        hl.shownValid = false;
        hl.hasBuffer = false;
        hl.hasColor = false;
        hl.early.clear();
        hl.control = ASurfaceControl_create(surface, "rehost-layer");
        if (!hl.control) {
            if (acquireFd >= 0) close(acquireFd);
            return false;
        }
    }
    ASurfaceTransaction_setZOrder(t, hl.control, pl.zOrder);
    if (hl.hasColor && !pl.isSolidColor) {   // the colour, its crop and position must not stay under a buffer
        ASurfaceTransaction_reparent(t, hl.control, nullptr);
        ASurfaceControl_release(hl.control);
        hl.control = ASurfaceControl_create(surface, "rehost-layer");
        hl.hasColor = false;
        if (!hl.control) {
            if (acquireFd >= 0) close(acquireFd);
            return false;
        }
        ASurfaceTransaction_setZOrder(t, hl.control, pl.zOrder);
    }
    if (!pl.visible || pl.dstR <= pl.dstL || pl.dstB <= pl.dstT) {
        if (acquireFd >= 0) close(acquireFd);
        ASurfaceTransaction_setVisibility(t, hl.control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        return false;
    }
    int32_t dx0 = int32_t(std::lround(xOff + pl.dstL * s));
    int32_t dy0 = int32_t(std::lround(yOff + pl.dstT * s));
    int32_t dx1 = std::max(dx0 + 1, int32_t(std::lround(xOff + pl.dstR * s)));
    int32_t dy1 = std::max(dy0 + 1, int32_t(std::lround(yOff + pl.dstB * s)));

    if (pl.isSolidColor) {
        if (acquireFd >= 0) close(acquireFd);
        if (hl.hasBuffer) {
            ASurfaceTransaction_reparent(t, hl.control, nullptr);
            ASurfaceControl_release(hl.control);
            hl.control = ASurfaceControl_create(surface, "rehost-layer");
            hl.hasBuffer = false;
            hl.shownValid = false;
            hl.early.clear();
            if (!hl.control) return false;
            ASurfaceTransaction_setZOrder(t, hl.control, pl.zOrder);
        }
        ASurfaceTransaction_setColor(t, hl.control, pl.r, pl.g, pl.b, pl.alpha, ADATASPACE_SRGB);
        // setGeometry places a buffer. A colour has none and would fill the parent, the whole screen, over the wallpaper
        // and the status bar: only a crop bounds it.
        ASurfaceTransaction_setCrop(t, hl.control, ARect{0, 0, dx1 - dx0, dy1 - dy0});
        ASurfaceTransaction_setPosition(t, hl.control, dx0, dy0);
        hl.hasColor = true;
        ASurfaceTransaction_setVisibility(t, hl.control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
        return true;
    }

    auto bit = hl.buffers.find(pl.bufferSlot);
    AHardwareBuffer* ahb = (bit != hl.buffers.end()) ? bit->second : nullptr;
    if (!ahb) {
        if (acquireFd >= 0) close(acquireFd);
        ASurfaceTransaction_setVisibility(t, hl.control, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        return false;
    }
    AHardwareBuffer_Desc d{};
    AHardwareBuffer_describe(ahb, &d);
    int32_t sl = std::max(0, pl.srcL);
    int32_t st = std::max(0, pl.srcT);
    int32_t sr = (pl.srcR > sl && pl.srcR <= int32_t(d.width)) ? pl.srcR : int32_t(d.width);
    int32_t sb = (pl.srcB > st && pl.srcB <= int32_t(d.height)) ? pl.srcB : int32_t(d.height);
    ARect src{sl, st, sr, sb}, dst{dx0, dy0, dx1, dy1};
    if (skipBuffer && hl.hasBuffer && hl.shownValid) {
        if (acquireFd >= 0) close(acquireFd);
    } else {
        ASurfaceTransaction_setBuffer(t, hl.control, ahb, acquireFd);
        hl.hasBuffer = true;
        hl.shownValid = true;
        hl.shownSlot = pl.bufferSlot;
    }
    ASurfaceTransaction_setGeometry(t, hl.control, src, dst, pl.transform);
    ASurfaceTransaction_setBufferAlpha(t, hl.control, pl.alpha);
    ASurfaceTransaction_setBufferTransparency(
        t, hl.control,
        pl.blendMode == 1 ? ASURFACE_TRANSACTION_TRANSPARENCY_OPAQUE
                          : ASURFACE_TRANSACTION_TRANSPARENCY_TRANSLUCENT);
    ASurfaceTransaction_setVisibility(t, hl.control, ASURFACE_TRANSACTION_VISIBILITY_SHOW);
    return true;
}

void commitLayersRequest(int fd, const Message& m) {
    std::unique_lock l(mu);
    claimDisplayPeer(fd);
    // Backpressure first: the wait releases mu, so nothing below may be decided before it (an early present or a
    // surface change in between would otherwise be overwritten by this commit's older state).
    if (inFlightCommits >= 6) {
        ++bpWaits;
        commitCv.wait_for(l, std::chrono::milliseconds(50), [&] { return inFlightCommits < 6; });
    }
    auto pending = std::move(pendingLayers);
    pendingLayers.clear();

    uint32_t gw = m.data[0] ? m.data[0] : 1080;
    uint32_t gh = m.data[1] ? m.data[1] : 2400;
    guestW = int32_t(gw);
    guestH = int32_t(gh);

    for (const auto& [id, pl] : pending) {
        auto& hl = hostLayers[id];
        const LayerSnapshot previous = hl.snapshot;
        const bool hadSnapshot = hl.hasSnapshot;
        hl.snapshot = LayerSnapshot{
            .bufferSlot = pl.bufferSlot,
            .zOrder = pl.zOrder,
            .dstL = pl.dstL,
            .dstT = pl.dstT,
            .dstR = pl.dstR,
            .dstB = pl.dstB,
            .srcL = pl.srcL,
            .srcT = pl.srcT,
            .srcR = pl.srcR,
            .srcB = pl.srcB,
            .blendMode = pl.blendMode,
            .transform = pl.transform,
            .alpha = pl.alpha,
            .r = pl.r,
            .g = pl.g,
            .b = pl.b,
            .isSolidColor = pl.isSolidColor,
            .visible = pl.visible,
        };
        hl.hasSnapshot = true;
        // early present needs the layer's geometry unchanged over the last commits (no window animation, no resize)
        hl.stable = (hadSnapshot && sameGeometry(previous, hl.snapshot)) ? std::min(hl.stable + 1, 1000) : 0;
    }

    if (!surface || surfaceW <= 0 || surfaceH <= 0) {
        sendTo(fd, {.op = Op::Presented, .sequence = m.sequence});
        return;
    }

    auto [s, xOff, yOff] = fitGuest(surfaceW, surfaceH);

    ASurfaceTransaction* t = ASurfaceTransaction_create();
    if (clientSurface) {
        ASurfaceTransaction_setVisibility(t, clientSurface, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    }

    unsigned shownCount = 0;
    for (auto& [id, pl] : pending) {
        auto& hl = hostLayers[id];
        bool skip = false;
        char code = 0;
        if (!pl.isSolidColor && pl.visible) {
            const bool changed = pl.bufferUpdated || pl.bufferSlot != hl.lastCommitSlot;
            const size_t before = hl.early.size();
            skip = rhearly::skipCommitBuffer(hl.early, pl.bufferSlot, changed, pl.dirtyProto, pl.bufferUpdated,
                                             hl.shownValid && hl.hasBuffer && hl.control);
            if (skip) ++(hl.early.size() != before ? es.staleSkips : es.keptSkips);
            if (changed) code = skip ? 'e' : 'n';
            hl.lastCommitSlot = pl.bufferSlot;
        }
        hl.dirtyProto = pl.dirtyProto;
        if (code && traceEnabled) {
            BufKey k;
            if (auto kit = hl.keys.find(pl.bufferSlot); kit != hl.keys.end()) k = kit->second;
            traceRow("L,%llu,%llu,%u,%llu,%llu,%c\n", (unsigned long long)m.sequence, (unsigned long long)id,
                     pl.bufferSlot, (unsigned long long)k.dev, (unsigned long long)k.ino, code);
        }
        if (applyHostLayerLocked(t, hl, hl.snapshot, s, xOff, yOff, pl.acquire.take(), skip)) {
            ++shownCount;
        }
    }

    if (m.timeNs > 0) {
        frameSendNs[m.sequence] = m.timeNs;
        while (frameSendNs.size() > 512) frameSendNs.erase(frameSendNs.begin());
    }
    ++inFlightCommits;
    maxInFlight = std::max(maxInFlight, inFlightCommits);
    lastCommitNs = clockNs();
    activityFrame(lastCommitNs);
    wakeVsyncLocked();
    if (!highRefreshVoted) {
        ASurfaceTransaction_setFrameRateWithChangeStrategy(
            t, surface, 120.0f,
            ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT,
            ANATIVEWINDOW_CHANGE_FRAME_RATE_ALWAYS);
        highRefreshVoted = true;
        LOGI("frame_rate_vote=120Hz");
    }
    ASurfaceTransaction_setOnComplete(t, new Done{m.sequence, fd, commitGeneration, false}, onComplete);
    int64_t nowApplyNs = clockNs();
    frameApplyNs[m.sequence] = nowApplyNs;
    while (frameApplyNs.size() > 512) frameApplyNs.erase(frameApplyNs.begin());
    if (lastHostVsyncNs > 0 && nowApplyNs >= lastHostVsyncNs) {
        double phMs = double(nowApplyNs - lastHostVsyncNs) / 1e6;
        if (phMs < 50.0) {
            frameApplyPhaseMs[m.sequence] = phMs;
            while (frameApplyPhaseMs.size() > 512) frameApplyPhaseMs.erase(frameApplyPhaseMs.begin());
        }
    }
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
    traceRow("C,%llu,%lld,%lld\n", (unsigned long long)m.sequence, (long long)m.timeNs, (long long)nowApplyNs);
    sendTo(fd, {.op = Op::Presented, .sequence = m.sequence});
    if (++layerFrames <= 20 || layerFrames % 300 == 0) {
        LOGI("commitLayers #%llu (seq=%llu, updates=%zu, shown=%u, guest=%dx%d)",
             (unsigned long long)layerFrames, (unsigned long long)m.sequence,
             pending.size(), shownCount, guestW, guestH);
    }
}

// early present. A guest producer (Turnip, QueueSignalReleaseImageANDROID) queued a buffer: show it on
// its host layer now instead of after the guest SurfaceFlinger's deadline (~11-13 ms later on the Tab, s6/s7). Comes
// on the producer's own socket: never claims the display peer. Declines (and records why) whenever the presenter
// cannot be sure the guest would show this buffer on this layer unchanged; the guest commit then takes the old path.
void earlyBufferRequest(const Message& m, Fd acquire) {
    const int64_t recvNs = clockNs();
    const uint32_t mode = m.slot;
    const BufKey key{uint64_t(m.data[0]) | (uint64_t(m.data[1]) << 32), m.sequence};
    std::lock_guard l(mu);
    if (mode >= rhearly::kTrace && !traceEnabled) { traceEnabled = true; LOGI("frametrace: on (producer mode %u)", mode); }
    ++es.notifies;
    if (traceEnabled && acquire) {
        Fd copy(fcntl(acquire.get(), F_DUPFD_CLOEXEC, 0));
        if (copy) {
            if (pendingAcquires.size() >= 256) pendingAcquires.pop_front();
            pendingAcquires.push_back({m.timeNs, m.data[3], m.data[2], std::move(copy)});
        }
    }
    uint64_t layerId = 0;
    uint32_t slot = UINT32_MAX;
    const char* action = "trace";
    uint64_t seq = 0;
    auto owners = bufferOwners.find(key);
    if (owners == bufferOwners.end()) { action = "no_owner"; ++es.noOwner; }
    else if (owners->second.size() != 1) { action = "ambiguous"; ++es.ambiguous; }
    else {
        layerId = owners->second[0].first;
        slot = owners->second[0].second;
    }
    if (mode >= rhearly::kEarly && slot != UINT32_MAX) {
        auto hit = hostLayers.find(layerId);
        HostLayer* hl = hit == hostLayers.end() ? nullptr : &hit->second;
        AHardwareBuffer* ahb = nullptr;
        AHardwareBuffer* shown = nullptr;
        if (hl) {
            if (auto b = hl->buffers.find(slot); b != hl->buffers.end()) ahb = b->second;
            if (auto b = hl->buffers.find(hl->shownSlot); hl->shownValid && b != hl->buffers.end()) shown = b->second;
        }
        AHardwareBuffer_Desc dn{}, ds{};
        if (ahb) AHardwareBuffer_describe(ahb, &dn);
        if (shown) AHardwareBuffer_describe(shown, &ds);
        if (!surface || peer < 0 || !hl || !hl->control) { action = "no_surface"; ++es.noSurface; }
        else if (!ahb || !shown || !hl->hasSnapshot || !hl->snapshot.visible || hl->snapshot.isSolidColor || !hl->dirtyProto) {
            action = "not_ready"; ++es.notReady;
        } else if (hl->stable < 2) { action = "unstable"; ++es.unstable; }
        else if (hl->shownSlot == slot) { action = "shown"; ++es.alreadyShown; }
        else if (dn.width != ds.width || dn.height != ds.height || dn.format != ds.format) { action = "dims"; ++es.dims; }
        else {
            seq = kEarlySeqBit | ++earlySeq;
            ASurfaceTransaction* t = ASurfaceTransaction_create();
            ASurfaceTransaction_setBuffer(t, hl->control, ahb, acquire.take());
            action = "early";
            if (mode >= rhearly::kEarlyPaced && lastPresentSignalNs > 0 && recvNs - lastPresentSignalNs < 1000000000LL) {
                const int64_t marginNs = m.data[5] ? int64_t(m.data[5]) * 1000 : 1500000;
                const int64_t target = rhearly::pacedTarget(hl->pace, recvNs, lastPresentSignalNs, hostPeriodNs, marginNs);
                ASurfaceTransaction_setDesiredPresentTime(t, target - hostPeriodNs / 2);
                action = "paced";
                ++es.paced;
            }
            ASurfaceTransaction_setOnComplete(t, new Done{seq, peer, commitGeneration, false, TxKind::Early}, onComplete);
            const int64_t applyNs = clockNs();
            ASurfaceTransaction_apply(t);
            ASurfaceTransaction_delete(t);
            hl->shownSlot = slot;
            hl->shownValid = true;
            ++es.applied;
            if (m.timeNs > 0) {
                earlyNotifyNs[seq] = m.timeNs;
                while (earlyNotifyNs.size() > 512) earlyNotifyNs.erase(earlyNotifyNs.begin());
                if (es.notifyToApplyMs.size() < 4096) es.notifyToApplyMs.push_back(double(applyNs - m.timeNs) / 1e6);
            }
            earlyApplyNs[seq] = applyNs;
            while (earlyApplyNs.size() > 512) earlyApplyNs.erase(earlyApplyNs.begin());
        }
        if (hl) rhearly::push(hl->early, {slot, seq != 0});
    }
    if (traceEnabled) {
        traceRow("N,%lld,%lld,%u,%u,%u,%llu,%llu,%llu,%d,%s,%llu\n", (long long)recvNs, (long long)m.timeNs, m.data[3],
                 m.data[4], m.data[2], (unsigned long long)key.dev, (unsigned long long)key.ino,
                 (unsigned long long)layerId, slot == UINT32_MAX ? -1 : int(slot), action,
                 (unsigned long long)(seq & ~kEarlySeqBit));
    }
    if (es.notifies <= 3 || es.notifies % 1200 == 0) {
        LOGI("early_present mode=%u notifies=%llu applied=%llu paced=%llu no_owner=%llu ambiguous=%llu not_ready=%llu "
             "unstable=%llu shown=%llu dims=%llu no_surface=%llu stale_skips=%llu kept_skips=%llu (last: %s)",
             mode, (unsigned long long)es.notifies, (unsigned long long)es.applied, (unsigned long long)es.paced,
             (unsigned long long)es.noOwner, (unsigned long long)es.ambiguous, (unsigned long long)es.notReady,
             (unsigned long long)es.unstable, (unsigned long long)es.alreadyShown, (unsigned long long)es.dims,
             (unsigned long long)es.noSurface, (unsigned long long)es.staleSkips, (unsigned long long)es.keptSkips,
             action);
    }
}

void importBufferRequest(int fd, const Message& m) {
    AHardwareBuffer_Desc wireDesc{};
    std::vector<Fd> fds;
    std::vector<int32_t> ints;
    if (!recvNativeBuffer(fd, wireDesc, fds, ints)) {
        shutdown(fd, SHUT_RDWR);
        return;
    }

    int status = 0;
    int32_t ahbRc = 0;
    uint32_t hostStride = 0;
    uint32_t passedMask = 0;
    uint32_t eglError = 0;
    int32_t vkResult = 0;
    uint32_t presentStatus = 0;
    Fd presentFence;

    AHardwareBuffer* ahb = importRawHandle(wireDesc, fds, ints, ahbRc);
    if (!ahb) {
        status = ahbRc ? ahbRc : -EIO;
    } else {
        AHardwareBuffer_Desc hostDesc{};
        AHardwareBuffer_describe(ahb, &hostDesc);
        hostStride = hostDesc.stride;

        HostGpuImporter::CheckRequest check{
            .buffer = ahb,
            .desc = hostDesc,
            .apiMask = m.slot,
        };
        HostGpuImporter::get().run(check);
        passedMask = check.passedMask;
        eglError = check.eglError;
        vkResult = check.vkResult;

        if (m.slot & kImportPresent) {
            presentStatus = presentImportedBuffer(ahb, hostDesc, presentFence);
            if (presentStatus != 0) passedMask |= kImportPresent;
        }
        uint32_t required = m.slot & (kImportEgl | kImportVulkan | kImportPresent);
        if ((passedMask & required) != required) status = -EIO;
        AHardwareBuffer_release(ahb);
    }

    LOGI("ImportBuffer seq=%llu %ux%u fmt=%u mask=%#x passed=%#x ahbRc=%d eglErr=%#x vkRes=%d present=%u fence=%d",
         (unsigned long long)m.sequence, wireDesc.width, wireDesc.height, wireDesc.format,
         m.slot, passedMask, ahbRc, eglError, vkResult, presentStatus, presentFence.get());

    Message reply{
        .op = Op::ImportReply,
        .slot = passedMask,
        .sequence = m.sequence,
        .data = {
            uint32_t(status),
            eglError,
            uint32_t(vkResult),
            presentStatus,
            uint32_t(ahbRc),
            hostStride,
        },
    };
    std::lock_guard l(mu);
    if (!sendPacket(fd, reply, presentFence.get())) {
        shutdown(fd, SHUT_RDWR);
    }
}

void serve(int fd) {
    for (;;) {
        Message m; Fd fence;
        if (receivePacket(fd, m, fence, true) != Receive::Ok) break;
        if (m.op == Op::Allocate && !fence) allocate(fd, m);
        else if ((m.op == Op::AllocateBuffer || m.op == Op::CheckBuffer) && !fence) bufferRequest(fd, m);
        else if (m.op == Op::ImportBuffer && !fence) importBufferRequest(fd, m);
        else if (m.op == Op::ResetDisplay && !fence) { std::lock_guard l(mu); claimDisplayPeer(fd); releaseHostLayersLocked(); for (auto& s : slots) { if (s) AHardwareBuffer_release(s); s = nullptr; } }
        else if (m.op == Op::LayerBuffer && !fence) layerBufferRequest(fd, m);
        else if (m.op == Op::LayerState) layerStateUpdate(fd, m, std::move(fence));
        else if (m.op == Op::LayerDestroy && !fence) layerDestroyRequest(fd, m);
        else if (m.op == Op::CommitLayers && !fence) commitLayersRequest(fd, m);
        else if (m.op == Op::Submit) submit(fd, m, std::move(fence));
        else if (m.op == Op::EarlyBuffer) earlyBufferRequest(m, std::move(fence));   // producer socket: no peer claim
        else if (m.op == Op::Subscribe && !fence) {
            std::lock_guard l(mu);
            claimDisplayPeer(fd);
            subscribed = m.data[0] != 0;
            if (subscribed) wakeVsyncLocked();
        }
    }
}

void listenLoop(std::string name) {
    Fd ls(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0));
    sockaddr_un a{}; a.sun_family = AF_UNIX; memcpy(a.sun_path + 1, name.data(), std::min(name.size(), sizeof a.sun_path - 2));
    socklen_t len = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + std::min(name.size(), sizeof a.sun_path - 2));
    if (!ls || bind(ls.get(), reinterpret_cast<sockaddr*>(&a), len) || listen(ls.get(), 8)) { LOGE("listen @%s: %s", name.c_str(), strerror(errno)); return; }
    LOGI("listening on @%s", name.c_str());
    for (;;) {
        int c = accept4(ls.get(), nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) { if (errno == EINTR) continue; LOGE("accept: %s", strerror(errno)); return; }
        ucred credentials{};
        socklen_t size = sizeof(credentials);
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &credentials, &size) || credentials.uid != getuid()) {
            close(c);
            continue;
        }
        std::thread([c, pid = credentials.pid] {
            LOGI("guest client connected pid=%d fd=%d", pid, c);
            serve(c);
            {
                std::lock_guard l(mu);
                if (peer == c) {
                    tracePresentFences();
                    logPerfSummaryLocked("final");
                    peer = -1;
                    subscribed = false;
                    releaseHostLayersLocked();
                }
            }
            close(c);
            LOGI("guest client disconnected pid=%d fd=%d", pid, c);
        }).detach();
    }
}

// Signal time of a signaled sync_file (latest point), 0 while pending.
uint64_t fenceSignalNs(int fd) {
    pollfd p{fd, POLLIN, 0};
    if (poll(&p, 1, 0) <= 0) return 0;
    uint64_t ns = 0;
    if (auto* info = sync_file_info(fd)) {
        if (info->status == 1) {
            const auto* points = sync_get_fence_info(info);
            for (uint32_t i = 0; i < info->num_fences; ++i) ns = std::max(ns, uint64_t(points[i].timestamp_ns));
        }
        sync_file_info_free(info);
    }
    return ns;
}

void tracePresentFences() {
    traceFlushLocked(false);
    for (auto it = pendingAcquires.begin(); it != pendingAcquires.end();) {
        uint64_t ns = fenceSignalNs(it->fd.get());
        if (!ns) { ++it; continue; }
        traceRow("G,%lld,%u,%u,%llu\n", (long long)it->notifyNs, it->pid, it->frame, (unsigned long long)ns);
        it = pendingAcquires.erase(it);
    }
    for (auto it = frameFences.begin(); it != frameFences.end();) {
        pollfd fence{it->fd.get(), POLLIN, 0};
        if (poll(&fence, 1, 0) <= 0) { ++it; continue; }
        if (auto* info = sync_file_info(fence.fd)) {
            uint64_t signalNs = 0;
            if (info->status == 1) {
                const auto* points = sync_get_fence_info(info);
                for (uint32_t i = 0; i < info->num_fences; ++i) signalNs = std::max(signalNs, uint64_t(points[i].timestamp_ns));
            }
            sync_file_info_free(info);
            if (signalNs && int64_t(signalNs) > lastPresentSignalNs) lastPresentSignalNs = int64_t(signalNs);
            if (traceEnabled) {
                const auto& applies = it->kind == TxKind::Early ? earlyApplyNs : frameApplyNs;
                auto ap = applies.find(it->seq);
                traceRow("T,%llu,%c,%lld,%llu\n", (unsigned long long)(it->seq & ~kEarlySeqBit),
                         it->kind == TxKind::Early ? 'E' : 'C', (long long)(ap != applies.end() ? ap->second : 0),
                         (unsigned long long)signalNs);
            }
            if (signalNs && it->kind == TxKind::Early) {
                if (auto en = earlyNotifyNs.find(it->seq); en != earlyNotifyNs.end()) {
                    if (es.notifyToPresentMs.size() < 4096) es.notifyToPresentMs.push_back(double(int64_t(signalNs) - en->second) / 1e6);
                    earlyNotifyNs.erase(en);
                }
                if (es.lastEarlyPresentNs && int64_t(signalNs) > es.lastEarlyPresentNs && es.presentDtMs.size() < 4096) {
                    double dt = double(int64_t(signalNs) - es.lastEarlyPresentNs) / 1e6;
                    if (dt < 50.0) es.presentDtMs.push_back(dt);
                }
                es.lastEarlyPresentNs = int64_t(signalNs);
            }   // then the shared bookkeeping below: touch_to_present takes the next fence of either kind
            if (signalNs) {
                if (!firstFrameSignalNs) {
                    firstFrameSignalNs = int64_t(signalNs);
                    double launchMs = appPresenterStartNs > 0
                                          ? double(int64_t(signalNs) - appPresenterStartNs) / 1e6
                                          : 0.0;
                    LOGI("first_frame signal_ns=%llu launch_to_first_ms=%.2f",
                         (unsigned long long)signalNs, launchMs);
                }
                lastFrameSignalNs = int64_t(signalNs);
                if (lastPendingInputNs > 0 && int64_t(signalNs) >= lastPendingInputNs) {
                    const auto send = frameSendNs.find(it->seq);
                    const auto apply = frameApplyNs.find(it->seq);
                    LOGI("touch_to_present_ms=%.2f (signal_ns=%llu) event_ns=%lld seq=%llu submit_ns=%lld apply_ns=%lld",
                         double(int64_t(signalNs) - lastPendingInputNs) / 1e6,
                         (unsigned long long)signalNs, (long long)lastPendingTouchEventNs,
                         (unsigned long long)it->seq,
                         (long long)(send != frameSendNs.end() ? send->second : 0),
                         (long long)(apply != frameApplyNs.end() ? apply->second : 0));
                    lastPendingInputNs = 0;
                    lastPendingTouchEventNs = 0;
                }
                auto sit = frameSendNs.find(it->seq);
                auto ait = frameApplyNs.find(it->seq);
                auto pit = frameApplyPhaseMs.find(it->seq);
                double applyMs = (ait != frameApplyNs.end() && int64_t(signalNs) >= ait->second)
                                     ? double(int64_t(signalNs) - ait->second) / 1e6
                                     : 0.0;
                double phaseMs = (pit != frameApplyPhaseMs.end()) ? pit->second : -1.0;
                if (sit != frameSendNs.end() && int64_t(signalNs) >= sit->second) {
                    double latMs = double(int64_t(signalNs) - sit->second) / 1e6;
                    frameLatenciesMs.push_back(latMs);
                    windowSamples.push_back({int64_t(signalNs), latMs, applyMs, phaseMs});
                    if (frameLatenciesMs.size() == 4) steadyImportsStart = totalLayerImports;
                    if (frameLatenciesMs.size() >= 4 &&
                        int64_t(signalNs) <= firstFrameSignalNs + 12000000000LL) {
                        steadyLatenciesMs.push_back(latMs);
                    }
                }
                if (tracedFrames < kTraceFrames) {
                    LOGI("frame seq %llu actual present ns %llu", (unsigned long long)it->seq, (unsigned long long)signalNs);
                }
                ++tracedFrames;
                int64_t now = clockNs();
                if (!windowSamples.empty() && (lastWindowLogNs == 0 || now - lastWindowLogNs >= 2000000000LL)) {
                    if (lastWindowLogNs == 0) {
                        lastWindowLogNs = now;
                    } else {
                        std::vector<double> wv, av, dtv, pv;
                        wv.reserve(windowSamples.size());
                        av.reserve(windowSamples.size());
                        pv.reserve(windowSamples.size());
                        size_t le95Count = 0;
                        for (size_t wi = 0; wi < windowSamples.size(); ++wi) {
                            wv.push_back(windowSamples[wi].latMs);
                            if (windowSamples[wi].applyMs > 0.0) av.push_back(windowSamples[wi].applyMs);
                            if (windowSamples[wi].phaseMs >= 0.0) pv.push_back(windowSamples[wi].phaseMs);
                            if (wi > 0) {
                                double dt = double(windowSamples[wi].signalNs - windowSamples[wi - 1].signalNs) / 1e6;
                                if (dt > 0.0 && dt < 50.0) {
                                    dtv.push_back(dt);
                                    if (dt <= 9.5) ++le95Count;
                                }
                            }
                        }
                        auto qpct = [](std::vector<double>& v, int pct) -> double {
                            if (v.empty()) return 0.0;
                            std::sort(v.begin(), v.end());
                            size_t n = v.size();
                            if (pct == 50) return (n % 2) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
                            return v[std::min(n - 1, (n * size_t(pct)) / 100)];
                        };
                        size_t wn = wv.size();
                        double wMed = qpct(wv, 50);
                        double wP95 = qpct(wv, 95);
                        double wMax = wv.back();
                        double wSpanS = wn >= 2 ? double(windowSamples.back().signalNs - windowSamples.front().signalNs) / 1e9 : 0.0;
                        double fps = (wSpanS > 0.05) ? double(wn - 1) / wSpanS : 0.0;
                        LOGI("perf_window n=%zu span_s=%.3f fps=%.2f med_ms=%.3f p95_ms=%.3f max_ms=%.3f",
                             wn, wSpanS, fps, wMed, wP95, wMax);
                        double dtMed = qpct(dtv, 50), dtP95 = qpct(dtv, 95);
                        double appP10 = qpct(av, 10), appMed = qpct(av, 50), appP95 = qpct(av, 95);
                        double phMed = qpct(pv, 50);
                        double vsMed = qpct(hostVsyncDtsMs, 50);
                        double le95Pct = dtv.empty() ? 0.0 : (100.0 * double(le95Count) / double(dtv.size()));
                        LOGI("perf_pacing n=%zu dt_med_ms=%.3f dt_p95_ms=%.3f le95_pct=%.1f apply_med_ms=%.3f apply_p10_ms=%.3f apply_p95_ms=%.3f phase_ms=%.3f vsync_med_ms=%.3f inflight_max=%d bp_waits=%llu",
                             dtv.size(), dtMed, dtP95, le95Pct, appMed, appP10, appP95, phMed, vsMed, maxInFlight, (unsigned long long)bpWaits);
                        if (!es.presentDtMs.empty() || !es.notifyToPresentMs.empty()) {
                            size_t le = 0;
                            for (double d : es.presentDtMs) le += d <= 9.5;
                            LOGI("perf_early n=%zu dt_med_ms=%.3f dt_p95_ms=%.3f le95_pct=%.1f notify_present_med_ms=%.3f "
                                 "notify_present_p95_ms=%.3f notify_apply_med_ms=%.3f applied=%llu paced=%llu notifies=%llu",
                                 es.presentDtMs.size(), qpct(es.presentDtMs, 50), qpct(es.presentDtMs, 95),
                                 es.presentDtMs.empty() ? 0.0 : 100.0 * double(le) / double(es.presentDtMs.size()),
                                 qpct(es.notifyToPresentMs, 50), qpct(es.notifyToPresentMs, 95), qpct(es.notifyToApplyMs, 50),
                                 (unsigned long long)es.applied, (unsigned long long)es.paced, (unsigned long long)es.notifies);
                            es.presentDtMs.clear(); es.notifyToPresentMs.clear(); es.notifyToApplyMs.clear();
                        }
                        maxInFlight = inFlightCommits;
                        hostVsyncDtsMs.clear();
                        windowSamples.clear();
                        lastWindowLogNs = now;
                    }
                }
                if (frameLatenciesMs.size() >= 30 && now - lastPerfLogNs >= 2000000000LL) {
                    lastPerfLogNs = now;
                    logPerfSummaryLocked("live");
                }
            }
        }
        it = frameFences.erase(it);
    }
}

void frame(int64_t frameTimeNanos, void*) {
    static uint64_t ticks = 0;
    bool repost = false;
    {
        std::lock_guard l(mu);
        vsyncCallbackPosted = false;
        int64_t now = clockNs();
        bool idleTimeout = (lastActivityNs > 0 && (now - lastActivityNs) > kVsyncIdleNs);
        bool keepActive = subscribed && peer >= 0 && !idleTimeout;
        if (keepActive) {
            if (highRefreshVoted && lastHostVsyncNs > 0 && frameTimeNanos > lastHostVsyncNs) {
                double vdt = double(frameTimeNanos - lastHostVsyncNs) / 1e6;
                if (vdt < 50.0 && hostVsyncDtsMs.size() < 512) hostVsyncDtsMs.push_back(vdt);
                // single-period intervals refine the pacing guard's period (8.333 ms at 120 Hz, 16.667 at 60 Hz)
                int64_t dt = frameTimeNanos - lastHostVsyncNs;
                if (dt > hostPeriodNs * 3 / 4 && dt < hostPeriodNs * 5 / 4) hostPeriodNs = (hostPeriodNs * 15 + dt) / 16;
            }
            lastHostVsyncNs = frameTimeNanos;
            int64_t guestVsyncNs = frameTimeNanos - kVsyncAdvanceNs;
            sendTo(peer, {.op = Op::Vsync, .timeNs = guestVsyncNs});
            if (++ticks == 1 || ticks % 3600 == 0) LOGI("vsync %llu sent", (unsigned long long)ticks);
            repost = true;
            vsyncCallbackPosted = true;
        } else {
            lastHostVsyncNs = 0;
            if (subscribed && peer >= 0 && idleTimeout) {
                LOGI("vsync_idle_pause (idle > 2.0s)");
            }
        }
        tracePresentFences();
        if (highRefreshVoted && surface && lastCommitNs > 0 && (now - lastCommitNs) > kIdleDropNs) {
            ASurfaceTransaction* t = ASurfaceTransaction_create();
            ASurfaceTransaction_setFrameRateWithChangeStrategy(
                t, surface, 0.0f,
                ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT,
                ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS);
            ASurfaceTransaction_apply(t);
            ASurfaceTransaction_delete(t);
            highRefreshVoted = false;
            LOGI("frame_rate_vote=0 (idle drop)");
        }
    }
    if (repost) {
        AChoreographer_postFrameCallback64(AChoreographer_getInstance(), frame, nullptr);
    }
}

void vsyncLoop() {
    ALooper* looper = ALooper_prepare(0);
    AChoreographer* c = AChoreographer_getInstance();
    if (!c) { LOGE("no choreographer on the vsync thread"); return; }
    {
        std::lock_guard l(mu);
        vsyncLooper = looper;
        vsyncCallbackPosted = true;
        lastActivityNs = clockNs();
        AChoreographer_postFrameCallback64(c, frame, nullptr);
    }
    LOGI("host vsync thread ready");
    for (;;) {
        int r = ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
        if (r == ALOOPER_POLL_WAKE) {
            bool needPost = false;
            {
                std::lock_guard l(mu);
                vsyncWakeRequested = false;
                if (!vsyncCallbackPosted && subscribed && peer >= 0) {
                    vsyncCallbackPosted = true;
                    needPost = true;
                }
            }
            if (needPost) {
                LOGI("vsync_idle_resume");
                AChoreographer_postFrameCallback64(c, frame, nullptr);
            }
        }
    }
}

void setPresentSurface(JNIEnv* env, jobject jsurface, jint w, jint h) {
    std::lock_guard l(mu);
    if (clientSurface || surface || !hostLayers.empty()) {
        ASurfaceTransaction* t = ASurfaceTransaction_create();
        for (auto& [id, hl] : hostLayers) {
            if (hl.control) ASurfaceTransaction_reparent(t, hl.control, nullptr);
        }
        if (clientSurface) ASurfaceTransaction_reparent(t, clientSurface, nullptr);
        if (surface) ASurfaceTransaction_reparent(t, surface, nullptr);
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
        for (auto& [id, hl] : hostLayers) {
            if (hl.control) { ASurfaceControl_release(hl.control); hl.control = nullptr; }
        }
        if (clientSurface) { ASurfaceControl_release(clientSurface); clientSurface = nullptr; }
        if (surface) { ASurfaceControl_release(surface); surface = nullptr; }
    }
    if (!jsurface) return;
    ANativeWindow* win = ANativeWindow_fromSurface(env, jsurface);
    if (win) {
        surface = ASurfaceControl_createFromWindow(win, "rehost-display");
        ANativeWindow_release(win);
        if (surface) clientSurface = ASurfaceControl_create(surface, "rehost-client");
    }
    surfaceW = w; surfaceH = h;
    highRefreshVoted = false;
    lastCommitNs = 0;
    if (surface && clientSurface) wakeVsyncLocked();
    LOGI("window %dx%d (%s)", w, h, (surface && clientSurface) ? "child surface ready" : "no surface control");
    if (surface && w > 0 && h > 0 && guestW > 0 && guestH > 0 && !hostLayers.empty()) {
        auto [s, xOff, yOff] = fitGuest(w, h);
        ASurfaceTransaction* t = ASurfaceTransaction_create();
        if (clientSurface) {
            ASurfaceTransaction_setVisibility(t, clientSurface, ASURFACE_TRANSACTION_VISIBILITY_HIDE);
        }
        unsigned restored = 0;
        for (auto& [id, hl] : hostLayers) {
            if (!hl.hasSnapshot) continue;
            if (applyHostLayerLocked(t, hl, hl.snapshot, s, xOff, yOff, -1)) {
                ++restored;
            }
        }
        ASurfaceTransaction_apply(t);
        ASurfaceTransaction_delete(t);
        LOGI("restored %u cached hostLayers after surfaceCreated (%dx%d)", restored, w, h);
    }
}
}  // namespace

extern "C" JNIEXPORT void JNICALL Java_dev_iml1s_googlebook_rehost_Main_presentStart(JNIEnv* env, jclass, jstring jname) {
    static bool started = false; if (started) return; started = true;
    const char* n = env->GetStringUTFChars(jname, nullptr); std::string name(n); env->ReleaseStringUTFChars(jname, n);
    {
        // the frame trace goes to the host app's files/slot-out (pulled per boot by tab_s9_run.py)
        std::lock_guard l(mu);
        std::string pkg = name.size() > 8 && name.ends_with(".present") ? name.substr(0, name.size() - 8) : name;
        traceDir = "/data/data/" + pkg + "/files/slot-out";
        touchLog = access(("/data/data/" + pkg + "/files/touch-log").c_str(), F_OK) == 0;
    }
    std::thread(listenLoop, name).detach();
    std::thread(vsyncLoop).detach();
}

extern "C" JNIEXPORT void JNICALL Java_dev_iml1s_googlebook_rehost_Main_presentSurface(JNIEnv* env, jclass, jobject jsurface, jint w, jint h) {
    setPresentSurface(env, jsurface, w, h);
}

extern "C" JNIEXPORT jboolean JNICALL Java_dev_iml1s_googlebook_rehost_Main_presentMotion(
    JNIEnv*, jclass, jlong time, jint action, jint source, jint pointer, jint buttons,
    jfloat x, jfloat y, jfloat pressure) {
    constexpr int down = 0, up = 1, move = 2, cancel = 3;
    const int64_t receivedNs = (action == down || action == up) ? clockNs() : 0;
    std::lock_guard l(mu);
    if (peer < 0 || !surface || surfaceW <= 0 || surfaceH <= 0 || guestW <= 0 || guestH <= 0) return false;
    auto [scale, left, top] = fitGuest(surfaceW, surfaceH);
    float gx = (x - left) / scale, gy = (y - top) / scale;
    if (action == down) {
        touchActive = false;
        if (gx < 0 || gy < 0 || gx >= guestW || gy >= guestH) return false;
    } else if (!touchActive) {
        return false;
    }
    // Once a gesture starts, retain every pointer record, including pointers that leave the image.
    gx = std::clamp(gx, 0.0f, float(guestW - 1));
    gy = std::clamp(gy, 0.0f, float(guestH - 1));
    Message m{.op = Op::Motion, .timeNs = time * 1000000LL,
              .data = {uint32_t(action), uint32_t(source), uint32_t(pointer), uint32_t(buttons)},
              .coords = {gx, gy, pressure}};
    const int64_t sendNs = receivedNs ? clockNs() : 0;
    bool sent = sendPacket(peer, m);
    if (action == down) touchActive = sent;
    const int pointerIndex = (pointer >> 8) & 0xff;
    const int pointerCount = (pointer >> 16) & 0xff;
    if (action == up || (action == cancel && pointerIndex + 1 >= pointerCount)) touchActive = false;
    if (sent && (action == down || action == up || (action == move && lastPendingInputNs == 0))) {
        lastPendingInputNs = clockNs();
        lastPendingTouchEventNs = m.timeNs;
    }
    if (sent) {
        wakeVsyncLocked();
        activityInput(clockNs());
    }
    const auto pos = [](float v) { return touchLog ? v : 0.0f; };
    if (receivedNs) LOGI("motion action %d host %.1f,%.1f -> guest %.1f,%.1f (%s) event_ns=%lld recv_ns=%lld send_ns=%lld",
                         action, pos(x), pos(y), pos(gx), pos(gy), sent ? "sent" : "dropped",
                         (long long)m.timeNs, (long long)receivedNs, (long long)sendNs);
    return sent;
}
