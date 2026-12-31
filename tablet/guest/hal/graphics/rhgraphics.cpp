// rh-graphics: the rehost boundary's ONE graphics service: android.hardware.graphics.composer3 (V3) IComposer/default
// and android.hardware.graphics.allocator (V2) IAllocator/default in one process, sharing the presentation bridge.
//  - Allocator: composer client targets (COMPOSER_CLIENT_TARGET usage) are host AHardwareBuffers from the host app's
//    presenter; every other buffer comes from the host AHardwareBuffer allocator on the Tab/S21+ or gralloc1 on Note9.
//  - Composer: one internal display (RH_DISPLAY="WxH@Hz"). On AHB/Tab/S21+ with connected host presenter, buffer and
//    solid-color layers remain Composition::DEVICE / SOLID_COLOR and are imported & composited natively on the host
//    via Bridge (AHardwareBuffer_createFromHandle + child ASurfaceControl transactions), avoiding broken guest EGL/Vk
//    AHB imports in RenderEngine. Falls back to CLIENT composition when RH_FORCE_CLIENT_COMP=1 or headless.
#include "bridge.h"
#include "../gralloc/g1.h"
#include "../../../present/native/buffer_registry.h"
#include <aidl/android/hardware/graphics/allocator/AllocationError.h>
#include <aidl/android/hardware/graphics/allocator/BnAllocator.h>
#include <aidl/android/hardware/graphics/common/BufferUsage.h>
#include <aidl/android/hardware/graphics/composer3/BnComposer.h>
#include <aidl/android/hardware/graphics/composer3/BnComposerClient.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <map>
#include <mutex>
#include <optional>
#include <linux/sync_file.h>
#include <sys/ioctl.h>
#include <sys/system_properties.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <utility>

using namespace aidl::android::hardware::graphics::composer3;
namespace common = aidl::android::hardware::graphics::common;
namespace alloc = aidl::android::hardware::graphics::allocator;
using aidl::android::hardware::common::NativeHandle;
using ndk::ScopedAStatus;
using rhgraphics::Bridge;
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhGraphics", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RhGraphics", __VA_ARGS__)

static int W = 1920, H = 1080, HZ = 60;
// debug.rh.present_dirty=1, or debug.rh.early_present>=2 (early present needs it), tells the presenter
// which layers got a new buffer this frame, so it stops re-setting unchanged buffers on the host every frame.
static bool gDirtyCommits = false;
// Identity of an acquire fence for the dirty test: SurfaceFlinger hands every DEVICE layer its current buffer's fence
// on every frame, so an unchanged layer repeats a fence that signaled long ago (same signal time). A new frame in the
// same buffer (shared-buffer / front-buffer rendering) brings a new fence: unsignaled, or another signal time.
// Returns 0 when it cannot tell (no fence, ioctl refused); 1 = unsignaled; else the latest signal time.
static uint64_t fenceStamp(int fd) {
    if (fd < 0) return 0;
    sync_file_info info{};
    if (ioctl(fd, SYNC_IOC_FILE_INFO, &info) != 0 || info.num_fences == 0 || info.num_fences > 8) return 0;
    sync_fence_info fences[8]{};
    info.sync_fence_info = uint64_t(uintptr_t(fences));
    if (ioctl(fd, SYNC_IOC_FILE_INFO, &info) != 0) return 0;
    uint64_t stamp = 0;
    for (uint32_t i = 0; i < info.num_fences; ++i) {
        if (fences[i].status != 1) return 1;
        stamp = std::max(stamp, uint64_t(fences[i].timestamp_ns));
    }
    return stamp;
}
static int propInt(const char* name) {
    char v[PROP_VALUE_MAX] = {};
    return __system_property_get(name, v) > 0 ? atoi(v) : 0;
}
static int32_t period() { return 1000000000 / HZ; }
static int64_t nowNs() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec; }

static NativeHandle dupNativeHandle(const NativeHandle& h) {
    NativeHandle out;
    out.ints = h.ints;
    for (const auto& f : h.fds) {
        out.fds.emplace_back(fcntl(f.get(), F_DUPFD_CLOEXEC, 0));
    }
    return out;
}

class BufferRegistry {   // see buffer_registry.h: a buffer without a size is reported, never given another one's
  public:
    static BufferRegistry& get() {
        static BufferRegistry r;
        return r;
    }
    void record(const NativeHandle& h, const AHardwareBuffer_Desc& desc) {
        if (h.fds.empty() || !reg_.record(h.fds[0].get(), h.ints.data(), h.ints.size(), desc))
            LOGE("BufferRegistry: %ux%u buffer has no identity of its own (%zu fds, %zu ints)", desc.width, desc.height,
                 h.fds.size(), h.ints.size());
    }
    using Sizes = rhbuf::Registry<AHardwareBuffer_Desc>;
    std::optional<AHardwareBuffer_Desc> hold(const NativeHandle& h, Sizes::Hold* out) {
        if (h.fds.empty()) return std::nullopt;
        return reg_.hold(h.fds[0].get(), h.ints.data(), h.ints.size(), out);
    }

  private:
    Sizes reg_;
};

// ------------------------------------------------------------------------------------------------ allocator
static rh_g1_t g;
static std::mutex gmu;
static bool gHostBuffers = false;

