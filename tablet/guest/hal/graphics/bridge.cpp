#include "bridge.h"
#include <android/log.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <string>
#include <sys/un.h>
#include <thread>
#include <vector>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhBridge", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "RhBridge", __VA_ARGS__)

extern "C" char** environ;

namespace rhgraphics {
using rhpresent::Message;
using rhpresent::Op;
using rhpresent::Receive;

static constexpr const char* kDefaultName = "dev.iml1s.googlebook.rehostboot.present";

static void injectTap(const Message& m) {
    if (m.data[0] != 1 /* MotionEvent.ACTION_UP */) return;
    int x = int(m.coords[0] + 0.5f), y = int(m.coords[1] + 0.5f);
    std::thread([x, y] {
        char xs[16], ys[16]; snprintf(xs, sizeof xs, "%d", x); snprintf(ys, sizeof ys, "%d", y);
        char* argv[] = {const_cast<char*>("input"), const_cast<char*>("tap"), xs, ys, nullptr};
        std::vector<std::string> storage;
        for (char** e = environ; *e; ++e) if (strncmp(*e, "LD_PRELOAD=", 11)) storage.emplace_back(*e);
        storage.emplace_back("LD_PRELOAD=/system/lib64/librhearly.so:/system/lib64/librhshim_binder.so:/system/lib64/librhshim.so");
    storage.emplace_back("RH_ART_GC=CMC");
        std::vector<char*> env; for (std::string& e : storage) env.push_back(e.data()); env.push_back(nullptr);
        pid_t child = -1;
        int rc = posix_spawn(&child, "/system/bin/input", nullptr, nullptr, argv, env.data());
        if (rc) { LOGE("input tap %d,%d spawn failed: %s", x, y, strerror(rc));
                  fprintf(stderr, "rhgraphics input tap %d,%d spawn failed: %s\n", x, y, strerror(rc)); return; }
        int status = 0; while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        LOGI("input tap %d,%d child %d status %#x", x, y, child, status);
        fprintf(stderr, "rhgraphics input tap %d,%d child %d status %#x\n", x, y, child, status);
    }).detach();
}

// R17 item 3: ONE persistent guest-side injector (dev.iml1s.rehost.MotionInjector in rhapexd.jar) fed over a
// socketpair. Every host pointer record (DOWN/MOVE/UP/POINTER_*/CANCEL) is forwarded as 32 bytes; the Java side
// rebuilds multi-pointer MotionEvents and injects them asynchronously. Replaces one `input tap` spawn per click.
struct InjectRec {
    int32_t action; uint32_t pointer; float x, y, pressure; uint32_t source; int64_t timeNs;
};
static_assert(sizeof(InjectRec) == 32);
static std::mutex gInjMu;
static int gInjFd = -1;
static unsigned gInjSpawns = 0;

// standins-one (slot-services.conf `env vendor.graphics-rh RH_TOUCH_SOCKET=...`): the injector is a thread of the
// stand-ins process behind this socket, which rhinit creates and listens on before that process starts. Nothing is
// spawned; after a restart of the stand-ins the next event connects again.
static const char* touchSocket() {
    static const char* const path = [] { const char* p = getenv("RH_TOUCH_SOCKET"); return p && *p ? p : nullptr; }();
    return path;
}
static bool connectInjectorLocked(const char* path) {
    sockaddr_un a{}; a.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof a.sun_path) return false;
    strcpy(a.sun_path, path);
    int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (s < 0 || connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a)) {
        LOGE("MotionInjector at %s: %s", path, strerror(errno));
        if (s >= 0) close(s);
        return false;
    }
    gInjFd = s;
    LOGI("MotionInjector connected at %s (connection #%u)", path, ++gInjSpawns);
    return true;
}

