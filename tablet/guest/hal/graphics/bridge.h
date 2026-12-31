// Guest end of the rehost presentation bridge (present/native/protocol.h wire format).
// The host app (dev.iml1s.googlebook.rehostboot, app/jni/rhpresent.cpp) listens on an abstract SOCK_SEQPACKET socket.
// Client targets of the composer are host AHardwareBuffers (allocated by the host on Allocate and sent with
// AHardwareBuffer_sendHandleToUnixSocket), so SurfaceFlinger renders straight into the buffer that the host presents
// with ASurfaceTransaction: no copy, no readback. This end parses the flattened GraphicBuffer record itself and keeps
// the raw native handle: importing it here through libui would pull a second copy of the allocator AIDL classes into
// the process that serves IAllocator (libbinder_ndk refuses the in-process call). Without a host peer everything
// degrades to headless.
#pragma once
#include "../../../present/native/protocol.h"
#include <aidl/android/hardware/common/NativeHandle.h>
#include <array>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace rhgraphics {
using rhpresent::Fd;
using ::aidl::android::hardware::common::NativeHandle;

class Bridge {
  public:
    struct ImportResult {
        int status = -EPIPE;
        uint32_t passedMask = 0;
        uint32_t eglError = 0;
        int32_t vkResult = 0;
        uint32_t presentStatus = 0;
        int32_t ahbRc = 0;
        uint32_t hostStride = 0;
        Fd presentFence = Fd{};
    };

    struct LayerCommit {
        uint64_t layerId = 0;
        uint32_t bufferSlot = 0;
        int32_t zOrder = 0;
        int32_t dstLeft = 0, dstTop = 0, dstRight = 0, dstBottom = 0;
        int32_t srcLeft = 0, srcTop = 0, srcRight = 0, srcBottom = 0;
        uint32_t blendMode = 1;
        uint32_t transform = 0;
        float alpha = 1.0f;
        float r = 0.0f, g = 0.0f, b = 0.0f;
        bool isSolidColor = false;
        bool visible = true;
        bool dirtyProto = false;      // presenter may skip setBuffer when !bufferUpdated
        bool bufferUpdated = false;   // the guest set a new buffer on this layer this frame
    };

    static Bridge& get();
    ~Bridge();
    bool connect();                                   // (re)connect to the host peer; false = headless
    bool connected();
    void resetDisplay();
    // host buffers for composer client targets (display size); false when headless or out of slots
    bool allocate(unsigned count, uint32_t width, uint32_t height, uint32_t format, std::vector<NativeHandle>& out,
                  int32_t& stride);
    int requestBuffer(const AHardwareBuffer_Desc&, NativeHandle* out, int32_t& stride);
    ImportResult importBuffer(const AHardwareBuffer_Desc&, const NativeHandle& handle, uint32_t apiMask);
    bool setLayerBuffer(uint64_t layerId, uint32_t slot, const AHardwareBuffer_Desc& desc, const NativeHandle& handle);
    bool updateLayerState(const LayerCommit& layer, int acquireFence);
    void destroyLayer(uint64_t layerId);
    Fd commitLayers(uint32_t displayW, uint32_t displayH, uint32_t layerCount);
    std::optional<unsigned> lookup(const NativeHandle& handle);
    Fd present(unsigned slot, int acquire, uint32_t dataspace);   // present fence (invalid when not presented)
    void setVsync(bool enabled, std::function<void(int64_t)> tick);

  private:
    struct Slot { bool allocated = false, ready = false; NativeHandle handle; uint32_t width = 0, height = 0, stride = 0; };
    struct BufferReply { int status; NativeHandle handle; uint32_t width = 0, height = 0, stride = 0; };
    void receive();
    void fail();                                      // call with mu_ held
    std::mutex mu_;
    std::mutex bufferMu_;
    std::condition_variable changed_;
    Fd sock_;
    bool failed_ = true;
    std::array<Slot, 8> slots_;
    uint64_t sequence_ = 0, waitingFor_ = 0;
    uint64_t bufferRequest_ = 0;
    uint64_t importRequest_ = 0;
    bool waitingForHandle_ = false;
    std::optional<BufferReply> bufferReply_;
    std::optional<ImportResult> importReply_;
    Fd presented_;
    bool gotPresent_ = false;
    std::function<void(int64_t)> tick_;
    std::thread reader_;
};
}  // namespace rhgraphics