class Allocator : public alloc::BnAllocator {
    const bool hostBuffers;
    static ScopedAStatus err(alloc::AllocationError e) { return ScopedAStatus::fromServiceSpecificError(int32_t(e)); }
    static alloc::AllocationError fromG1(int32_t e) {
        switch (e) { case 1: case 3: return alloc::AllocationError::BAD_DESCRIPTOR; case 7: return alloc::AllocationError::UNSUPPORTED; default: return alloc::AllocationError::NO_RESOURCES; }
    }
    static int32_t describe(const alloc::BufferDescriptorInfo& d, uint64_t* desc) {
        if (d.width <= 0 || d.height <= 0 || d.layerCount <= 0 || d.reservedSize != 0) return 3;
        int32_t r = g.createDescriptor(g.dev, desc); if (r) return r;
        uint64_t prod, cons; rh_g1_usage(uint64_t(d.usage), &prod, &cons);
        r = g.setDimensions(g.dev, *desc, d.width, d.height);
        if (!r) r = g.setFormat(g.dev, *desc, int32_t(d.format));
        if (!r) r = g.setProducerUsage(g.dev, *desc, prod);
        if (!r) r = g.setConsumerUsage(g.dev, *desc, cons);
        if (!r && g.setLayerCount) r = g.setLayerCount(g.dev, *desc, d.layerCount);
        if (r) g.destroyDescriptor(g.dev, *desc);
        return r;
    }
    static bool clientTarget(const alloc::BufferDescriptorInfo& d) {
        return (uint64_t(d.usage) & uint64_t(common::BufferUsage::COMPOSER_CLIENT_TARGET)) && d.width == W && d.height == H &&
               d.format == common::PixelFormat::RGBA_8888 && d.layerCount == 1;
    }
    static bool describeHostBuffer(const alloc::BufferDescriptorInfo& d, AHardwareBuffer_Desc& out) {
        if (d.width <= 0 || d.height <= 0 || d.layerCount <= 0 || d.reservedSize != 0 || !d.additionalOptions.empty()) {
            return false;
        }
        uint64_t usage = uint64_t(d.usage);
        static const bool linearRequested = []() {
            const char* e = getenv("RH_LINEAR_AHB");
            return e && strcmp(e, "1") == 0;
        }();
        if (linearRequested && (usage & uint64_t(common::BufferUsage::PROTECTED)) == 0) {
            usage |= AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
        }
        out = {.width = uint32_t(d.width), .height = uint32_t(d.height), .layers = uint32_t(d.layerCount),
               .format = uint32_t(d.format), .usage = usage};
        return true;
    }
    static ScopedAStatus allocateHost(AHardwareBuffer_Desc desc, int32_t count, alloc::AllocationResult* out) {
        alloc::AllocationResult result;
        for (int32_t i = 0; i < count; ++i) {
            NativeHandle handle;
            int32_t stride = 0;
            int status = Bridge::get().requestBuffer(desc, &handle, stride);
            if (status == -EINVAL || status == -ENOTSUP) return err(alloc::AllocationError::UNSUPPORTED);
            if (status || (i && result.stride != stride)) return err(alloc::AllocationError::NO_RESOURCES);
            result.stride = stride;
            AHardwareBuffer_Desc rec = desc;
            rec.stride = uint32_t(stride);
            BufferRegistry::get().record(handle, rec);
            result.buffers.push_back(std::move(handle));
        }
        *out = std::move(result);
        return ScopedAStatus::ok();
    }
  public:
    explicit Allocator(bool useHostBuffers) : hostBuffers(useHostBuffers) {}
    ScopedAStatus allocate(const std::vector<uint8_t>&, int32_t, alloc::AllocationResult*) override { return err(alloc::AllocationError::UNSUPPORTED); }
    ScopedAStatus allocate2(const alloc::BufferDescriptorInfo& d, int32_t count, alloc::AllocationResult* out) override {
        if (count <= 0 || count > 64) return err(alloc::AllocationError::BAD_DESCRIPTOR);
        AHardwareBuffer_Desc descAHB{};
        if (hostBuffers) {
            if (d.width <= 0 || d.height <= 0 || d.layerCount <= 0 || d.reservedSize != 0 || !d.additionalOptions.empty()) {
                return err(alloc::AllocationError::BAD_DESCRIPTOR);
            }
            uint64_t usage = uint64_t(d.usage);
            static const bool linearRequested = []() {
                const char* e = getenv("RH_LINEAR_AHB");
                return e && strcmp(e, "1") == 0;
            }();
            if (linearRequested && (usage & uint64_t(common::BufferUsage::PROTECTED)) == 0) {
                usage |= AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
            }
            descAHB = {.width = uint32_t(d.width), .height = uint32_t(d.height), .layers = uint32_t(d.layerCount),
                       .format = uint32_t(d.format), .usage = usage};
        }
        if (clientTarget(d)) {   // zero-copy path: the host presents exactly these buffers
            std::vector<NativeHandle> bufs; int32_t stride = 0;
            if (Bridge::get().allocate(unsigned(count), uint32_t(W), uint32_t(H), AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, bufs, stride)) {
                for (const auto& b : bufs) {
                    AHardwareBuffer_Desc ctDesc{
                        .width = uint32_t(W), .height = uint32_t(H), .layers = 1,
                        .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
                        .usage = uint64_t(d.usage), .stride = uint32_t(stride),
                    };
                    BufferRegistry::get().record(b, ctDesc);
                }
                out->stride = stride; out->buffers = std::move(bufs); return ScopedAStatus::ok();
            }
            if (hostBuffers) return err(alloc::AllocationError::NO_RESOURCES);
        }
        if (hostBuffers) return allocateHost(descAHB, count, out);
        std::lock_guard<std::mutex> l(gmu);
        uint64_t desc; int32_t r = describe(d, &desc);
        if (r) { LOGE("describe %dx%d fmt %d usage 0x%llx -> %d", d.width, d.height, int(d.format), (unsigned long long)d.usage, r); return err(fromG1(r)); }
        std::vector<buffer_handle_t> bufs(count, nullptr);
        std::vector<uint64_t> descs(count, desc);
        r = g.allocate(g.dev, count, descs.data(), bufs.data());
        g.destroyDescriptor(g.dev, desc);
        if (r) {
            LOGE("allocate %d x %dx%d fmt %d usage 0x%llx -> %d", count, d.width, d.height, int(d.format), (unsigned long long)d.usage, r);
            for (auto b : bufs) if (b) g.release(g.dev, b);
            return err(fromG1(r));
        }
        uint32_t stride = 0; g.getStride(g.dev, bufs[0], &stride);
        out->stride = int32_t(stride); out->buffers.clear();
        for (auto b : bufs) {
            NativeHandle nh;
            for (int i = 0; i < b->numFds; i++) nh.fds.emplace_back(dup(b->data[i]));
            nh.ints.assign(b->data + b->numFds, b->data + b->numFds + b->numInts);
            out->buffers.push_back(std::move(nh));
            g.release(g.dev, b);   // the client's dup'ed fds keep the memory alive
        }
        return ScopedAStatus::ok();
    }
    ScopedAStatus isSupported(const alloc::BufferDescriptorInfo& d, bool* out) override {
        if (hostBuffers) {
            if (d.width <= 0 || d.height <= 0 || d.layerCount <= 0 || d.reservedSize != 0 || !d.additionalOptions.empty()) {
                *out = false;
                return ScopedAStatus::ok();
            }
            AHardwareBuffer_Desc desc{.width = uint32_t(d.width), .height = uint32_t(d.height), .layers = uint32_t(d.layerCount),
                                      .format = uint32_t(d.format), .usage = uint64_t(d.usage)};
            int32_t unusedStride = 0;
            *out = Bridge::get().requestBuffer(desc, nullptr, unusedStride) == 0;
            return ScopedAStatus::ok();
        }
        std::lock_guard<std::mutex> l(gmu);
        uint64_t desc; *out = describe(d, &desc) == 0;
        if (*out) {   // the module only rejects some combinations at allocation time: try one
            buffer_handle_t b = nullptr; *out = g.allocate(g.dev, 1, &desc, &b) == 0;
            if (b) g.release(g.dev, b);
            g.destroyDescriptor(g.dev, desc);
        }
        return ScopedAStatus::ok();
    }
    ScopedAStatus getIMapperLibrarySuffix(std::string* out) override {
        *out = hostBuffers ? "rehosttab" : "rehost";
        return ScopedAStatus::ok();
    }
};