static bool spawnInjectorLocked() {
    if (gInjFd >= 0) return true;
    if (const char* path = touchSocket()) return connectInjectorLocked(path);
    if (gInjSpawns >= 8) return false;   // give up after repeated deaths; injectTap stays as the fallback
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv)) { LOGE("injector socketpair: %s", strerror(errno)); return false; }
    posix_spawn_file_actions_t fa; posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, sv[1], 0);
    int logfd = open("/data/rh/log/motion-injector.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (logfd >= 0) { posix_spawn_file_actions_adddup2(&fa, logfd, 1); posix_spawn_file_actions_adddup2(&fa, logfd, 2); }
    // -Xgc:CMC (+ RH_ART_GC below, as rh-ss.rc and zygote_broker do): the guest boot image is CMC-compiled; without it
    // ART picks CC, rejects boot.art and runs imageless, so every injected event ran uncompiled framework code.
    char* argv[] = {const_cast<char*>("app_process64"), const_cast<char*>("-Xgc:CMC"), const_cast<char*>("-cp"),
                    const_cast<char*>("/vendor/framework/rhapexd.jar"), const_cast<char*>("/system/bin"),
                    const_cast<char*>("dev.iml1s.rehost.MotionInjector"), nullptr};
    std::vector<std::string> storage;
    for (char** e = environ; *e; ++e) if (strncmp(*e, "LD_PRELOAD=", 11)) storage.emplace_back(*e);
    storage.emplace_back("LD_PRELOAD=/system/lib64/librhearly.so:/system/lib64/librhshim_binder.so:/system/lib64/librhshim.so");
    storage.emplace_back("RH_ART_GC=CMC");
    std::vector<char*> env; for (std::string& e : storage) env.push_back(e.data()); env.push_back(nullptr);
    pid_t child = -1;
    int rc = posix_spawn(&child, "/system/bin/app_process64", &fa, nullptr, argv, env.data());
    posix_spawn_file_actions_destroy(&fa);
    if (logfd >= 0) close(logfd);
    close(sv[1]);
    ++gInjSpawns;
    if (rc) { LOGE("MotionInjector spawn failed: %s", strerror(rc)); close(sv[0]); return false; }
    gInjFd = sv[0];
    LOGI("MotionInjector spawned pid %d (spawn #%u)", child, gInjSpawns);
    std::thread([child] {
        int status = 0; while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
        LOGE("MotionInjector pid %d exited status %#x", child, status);
    }).detach();
    return true;
}

static void ensureInjector() { std::lock_guard l(gInjMu); spawnInjectorLocked(); }

static void injectMotion(const Message& m) {
    InjectRec r{int32_t(m.data[0]), m.data[2], m.coords[0], m.coords[1], m.coords[2], m.data[1], m.timeNs};
    const int64_t receivedNs = r.action <= 1 ? rhpresent::clockNs() : 0;
    {
        std::lock_guard l(gInjMu);
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!spawnInjectorLocked()) break;
            const int64_t sendNs = receivedNs ? rhpresent::clockNs() : 0;
            ssize_t n; do n = send(gInjFd, &r, sizeof r, MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
            if (n == ssize_t(sizeof r)) {
                if (receivedNs) LOGI("motion action %d event_ns=%lld recv_ns=%lld send_ns=%lld",
                                     r.action, (long long)r.timeNs, (long long)receivedNs, (long long)sendNs);
                return;
            }
            LOGE("MotionInjector write failed (%zd): %s; respawning", n, strerror(errno));
            close(gInjFd); gInjFd = -1;
        }
    }
    if (touchSocket()) { LOGE("motion action %d dropped: no injector", r.action); return; }
    injectTap(m);   // fallback: the old one-shot `input tap` on ACTION_UP
}

