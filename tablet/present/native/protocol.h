#pragma once

#include <android/hardware_buffer.h>
#include <android/log.h>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <utility>

namespace rhpresent {

constexpr unsigned kSlots = 3;
constexpr unsigned kWidth = 2560;
constexpr unsigned kHeight = 1600;
constexpr int kChildSocket = 3;
constexpr uint32_t kMagic = 0x31504852;  // RHP1
constexpr uint64_t kUsage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                            AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE |
                            AHARDWAREBUFFER_USAGE_COMPOSER_OVERLAY;
constexpr uint32_t kFormat = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;

enum class Op : uint32_t {
    Allocate = 1, Allocated, Submit, Release, Motion, Key, Vsync, Subscribe, Presented,
    AllocateBuffer, CheckBuffer, BufferReply,
    ImportBuffer, ImportReply,
    ResetDisplay, LayerBuffer, LayerState, LayerDestroy, CommitLayers,
    // early present (early.h). From any guest producer process, never the display peer's socket:
    // slot = rhearly::Mode, sequence = dma-buf st_ino, timeNs = producer CLOCK_MONOTONIC at queue,
    // data = {st_dev lo, st_dev hi, producer frame counter, pid, tid}, optional fence = acquire fence.
    EarlyBuffer,
};

struct Message {
    uint32_t magic = kMagic;
    Op op{};
    uint32_t slot = 0;
    uint32_t flags = 0;
    uint64_t sequence = 0;
    int64_t timeNs = 0;
    uint32_t data[6]{};
    float coords[3]{};
    uint32_t reserved = 0;
};
static_assert(sizeof(Message) == 72);
constexpr uint32_t kHasFence = 1;
constexpr uint32_t kImportEgl = 1u << 0;
constexpr uint32_t kImportVulkan = 1u << 1;
constexpr uint32_t kImportPresent = 1u << 2;
constexpr uint32_t kLayerSolidColor = 1u << 16;
constexpr uint32_t kLayerVisible = 1u << 17;
// LayerState from a HAL that tracks updates (debug.rh.present_dirty / early present): kLayerDirtyProto is set on every
// record, kLayerBufferUpdated only when the guest set a new buffer on the layer this frame. Without kLayerDirtyProto
// the presenter sets every buffer every commit, as before.
constexpr uint32_t kLayerBufferUpdated = 1u << 18;
constexpr uint32_t kLayerDirtyProto = 1u << 19;

inline uint32_t pack16(int32_t lo, int32_t hi) {
    auto clamp16 = [](int32_t v) -> uint16_t {
        if (v < -32768) return uint16_t(int16_t(-32768));
        if (v > 32767) return uint16_t(int16_t(32767));
        return uint16_t(int16_t(v));
    };
    return uint32_t(clamp16(lo)) | (uint32_t(clamp16(hi)) << 16);
}
inline int32_t unpack16Lo(uint32_t v) { return int16_t(uint16_t(v & 0xffffu)); }
inline int32_t unpack16Hi(uint32_t v) { return int16_t(uint16_t((v >> 16) & 0xffffu)); }

class Fd {
public:
    explicit Fd(int fd = -1) : fd_(fd) {}
    ~Fd() { reset(); }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    Fd(Fd&& other) noexcept : fd_(other.take()) {}
    Fd& operator=(Fd&& other) noexcept {
        if (this != &other) reset(other.take());
        return *this;
    }
    int get() const { return fd_; }
    explicit operator bool() const { return fd_ >= 0; }
    int take() { return std::exchange(fd_, -1); }
    void reset(int fd = -1) {
        if (fd_ >= 0) close(fd_);
        fd_ = fd;
    }
private:
    int fd_;
};

inline int64_t clockNs(clockid_t clock = CLOCK_MONOTONIC) {
    timespec now{};
    clock_gettime(clock, &now);
    return now.tv_sec * 1000000000LL + now.tv_nsec;
}

inline bool sendPacket(int socket, Message message, int fence = -1) {
    message.flags = fence < 0 ? 0 : kHasFence;
    iovec iov{&message, sizeof(message)};
    msghdr packet{};
    packet.msg_iov = &iov;
    packet.msg_iovlen = 1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
    if (fence >= 0) {
        packet.msg_control = control;
        packet.msg_controllen = sizeof(control);
        auto* header = CMSG_FIRSTHDR(&packet);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(header), &fence, sizeof(fence));
    }
    ssize_t count;
    do {
        count = sendmsg(socket, &packet, MSG_NOSIGNAL | MSG_DONTWAIT);
    } while (count < 0 && errno == EINTR);
    return count == sizeof(message);
}

enum class Receive { Ok, Empty, End, Error };

inline Receive receivePacket(int socket, Message& message, Fd& fence, bool blocking) {
    fence.reset();
    iovec iov{&message, sizeof(message)};
    msghdr packet{};
    packet.msg_iov = &iov;
    packet.msg_iovlen = 1;
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 4)]{};
    packet.msg_control = control;
    packet.msg_controllen = sizeof(control);
    ssize_t count;
    do {
        count = recvmsg(socket, &packet, MSG_CMSG_CLOEXEC | (blocking ? 0 : MSG_DONTWAIT));
    } while (count < 0 && errno == EINTR);
    if (count == 0) return Receive::End;
    if (count < 0) return errno == EAGAIN ? Receive::Empty : Receive::Error;

    unsigned descriptors = 0;
    for (auto* header = CMSG_FIRSTHDR(&packet); header; header = CMSG_NXTHDR(&packet, header)) {
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS) continue;
        size_t bytes = header->cmsg_len - CMSG_LEN(0);
        for (size_t i = 0; i + sizeof(int) <= bytes; i += sizeof(int)) {
            int fd;
            std::memcpy(&fd, CMSG_DATA(header) + i, sizeof(fd));
            if (descriptors++ == 0) fence.reset(fd);
            else close(fd);
        }
    }

    if (count != sizeof(message) || (packet.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) ||
        message.magic != kMagic || message.reserved || descriptors > 1 ||
        message.flags != (fence ? kHasFence : 0)) return Receive::Error;
    return Receive::Ok;
}

}  // namespace rhpresent