// ------------------------------------------------------------------------------------------------ composer
static ScopedAStatus unsupported() { return ScopedAStatus::fromServiceSpecificError(IComposerClient::EX_UNSUPPORTED); }
static ScopedAStatus badDisplay() { return ScopedAStatus::fromServiceSpecificError(IComposerClient::EX_BAD_DISPLAY); }
#define CHECK_DISPLAY(d) do { if ((d) != 0) return badDisplay(); } while (0)

class Client : public BnComposerClient {
    struct LayerSlot {
        NativeHandle handle;
        AHardwareBuffer_Desc desc{};
        BufferRegistry::Sizes::Hold hold;   // its size is not forgotten while the slot has it
        bool uploaded = false;
    };
    struct LayerState {
        Composition composition = Composition::DEVICE;
        std::map<int32_t, LayerSlot> slots;
        int32_t activeSlot = -1;
        bool hasBuffer = false;
        bool hasPreviousBuffer = false;
        bool bufferUpdatedThisFrame = false;
        // wire bit: a new handle or another slot. SurfaceFlinger re-sends the cached slot of every DEVICE
        // layer on every frame, so bufferUpdatedThisFrame (which drives release fences) is set for unchanged layers too.
        bool newBufferThisFrame = false;
        uint64_t lastFenceStamp = 0;
        bool isSolidColor = false;
        bool visible = true;
        int32_t zOrder = 0;
        int32_t dstL = 0, dstT = 0, dstR = 0, dstB = 0;
        int32_t srcL = 0, srcT = 0, srcR = 0, srcB = 0;
        int32_t visL = 0, visT = 0, visR = INT32_MAX, visB = INT32_MAX;   // bounding box of the visible region
        uint32_t blendMode = uint32_t(common::BlendMode::PREMULTIPLIED);
        uint32_t transform = uint32_t(common::Transform::NONE);
        float alpha = 1.0f;
        float r = 0.0f, g = 0.0f, b = 0.0f, a = 1.0f;
        ndk::ScopedFileDescriptor acquireFence;
    };