// Which host slot is this client target? fds cannot tell: dma-bufs on older kernels (Note9 4.9) share ONE anonymous
// inode and kcmp is not built in. The handle ints identify the buffer, except the few per-process fields a client's
// mapper rewrites on import (ARM gralloc: mapping base, owner pid, ion handle...). Pick the slot whose ints match best
// and require all but a handful to match.
static int intMatches(const NativeHandle& a, const NativeHandle& b) {
    if (a.fds.size() != b.fds.size() || a.ints.size() != b.ints.size()) return -1;
    int n = 0; for (size_t i = 0; i < a.ints.size(); ++i) n += a.ints[i] == b.ints[i];
    return n;
}
static NativeHandle dupHandle(const NativeHandle& h) {
    NativeHandle o; o.ints = h.ints;
    for (const auto& f : h.fds) o.fds.emplace_back(fcntl(f.get(), F_DUPFD_CLOEXEC, 0));
    return o;
}
// AHardwareBuffer_sendHandleToUnixSocket record: one flattened GraphicBuffer ('GB01': width, height, stride, format,
// layers, usage lo, id hi, id lo, generation, numFds, numInts, usage hi, then the ints) with the fds as SCM_RIGHTS.
static bool recvBuffer(int s, NativeHandle& h, uint32_t& w, uint32_t& ht, uint32_t& stride) {
    int32_t buf[256]; alignas(cmsghdr) char ctl[CMSG_SPACE(sizeof(int) * 16)];
    iovec iov{buf, sizeof buf}; msghdr m{}; m.msg_iov = &iov; m.msg_iovlen = 1; m.msg_control = ctl; m.msg_controllen = sizeof ctl;
    ssize_t n; do n = recvmsg(s, &m, MSG_CMSG_CLOEXEC); while (n < 0 && errno == EINTR);
    std::vector<int> fds;
    for (cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c))
        if (c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS)
            for (size_t i = 0; i + sizeof(int) <= c->cmsg_len - CMSG_LEN(0); i += sizeof(int)) { int fd; memcpy(&fd, CMSG_DATA(c) + i, sizeof fd); fds.push_back(fd); }
    bool ok = n >= 13 * 4 && buf[0] == 0x47423031 /* 'GB01' */ && buf[10] == int32_t(fds.size()) && buf[11] >= 0 &&
              buf[11] <= n / 4 - 13 && !(m.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
    if (!ok) { LOGE("bad buffer record (%zd bytes, %zu fds, magic 0x%x)", n, fds.size(), n >= 4 ? buf[0] : 0); for (int fd : fds) close(fd); return false; }
    w = uint32_t(buf[1]); ht = uint32_t(buf[2]); stride = uint32_t(buf[3]);
    h = NativeHandle{}; for (int fd : fds) h.fds.emplace_back(fd);
    h.ints.assign(buf + 13, buf + 13 + buf[11]);
    return true;
}

static bool sendBuffer(int s, const AHardwareBuffer_Desc& desc, const NativeHandle& h) {
    if (h.fds.size() > 16 || h.ints.size() > 240) return false;
    std::vector<int32_t> buf(13 + h.ints.size(), 0);
    buf[0] = 0x47423031;  // 'GB01'
    buf[1] = int32_t(desc.width);
    buf[2] = int32_t(desc.height);
    buf[3] = int32_t(desc.stride);
    buf[4] = int32_t(desc.format);
    buf[5] = int32_t(desc.layers);
    buf[6] = int32_t(uint32_t(desc.usage));
    buf[10] = int32_t(h.fds.size());
    buf[11] = int32_t(h.ints.size());
    buf[12] = int32_t(uint32_t(desc.usage >> 32));
    for (size_t i = 0; i < h.ints.size(); ++i) buf[13 + i] = h.ints[i];

    iovec iov{buf.data(), buf.size() * sizeof(int32_t)};
    msghdr m{};
    m.msg_iov = &iov;
    m.msg_iovlen = 1;
    std::vector<char> ctl;
    if (!h.fds.empty()) {
        ctl.assign(CMSG_SPACE(sizeof(int) * h.fds.size()), 0);
        m.msg_control = ctl.data();
        m.msg_controllen = ctl.size();
        cmsghdr* c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int) * h.fds.size());
        std::vector<int> raw(h.fds.size());
        for (size_t i = 0; i < h.fds.size(); ++i) raw[i] = h.fds[i].get();
        memcpy(CMSG_DATA(c), raw.data(), sizeof(int) * raw.size());
    }
    ssize_t n;
    do n = sendmsg(s, &m, MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
    return n == ssize_t(buf.size() * sizeof(int32_t));
}

Bridge& Bridge::get() { static Bridge b; return b; }

Bridge::~Bridge() {
    {
        std::lock_guard l(mu_);
        fail();
    }
    if (reader_.joinable()) reader_.join();
}

bool Bridge::connected() { std::lock_guard l(mu_); return !failed_; }

bool Bridge::connect() {
    {
        std::lock_guard l(mu_);
        if (!failed_) return true;
    }
    if (reader_.joinable()) reader_.join();
    const char* name = getenv("RH_PRESENT_SOCKET"); if (!name) name = kDefaultName;
    Fd s(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0));
    sockaddr_un a{}; a.sun_family = AF_UNIX; size_t n = strlen(name); if (n + 1 > sizeof a.sun_path) return false;
    memcpy(a.sun_path + 1, name, n);   // abstract namespace
    if (!s || ::connect(s.get(), reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + 1 + n))) return false;
    std::lock_guard l(mu_);
    sock_ = std::move(s); failed_ = false; waitingFor_ = 0; gotPresent_ = false;
    for (auto& sl : slots_) sl = Slot{};
    reader_ = std::thread([this] { receive(); });
    LOGI("connected to host presenter @%s", name);
    ensureInjector();
    return true;
}