    struct VsyncState {
        std::mutex cbMu;
        std::shared_ptr<IComposerCallback> cb;
        std::atomic<bool> vsync{false};
        std::atomic<int64_t> hostVsync{0};
        std::mutex vsyncMu;
        std::condition_variable vsyncCv;
        int64_t pendingHostTs = 0;
        bool hasPendingHostTs = false;
        bool stop = false;
        void tick(int64_t ts) {
            std::shared_ptr<IComposerCallback> c;
            { std::lock_guard<std::mutex> l(cbMu); c = cb; }
            if (vsync && c) c->onVsync(0, ts, period());
        }
    };
    std::shared_ptr<VsyncState> vs_ = std::make_shared<VsyncState>();
    std::mutex mu;
    std::map<int64_t, LayerState> layers;
    int64_t nextLayer = 1;
    std::map<int32_t, std::optional<unsigned>> targets;   // SurfaceFlinger client-target slot -> bridge slot
    std::optional<unsigned> target;
    ndk::ScopedFileDescriptor targetFence;
    int32_t targetDataspace = 0;
    uint64_t presents = 0, batches = 0;

    static bool forceClientComposition() {
        static const bool force = []() {
            const char* e = getenv("RH_FORCE_CLIENT_COMP");
            return e && strcmp(e, "1") == 0;
        }();
        return force || !gHostBuffers || !Bridge::get().connected();
    }

  public:
    ~Client() override {
        {
            std::lock_guard<std::mutex> lk(vs_->vsyncMu);
            vs_->stop = true;
        }
        vs_->vsyncCv.notify_all();
    }
    ScopedAStatus registerCallback(const std::shared_ptr<IComposerCallback>& c) override {
        { std::lock_guard<std::mutex> l(vs_->cbMu); vs_->cb = c; }
        LOGI("hotplug display 0 connected (%dx%d@%d, presenter %s, deviceComp %d)",
             W, H, HZ, Bridge::get().connected() ? "connected" : "absent", !forceClientComposition());
        c->onHotplug(0, true);
        if (!Bridge::get().connected()) {
            std::thread([vs = vs_] {
                for (;;) {
                    {
                        std::unique_lock<std::mutex> lk(vs->vsyncMu);
                        vs->vsyncCv.wait(lk, [&] { return vs->stop || vs->vsync.load(); });
                        if (vs->stop) return;
                    }
                    int64_t next = nowNs();
                    while (!vs->stop && vs->vsync.load()) {
                        next += period();
                        int64_t d = next - nowNs();
                        if (d > 0) {
                            std::unique_lock<std::mutex> lk(vs->vsyncMu);
                            if (vs->vsyncCv.wait_for(lk, std::chrono::nanoseconds(d),
                                                     [&] { return vs->stop || !vs->vsync.load(); })) {
                                if (vs->stop) return;
                                break;
                            }
                        }
                        if (vs->vsync.load()) vs->tick(next);
                    }
                }
            }).detach();
        }
        std::thread([vs = vs_] {
            for (;;) {
                int64_t ts = 0;
                {
                    std::unique_lock<std::mutex> lk(vs->vsyncMu);
                    vs->vsyncCv.wait(lk, [&] { return vs->stop || vs->hasPendingHostTs; });
                    if (vs->stop) return;
                    ts = vs->pendingHostTs;
                    vs->hasPendingHostTs = false;
                }
                vs->tick(ts);
            }
        }).detach();
        return ScopedAStatus::ok();
    }
    ScopedAStatus createLayer(int64_t d, int32_t, int64_t* out) override {
        CHECK_DISPLAY(d);
        std::lock_guard<std::mutex> l(mu);
        *out = nextLayer++;
        layers[*out] = LayerState{};
        return ScopedAStatus::ok();
    }
    ScopedAStatus destroyLayer(int64_t d, int64_t layer) override {
        CHECK_DISPLAY(d);
        std::lock_guard<std::mutex> l(mu);
        layers.erase(layer);
        if (gHostBuffers && Bridge::get().connected()) Bridge::get().destroyLayer(uint64_t(layer));
        return ScopedAStatus::ok();
    }
    ScopedAStatus createVirtualDisplay(int32_t, int32_t, common::PixelFormat, int32_t, VirtualDisplay*) override { return ScopedAStatus::fromServiceSpecificError(IComposerClient::EX_NO_RESOURCES); }
    ScopedAStatus destroyVirtualDisplay(int64_t) override { return badDisplay(); }
    ScopedAStatus executeCommands(const std::vector<DisplayCommand>& cmds, std::vector<CommandResultPayload>* out) override {
        std::lock_guard<std::mutex> l(mu);
        if (++batches <= 5 || batches % 600 == 0) {
            size_t nl = 0; bool ct = false, pd = false, vd = false;
            for (const auto& c : cmds) { nl += c.layers.size(); ct |= bool(c.clientTarget); pd |= c.presentDisplay; vd |= c.validateDisplay || c.presentOrValidateDisplay; }
            LOGI("executeCommands %llu: %zu cmds, %zu layer cmds, clientTarget %d validate %d present %d", (unsigned long long)batches, cmds.size(), nl, ct, vd, pd);
        }
        for (const auto& c : cmds) {
            for (const auto& lc : c.layers) {
                auto& ls = layers[lc.layer];
                if (lc.composition) {
                    ls.composition = lc.composition->composition;
                    ls.isSolidColor = (ls.composition == Composition::SOLID_COLOR);
                }
                if (lc.bufferSlotsToClear) {
                    for (int32_t slot : *lc.bufferSlotsToClear) {
                        ls.slots.erase(slot);
                        if (ls.activeSlot == slot) {
                            ls.activeSlot = -1;
                            ls.hasBuffer = false;
                        }
                    }
                }
                if (lc.buffer) {
                    const auto& b = *lc.buffer;
                    if (b.handle) {
                        LayerSlot entry;
                        auto descOpt = BufferRegistry::get().hold(*b.handle, &entry.hold);
                        if (descOpt) {
                            entry.handle = dupNativeHandle(*b.handle);
                            entry.desc = *descOpt;
                            entry.uploaded = false;
                            ls.slots[b.slot] = std::move(entry);
                        } else {
                            LOGE("layer %lld slot %d: BufferRegistry has no size for this buffer, layer hidden", (long long)lc.layer, b.slot);
                            ls.slots.erase(b.slot);
                        }
                    }
                    if (ls.slots.find(b.slot) != ls.slots.end()) {
                        if (b.handle || !ls.hasBuffer || b.slot != ls.activeSlot) ls.newBufferThisFrame = true;
                        if (gDirtyCommits) {   // same buffer, new content? (see fenceStamp)
                            const uint64_t stamp = fenceStamp(b.fence.get());
                            if (stamp == 1 || (stamp && stamp != ls.lastFenceStamp)) ls.newBufferThisFrame = true;
                            if (stamp) ls.lastFenceStamp = stamp;
                        }
                        ls.hasPreviousBuffer = ls.hasBuffer;
                        ls.activeSlot = b.slot;
                        ls.hasBuffer = true;
                        ls.isSolidColor = false;
                        ls.bufferUpdatedThisFrame = true;
                        ls.acquireFence.set(b.fence.get() >= 0 ? dup(b.fence.get()) : -1);
                    } else {
                        ls.hasBuffer = false;
                    }
                }
                if (lc.displayFrame) {
                    ls.dstL = lc.displayFrame->left;
                    ls.dstT = lc.displayFrame->top;
                    ls.dstR = lc.displayFrame->right;
                    ls.dstB = lc.displayFrame->bottom;
                }
                if (lc.sourceCrop) {
                    ls.srcL = int32_t(lc.sourceCrop->left);
                    ls.srcT = int32_t(lc.sourceCrop->top);
                    ls.srcR = int32_t(lc.sourceCrop->right);
                    ls.srcB = int32_t(lc.sourceCrop->bottom);
                }
                if (lc.z) ls.zOrder = lc.z->z;
                if (lc.planeAlpha) ls.alpha = lc.planeAlpha->alpha;
                if (lc.blendMode) ls.blendMode = uint32_t(lc.blendMode->blendMode);
                if (lc.transform) ls.transform = uint32_t(lc.transform->transform);
                if (lc.color) {
                    ls.r = lc.color->r;
                    ls.g = lc.color->g;
                    ls.b = lc.color->b;
                    ls.a = lc.color->a;
                    ls.isSolidColor = true;
                }
                if (lc.visibleRegion) {
                    ls.visible = !lc.visibleRegion->empty();
                    bool first = true;
                    for (const auto& r : *lc.visibleRegion) {
                        if (!r) continue;
                        ls.visL = first ? r->left : std::min(ls.visL, r->left);
                        ls.visT = first ? r->top : std::min(ls.visT, r->top);
                        ls.visR = first ? r->right : std::max(ls.visR, r->right);
                        ls.visB = first ? r->bottom : std::max(ls.visB, r->bottom);
                        first = false;
                    }
                }
            }
            if (c.clientTarget) {
                const auto& b = c.clientTarget->buffer;
                if (b.handle) targets[b.slot] = Bridge::get().lookup(*b.handle);
                auto it = targets.find(b.slot); target = it == targets.end() ? std::nullopt : it->second;
                targetFence.set(b.fence.get() >= 0 ? dup(b.fence.get()) : -1);
                targetDataspace = int32_t(c.clientTarget->dataspace);
            }
            if (c.validateDisplay || c.presentOrValidateDisplay) {
                ChangedCompositionTypes ch; ch.display = c.display;
                const bool forceClient = forceClientComposition();
                for (auto& [id, ls] : layers) {
                    Composition targetComp = Composition::CLIENT;
                    if (!forceClient) {
                        if (ls.hasBuffer) targetComp = Composition::DEVICE;
                        else if (ls.isSolidColor) targetComp = Composition::SOLID_COLOR;
                        else targetComp = Composition::DEVICE;  // unbuffered layer stays invisible in DEVICE mode
                    }
                    if (ls.composition != targetComp) {
                        ch.layers.push_back({id, targetComp});
                        ls.composition = targetComp;
                    }
                }
                if (!ch.layers.empty()) out->push_back(CommandResultPayload::make<CommandResultPayload::Tag::changedCompositionTypes>(std::move(ch)));
                if (c.presentOrValidateDisplay) {
                    PresentOrValidate::Result res = ch.layers.empty() ? PresentOrValidate::Result::Presented
                                                                      : PresentOrValidate::Result::Validated;
                    // Validate first so SF applies any composition type changes cleanly when non-empty.
                    if (ch.layers.empty() && !forceClient && !layers.empty()) {
                        // Fall through to presentDisplay block below by marking present needed.
                        res = PresentOrValidate::Result::Presented;
                    }
                    out->push_back(CommandResultPayload::make<CommandResultPayload::Tag::presentOrValidateResult>(
                        PresentOrValidate{c.display, ch.layers.empty() && !forceClient && !layers.empty()
                                                         ? PresentOrValidate::Result::Presented
                                                         : PresentOrValidate::Result::Validated}));
                    if (!ch.layers.empty() || forceClient || layers.empty()) continue;
                }
            }
            if (c.presentDisplay || c.presentOrValidateDisplay) {
                bool anyClient = forceClientComposition() || layers.empty();
                for (const auto& [id, ls] : layers) {
                    if (ls.composition == Composition::CLIENT) { anyClient = true; break; }
                }

                rhpresent::Fd fence{};
                ReleaseFences rf;
                rf.display = c.display;
                bool usedHostLayers = false;

                if (!anyClient) {
                    usedHostLayers = true;
                    uint32_t sentLayers = 0;
                    for (auto& [id, ls] : layers) {
                        Bridge::LayerCommit commit;
                        commit.layerId = uint64_t(id);
                        commit.zOrder = ls.zOrder;
                        commit.dstLeft = ls.dstL; commit.dstTop = ls.dstT;
                        commit.dstRight = ls.dstR; commit.dstBottom = ls.dstB;
                        commit.srcLeft = ls.srcL; commit.srcTop = ls.srcT;
                        commit.srcRight = ls.srcR; commit.srcBottom = ls.srcB;
                        commit.blendMode = ls.blendMode;
                        commit.transform = ls.transform;
                        commit.alpha = ls.alpha;
                        commit.isSolidColor = ls.isSolidColor && !ls.hasBuffer;
                        commit.r = ls.r; commit.g = ls.g; commit.b = ls.b;
                        if (commit.isSolidColor) {   // a window's frame includes its shadow, the visible region does not
                            commit.dstLeft = std::max(ls.dstL, ls.visL); commit.dstTop = std::max(ls.dstT, ls.visT);
                            commit.dstRight = std::min(ls.dstR, ls.visR); commit.dstBottom = std::min(ls.dstB, ls.visB);
                        }
                        commit.dirtyProto = gDirtyCommits;
                        commit.bufferUpdated = ls.newBufferThisFrame;
                        ls.newBufferThisFrame = false;
                        commit.visible = ls.visible && (ls.hasBuffer || commit.isSolidColor) &&
                                         (ls.dstR > ls.dstL) && (ls.dstB > ls.dstT) && (ls.alpha > 0.0f);

                        if (commit.visible && !commit.isSolidColor && ls.hasBuffer) {
                            auto sit = ls.slots.find(ls.activeSlot);
                            if (sit == ls.slots.end()) {
                                commit.visible = false;
                            } else {
                                if (!sit->second.uploaded) {
                                    if (Bridge::get().setLayerBuffer(uint64_t(id), uint32_t(ls.activeSlot),
                                                                     sit->second.desc, sit->second.handle)) {
                                        sit->second.uploaded = true;
                                    } else {
                                        commit.visible = false;
                                    }
                                }
                                commit.bufferSlot = uint32_t(ls.activeSlot);
                            }
                        }
                        if (commit.isSolidColor) commit.alpha = ls.alpha * ls.a;
                        Bridge::get().updateLayerState(commit, ls.acquireFence.get());
                        ls.acquireFence.set(-1);
                        ++sentLayers;
                    }
                    fence = Bridge::get().commitLayers(uint32_t(W), uint32_t(H), sentLayers);
                    if (fence) {
                        for (auto& [id, ls] : layers) {
                            if (ls.bufferUpdatedThisFrame && ls.hasPreviousBuffer) {
                                ReleaseFences::Layer rfl;
                                rfl.layer = id;
                                rfl.fence.set(dup(fence.get()));
                                rf.layers.push_back(std::move(rfl));
                            }
                            ls.bufferUpdatedThisFrame = false;
                        }
                    } else {
                        for (auto& [id, ls] : layers) ls.bufferUpdatedThisFrame = false;
                    }
                } else {
                    fence = target ? Bridge::get().present(*target, targetFence.get(), uint32_t(targetDataspace))
                                   : rhpresent::Fd{};
                    targetFence.set(-1);
                }

                if (++presents <= 30 || presents % 600 == 0) {
                    LOGI("present %llu: mode=%s layers=%zu host_fence=%d",
                         (unsigned long long)presents,
                         usedHostLayers ? "DEVICE" : (target ? "CLIENT_HOST_SLOT" : "CLIENT_NO_BUF"),
                         layers.size(), fence.get());
                }
                if (fence) {
                    PresentFence pf; pf.display = c.display; pf.fence.set(fence.take());
                    out->push_back(CommandResultPayload::make<CommandResultPayload::Tag::presentFence>(std::move(pf)));
                }
                out->push_back(CommandResultPayload::make<CommandResultPayload::Tag::releaseFences>(std::move(rf)));
            }
        }
        return ScopedAStatus::ok();
    }
    ScopedAStatus getActiveConfig(int64_t d, int32_t* o) override { CHECK_DISPLAY(d); *o = 0; return ScopedAStatus::ok(); }
    ScopedAStatus getColorModes(int64_t d, std::vector<ColorMode>* o) override { CHECK_DISPLAY(d); *o = {ColorMode::NATIVE}; return ScopedAStatus::ok(); }
    ScopedAStatus getDataspaceSaturationMatrix(common::Dataspace, std::vector<float>* o) override { *o = {1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}; return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayAttribute(int64_t d, int32_t cfg, DisplayAttribute a, int32_t* o) override {
        CHECK_DISPLAY(d); if (cfg != 0) return ScopedAStatus::fromServiceSpecificError(IComposerClient::EX_BAD_CONFIG);
        switch (a) { case DisplayAttribute::WIDTH: *o = W; break; case DisplayAttribute::HEIGHT: *o = H; break;
            case DisplayAttribute::VSYNC_PERIOD: *o = period(); break; case DisplayAttribute::DPI_X: case DisplayAttribute::DPI_Y: *o = 160000; break;
            case DisplayAttribute::CONFIG_GROUP: *o = 0; break; default: return unsupported(); }
        return ScopedAStatus::ok();
    }
    ScopedAStatus getDisplayCapabilities(int64_t d, std::vector<DisplayCapability>* o) override { CHECK_DISPLAY(d); o->clear(); return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayConfigs(int64_t d, std::vector<int32_t>* o) override { CHECK_DISPLAY(d); *o = {0}; return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayConnectionType(int64_t d, DisplayConnectionType* o) override { CHECK_DISPLAY(d); *o = DisplayConnectionType::INTERNAL; return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayIdentificationData(int64_t, DisplayIdentification*) override { return unsupported(); }
    ScopedAStatus getDisplayName(int64_t d, std::string* o) override { CHECK_DISPLAY(d); *o = "rehost"; return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayVsyncPeriod(int64_t d, int32_t* o) override { CHECK_DISPLAY(d); *o = period(); return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayedContentSample(int64_t, int64_t, int64_t, DisplayContentSample*) override { return unsupported(); }
    ScopedAStatus getDisplayedContentSamplingAttributes(int64_t, DisplayContentSamplingAttributes*) override { return unsupported(); }
    ScopedAStatus getDisplayPhysicalOrientation(int64_t d, common::Transform* o) override { CHECK_DISPLAY(d); *o = common::Transform::NONE; return ScopedAStatus::ok(); }
    ScopedAStatus getHdrCapabilities(int64_t d, HdrCapabilities* o) override { CHECK_DISPLAY(d); *o = HdrCapabilities{}; return ScopedAStatus::ok(); }
    ScopedAStatus getMaxVirtualDisplayCount(int32_t* o) override { *o = 0; return ScopedAStatus::ok(); }
    ScopedAStatus getPerFrameMetadataKeys(int64_t, std::vector<PerFrameMetadataKey>*) override { return unsupported(); }
    ScopedAStatus getReadbackBufferAttributes(int64_t, ReadbackBufferAttributes*) override { return unsupported(); }
    ScopedAStatus getReadbackBufferFence(int64_t, ndk::ScopedFileDescriptor*) override { return unsupported(); }
    ScopedAStatus getRenderIntents(int64_t d, ColorMode, std::vector<RenderIntent>* o) override { CHECK_DISPLAY(d); *o = {RenderIntent::COLORIMETRIC}; return ScopedAStatus::ok(); }
    ScopedAStatus getSupportedContentTypes(int64_t d, std::vector<ContentType>* o) override { CHECK_DISPLAY(d); o->clear(); return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayDecorationSupport(int64_t, std::optional<common::DisplayDecorationSupport>* o) override { o->reset(); return ScopedAStatus::ok(); }
    ScopedAStatus setActiveConfig(int64_t d, int32_t) override { CHECK_DISPLAY(d); return ScopedAStatus::ok(); }
    ScopedAStatus setActiveConfigWithConstraints(int64_t d, int32_t, const VsyncPeriodChangeConstraints&, VsyncPeriodChangeTimeline* o) override {
        CHECK_DISPLAY(d); o->newVsyncAppliedTimeNanos = nowNs(); o->refreshRequired = false; o->refreshTimeNanos = 0; return ScopedAStatus::ok(); }
    ScopedAStatus setBootDisplayConfig(int64_t, int32_t) override { return unsupported(); }
    ScopedAStatus clearBootDisplayConfig(int64_t) override { return unsupported(); }
    ScopedAStatus getPreferredBootDisplayConfig(int64_t, int32_t*) override { return unsupported(); }
    ScopedAStatus setAutoLowLatencyMode(int64_t, bool) override { return unsupported(); }
    ScopedAStatus setClientTargetSlotCount(int64_t d, int32_t) override { CHECK_DISPLAY(d); return ScopedAStatus::ok(); }
    ScopedAStatus setColorMode(int64_t d, ColorMode, RenderIntent) override { CHECK_DISPLAY(d); return ScopedAStatus::ok(); }
    ScopedAStatus setContentType(int64_t d, ContentType t) override { CHECK_DISPLAY(d); return t == ContentType::NONE ? ScopedAStatus::ok() : unsupported(); }
    ScopedAStatus setDisplayedContentSamplingEnabled(int64_t, bool, FormatColorComponent, int64_t) override { return unsupported(); }
    ScopedAStatus setPowerMode(int64_t d, PowerMode m) override { CHECK_DISPLAY(d); LOGI("power mode %d", int(m)); return ScopedAStatus::ok(); }
    ScopedAStatus setReadbackBuffer(int64_t, const NativeHandle&, const ndk::ScopedFileDescriptor&) override { return unsupported(); }
    ScopedAStatus setVsyncEnabled(int64_t d, bool e) override {
        CHECK_DISPLAY(d);
        bool changed = (vs_->vsync.exchange(e) != e);
        if (changed) {
            LOGI("vsync %s", e ? "on" : "off");
            vs_->vsyncCv.notify_all();
        }
        Bridge::get().setVsync(e, [vs = vs_](int64_t ts) {
            if (vs->hostVsync.exchange(nowNs()) == 0) LOGI("host vsync arrived");
            {
                std::lock_guard<std::mutex> lk(vs->vsyncMu);
                vs->pendingHostTs = ts;
                vs->hasPendingHostTs = true;
            }
            vs->vsyncCv.notify_one();
        });
        return ScopedAStatus::ok();
    }
    ScopedAStatus setIdleTimerEnabled(int64_t, int32_t) override { return unsupported(); }
    ScopedAStatus getOverlaySupport(OverlayProperties* o) override { *o = OverlayProperties{}; return ScopedAStatus::ok(); }
    ScopedAStatus getHdrConversionCapabilities(std::vector<common::HdrConversionCapability>* o) override { o->clear(); return ScopedAStatus::ok(); }
    ScopedAStatus setHdrConversionStrategy(const common::HdrConversionStrategy&, common::Hdr* o) override { *o = common::Hdr::INVALID; return ScopedAStatus::ok(); }
    ScopedAStatus setRefreshRateChangedCallbackDebugEnabled(int64_t, bool) override { return ScopedAStatus::ok(); }
    ScopedAStatus getDisplayConfigurations(int64_t d, int32_t, std::vector<DisplayConfiguration>* o) override {
        CHECK_DISPLAY(d); DisplayConfiguration c; c.configId = 0; c.width = W; c.height = H; c.configGroup = 0; c.vsyncPeriod = period();
        c.dpi = DisplayConfiguration::Dpi{160.f, 160.f}; *o = {c}; return ScopedAStatus::ok(); }
    ScopedAStatus notifyExpectedPresent(int64_t, const ClockMonotonicTimestamp&, int32_t) override { return ScopedAStatus::ok(); }
};

class Composer : public BnComposer {
    std::shared_ptr<Client> client;
  public:
    ScopedAStatus createClient(std::shared_ptr<IComposerClient>* o) override {
        if (gHostBuffers && Bridge::get().connected()) Bridge::get().resetDisplay();
        client = ndk::SharedRefBase::make<Client>();
        *o = client; LOGI("client created (display reset)"); return ScopedAStatus::ok();
    }
    ScopedAStatus getCapabilities(std::vector<Capability>* o) override { o->clear(); return ScopedAStatus::ok(); }
};

int main() {
    if (const char* m = getenv("RH_DISPLAY")) sscanf(m, "%dx%d@%d", &W, &H, &HZ);
    gDirtyCommits = propInt("debug.rh.present_dirty") > 0 || propInt("debug.rh.early_present") >= 2;
    LOGI("perf-display: dirty commits %s (debug.rh.present_dirty / debug.rh.early_present)", gDirtyCommits ? "on" : "off");
    const char* backend = getenv("RH_GRAPHICS_BACKEND");
    const bool hostBuffers = backend && !strcmp(backend, "ahb");
    gHostBuffers = hostBuffers;
    if (!hostBuffers && rh_g1_open(&g)) { LOGE("cannot open the host gralloc1 module"); return 1; }
    bool presenter = Bridge::get().connect();
    if (hostBuffers && !presenter) { LOGE("host AHardwareBuffer allocation requires the presenter"); return 1; }
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();
    auto a = ndk::SharedRefBase::make<Allocator>(hostBuffers);
    auto c = ndk::SharedRefBase::make<Composer>();
    const std::string an = std::string(Allocator::descriptor) + "/default", cn = std::string(Composer::descriptor) + "/default";
    binder_status_t sa = AServiceManager_addService(a->asBinder().get(), an.c_str());
    binder_status_t sc = AServiceManager_addService(c->asBinder().get(), cn.c_str());
    LOGI("%s: %d, %s: %d (%dx%d@%d, presenter %s)", an.c_str(), sa, cn.c_str(), sc, W, H, HZ, presenter ? "connected" : "absent");
    fprintf(stderr, "rhgraphics: allocator %d composer %d (%dx%d@%d, backend %s, presenter %s)\n", sa, sc,
            W, H, HZ, hostBuffers ? "AHardwareBuffer" : "gralloc1", presenter ? "connected" : "absent");
    ABinderProcess_joinThreadPool();
    return 1;
}