void Bridge::fail() {
    if (!failed_) LOGE("host presenter connection lost");
    failed_ = true;
    if (sock_) shutdown(sock_.get(), SHUT_RDWR);
    changed_.notify_all();
}

bool Bridge::allocate(unsigned count, uint32_t w, uint32_t h, uint32_t format, std::vector<NativeHandle>& out, int32_t& stride) {
    if (!connect()) return false;
    std::unique_lock l(mu_);
    std::vector<unsigned> free;
    for (unsigned i = 0; i < slots_.size() && free.size() < count; ++i) if (!slots_[i].allocated) free.push_back(i);
    if (free.size() < count) { LOGE("out of host slots"); return false; }
    for (unsigned i : free) {
        slots_[i].allocated = true;
        Message m{.op = Op::Allocate, .slot = i, .data = {w, h, format}};
        if (!rhpresent::sendPacket(sock_.get(), m) ||
            !changed_.wait_for(l, std::chrono::seconds(2), [&] { return failed_ || slots_[i].ready; }) || failed_) {
            fail(); return false;
        }
        const Slot& sl = slots_[i];
        if (sl.width != w || sl.height != h) { fail(); return false; }
        stride = int32_t(sl.stride);
        out.push_back(dupHandle(sl.handle));
        LOGI("slot %u: host buffer %ux%u stride %u (%zu fds, %zu ints)", i, w, h, sl.stride, sl.handle.fds.size(), sl.handle.ints.size());
    }
    return true;
}

int Bridge::requestBuffer(const AHardwareBuffer_Desc& desc, NativeHandle* out, int32_t& stride) {
    std::lock_guard requestLock(bufferMu_);
    std::unique_lock l(mu_);
    if (failed_) return -EPIPE;
    bufferReply_.reset();
    waitingForHandle_ = out != nullptr;
    bufferRequest_ = ++sequence_;
    Message m{.op = out ? Op::AllocateBuffer : Op::CheckBuffer, .sequence = bufferRequest_,
              .data = {desc.width, desc.height, desc.layers, desc.format,
                       uint32_t(desc.usage), uint32_t(desc.usage >> 32)}};
    if (!rhpresent::sendPacket(sock_.get(), m) ||
        !changed_.wait_for(l, std::chrono::seconds(2), [&] { return failed_ || bufferReply_; })) {
        fail();
        return -ETIMEDOUT;
    }
    if (failed_) return -EPIPE;
    auto reply = std::move(*bufferReply_);
    bufferRequest_ = 0;
    bufferReply_.reset();
    if (reply.status || !out) return reply.status;
    if (reply.width != desc.width || reply.height != desc.height || reply.stride > INT32_MAX) return -EIO;
    stride = int32_t(reply.stride);
    *out = std::move(reply.handle);
    return 0;
}

Bridge::ImportResult Bridge::importBuffer(const AHardwareBuffer_Desc& desc, const NativeHandle& handle, uint32_t apiMask) {
    if (!connect()) return ImportResult();
    std::lock_guard requestLock(bufferMu_);
    std::unique_lock l(mu_);
    if (failed_) return ImportResult();
    importReply_.reset();
    importRequest_ = ++sequence_;
    Message m{.op = Op::ImportBuffer, .slot = apiMask, .sequence = importRequest_,
              .data = {desc.width, desc.height, desc.layers, desc.format,
                       uint32_t(desc.usage), uint32_t(desc.usage >> 32)}};
    if (!rhpresent::sendPacket(sock_.get(), m) || !sendBuffer(sock_.get(), desc, handle) ||
        !changed_.wait_for(l, std::chrono::seconds(10), [&] { return failed_ || importReply_; })) {
        fail();
        ImportResult timedOut;
        timedOut.status = -ETIMEDOUT;
        return timedOut;
    }
    if (failed_) return ImportResult();
    ImportResult reply = std::move(*importReply_);
    importRequest_ = 0;
    importReply_.reset();
    return reply;
}

std::optional<unsigned> Bridge::lookup(const NativeHandle& handle) {
    std::lock_guard l(mu_);
    // Modern dma-buf inodes survive a Qualcomm mapper import even if handle ints change.
    struct stat incoming{};
    if (!handle.fds.empty() && !fstat(handle.fds[0].get(), &incoming)) {
        std::optional<unsigned> match;
        for (unsigned i = 0; i < slots_.size(); ++i) {
            const auto& slot = slots_[i];
            struct stat recorded{};
            if (!slot.ready || slot.handle.fds.empty() || fstat(slot.handle.fds[0].get(), &recorded)) continue;
            if (incoming.st_dev != recorded.st_dev || incoming.st_ino != recorded.st_ino) continue;
            if (match) { match.reset(); break; }
            match = i;
        }
        if (match) return match;
    }
    int best = -1, bestN = -1, second = -1;
    for (unsigned i = 0; i < slots_.size(); ++i) {
        if (!slots_[i].ready) continue;
        int n = intMatches(slots_[i].handle, handle);
        if (n > bestN) { second = bestN; bestN = n; best = int(i); } else if (n > second) second = n;
    }
    if (best < 0 || bestN < int(handle.ints.size()) - 8 || bestN == second) { LOGI("client target matches no host slot"); return std::nullopt; }
    static int n = 0; if (n++ < 8) LOGI("client target -> slot %d (%d/%zu ints)", best, bestN, handle.ints.size());
    return unsigned(best);
}

Fd Bridge::present(unsigned slot, int acquire, uint32_t dataspace) {
    std::unique_lock l(mu_);
    if (failed_ || slot >= slots_.size() || !slots_[slot].ready) return Fd{};
    uint64_t seq = ++sequence_; waitingFor_ = seq; gotPresent_ = false;
    Message m{.op = Op::Submit, .slot = slot, .sequence = seq, .timeNs = rhpresent::clockNs(), .data = {dataspace}};
    if (!rhpresent::sendPacket(sock_.get(), m, acquire)) { fail(); return Fd{}; }
    // bounded wait for the host's present fence (bring-up; a production path would return an early fence)
    if (!changed_.wait_for(l, std::chrono::milliseconds(100), [&] { return failed_ || gotPresent_; })) { waitingFor_ = 0; return Fd{}; }
    waitingFor_ = 0;
    return std::move(presented_);
}

void Bridge::resetDisplay() {
    std::lock_guard l(mu_);
    for (auto& sl : slots_) sl = Slot{};
    if (!failed_ && !rhpresent::sendPacket(sock_.get(), Message{.op = Op::ResetDisplay})) fail();
}

bool Bridge::setLayerBuffer(uint64_t layerId, uint32_t slot, const AHardwareBuffer_Desc& desc, const NativeHandle& handle) {
    std::lock_guard l(mu_);
    if (failed_) return false;
    Message m{.op = Op::LayerBuffer, .slot = slot, .sequence = layerId,
              .data = {desc.width, desc.height, desc.layers, desc.format,
                       uint32_t(desc.usage), uint32_t(desc.usage >> 32)}};
    if (!rhpresent::sendPacket(sock_.get(), m) || !sendBuffer(sock_.get(), desc, handle)) {
        fail();
        return false;
    }
    return true;
}

bool Bridge::updateLayerState(const LayerCommit& layer, int acquireFence) {
    std::lock_guard l(mu_);
    if (failed_) return false;
    uint32_t flagsSlot = (layer.blendMode & 0xffu) | ((layer.transform & 0xffu) << 8) |
                         (layer.isSolidColor ? rhpresent::kLayerSolidColor : 0u) |
                         (layer.visible ? rhpresent::kLayerVisible : 0u) |
                         (layer.dirtyProto ? rhpresent::kLayerDirtyProto : 0u) |
                         (layer.dirtyProto && layer.bufferUpdated ? rhpresent::kLayerBufferUpdated : 0u);
    uint32_t d4 = rhpresent::pack16(layer.srcLeft, layer.srcTop);
    uint32_t d5 = rhpresent::pack16(layer.srcRight, layer.srcBottom);
    if (layer.isSolidColor) {
        d4 = 0;
        std::memcpy(&d5, &layer.b, sizeof(float));
    }
    Message m{
        .op = Op::LayerState,
        .slot = flagsSlot,
        .sequence = layer.layerId,
        .data = {
            layer.bufferSlot,
            uint32_t(layer.zOrder),
            rhpresent::pack16(layer.dstLeft, layer.dstTop),
            rhpresent::pack16(layer.dstRight, layer.dstBottom),
            d4,
            d5,
        },
        .coords = {layer.alpha, layer.r, layer.g},
    };
    if (!rhpresent::sendPacket(sock_.get(), m, acquireFence)) {
        fail();
        return false;
    }
    return true;
}

void Bridge::destroyLayer(uint64_t layerId) {
    std::lock_guard l(mu_);
    if (!failed_ && !rhpresent::sendPacket(sock_.get(), Message{.op = Op::LayerDestroy, .sequence = layerId})) {
        fail();
    }
}

Fd Bridge::commitLayers(uint32_t displayW, uint32_t displayH, uint32_t layerCount) {
    std::unique_lock l(mu_);
    if (failed_) return Fd{};
    uint64_t seq = ++sequence_;
    waitingFor_ = seq;
    gotPresent_ = false;
    Message m{.op = Op::CommitLayers, .sequence = seq, .timeNs = rhpresent::clockNs(),
              .data = {displayW, displayH, layerCount}};
    if (!rhpresent::sendPacket(sock_.get(), m)) {
        fail();
        return Fd{};
    }
    if (!changed_.wait_for(l, std::chrono::milliseconds(250), [&] { return failed_ || gotPresent_; })) {
        waitingFor_ = 0;
        return Fd{};
    }
    waitingFor_ = 0;
    return std::move(presented_);
}

void Bridge::setVsync(bool enabled, std::function<void(int64_t)> tick) {
    std::lock_guard l(mu_);
    tick_ = std::move(tick);
    if (!failed_ && !rhpresent::sendPacket(sock_.get(), Message{.op = Op::Subscribe, .data = {enabled ? 1u : 0u}})) fail();
}

void Bridge::receive() {
    int s; { std::lock_guard l(mu_); s = sock_.get(); }
    for (;;) {
        Message m; Fd fd;
        if (rhpresent::receivePacket(s, m, fd, true) != Receive::Ok) break;
        if (m.op == Op::Allocated && !fd && m.slot < slots_.size()) {
            NativeHandle h; uint32_t w = 0, ht = 0, st = 0;
            if (!recvBuffer(s, h, w, ht, st)) break;
            std::lock_guard l(mu_);
            Slot& sl = slots_[m.slot];
            if (!sl.allocated || sl.ready) break;
            sl.handle = std::move(h); sl.width = w; sl.height = ht; sl.stride = st; sl.ready = true; changed_.notify_all();
        } else if (m.op == Op::BufferReply && !fd) {
            bool hasHandle;
            {
                std::lock_guard l(mu_);
                if (!bufferRequest_ || m.sequence != bufferRequest_ || bufferReply_) break;
                hasHandle = waitingForHandle_ && m.data[0] == 0;
            }
            BufferReply reply{.status = int32_t(m.data[0]), .handle = {}};
            if (hasHandle && !recvBuffer(s, reply.handle, reply.width, reply.height, reply.stride)) break;
            std::lock_guard l(mu_);
            bufferReply_ = std::move(reply);
            changed_.notify_all();
        } else if (m.op == Op::ImportReply) {
            std::lock_guard l(mu_);
            if (!importRequest_ || m.sequence != importRequest_ || importReply_) break;
            ImportResult reply{
                .status = int32_t(m.data[0]),
                .passedMask = m.slot,
                .eglError = m.data[1],
                .vkResult = int32_t(m.data[2]),
                .presentStatus = m.data[3],
                .ahbRc = int32_t(m.data[4]),
                .hostStride = m.data[5],
                .presentFence = std::move(fd),
            };
            importReply_ = std::move(reply);
            changed_.notify_all();
        } else if (m.op == Op::Presented) {
            std::lock_guard l(mu_);
            if (m.sequence == waitingFor_) { presented_ = std::move(fd); gotPresent_ = true; changed_.notify_all(); }
        } else if (m.op == Op::Vsync) {
            std::function<void(int64_t)> t; { std::lock_guard l(mu_); t = tick_; }
            if (t) t(m.timeNs);
        } else if (m.op == Op::Motion && !fd) {
            injectMotion(m);
        }   // Release: the composer hands SurfaceFlinger the present fence, which releases the previous target
    }
    std::lock_guard l(mu_);
    fail();
}
}  // namespace rhgraphics
