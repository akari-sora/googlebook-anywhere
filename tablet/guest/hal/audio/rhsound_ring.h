// SPDX-License-Identifier: Apache-2.0
// The sound link between the guest's audio HAL (guest/hal/audio/rhsound.cpp) and the host app's player
// (tools/tab/probe-r12/rhsound_host.cpp). The host makes one memfd ring per connection and passes it over an abstract
// SOCK_SEQPACKET socket (same uid only); samples, positions and the wake-up word then live in shared memory, and the
// socket carries only start / stop. Nothing on either side runs while the guest's output is in standby.
#pragma once
#include <errno.h>
#include <linux/futex.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace rhsound {

constexpr char kSocket[] = "dev.iml1s.googlebook.rehostboot.sound";
constexpr uint32_t kMagic = 0x31534852;  // "RHS1"
constexpr uint32_t kRate = 48000, kChannels = 2, kFrameBytes = 4;  // PCM16 interleaved
constexpr uint32_t kMinFrames = 960, kMaxFrames = 48000;           // ring size a client may ask for: 20 ms .. 1 s
constexpr size_t kDataOffset = 4096;

enum Op : uint32_t { kHello = 1, kStart = 2, kStop = 3 };
struct Msg {
    uint32_t op;
    uint32_t arg;  // kHello: ring size in frames
};

// Frame counters never wrap. The writer owns wr / flushTo / wantRd, the host owns the rest.
struct Ring {
    uint32_t magic, frames;
    alignas(64) std::atomic<uint64_t> wr;       // frames written
    std::atomic<uint64_t> flushTo;              // the host skips everything before this frame
    std::atomic<uint64_t> wantRd;               // the writer sleeps until rd reaches this (0: nobody waits)
    alignas(64) std::atomic<uint64_t> rd;       // frames taken by the host
    std::atomic<uint32_t> wake;                 // futex word, bumped when wantRd is reached
    std::atomic<uint32_t> posSeq;               // seqlock over the pair below (odd: being written)
    std::atomic<int64_t> posFrame, posNs;       // this ring frame was heard at this CLOCK_MONOTONIC time (0: unknown)
    std::atomic<uint32_t> underruns;            // times the host ran dry while playing
    std::atomic<uint64_t> underrunFrames;       // silence it played instead
};
static_assert(sizeof(Ring) <= kDataOffset && std::atomic<uint64_t>::is_always_lock_free);

inline int64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t(t.tv_sec) * 1000000000LL + t.tv_nsec;
}
inline void sleepUntil(int64_t ns) {
    timespec t{time_t(ns / 1000000000LL), long(ns % 1000000000LL)};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) {}
}
inline int64_t framesToNs(int64_t f) { return f * 1000000000LL / kRate; }
inline socklen_t address(sockaddr_un* a) {
    memset(a, 0, sizeof *a);
    a->sun_family = AF_UNIX;
    memcpy(a->sun_path + 1, kSocket, sizeof kSocket - 1);
    return socklen_t(offsetof(sockaddr_un, sun_path) + sizeof kSocket);
}

// The writing end, used by one thread (the HAL's stream worker; the tone test uses the same code). write() takes the
// time the sound takes, like a sound card: it blocks on the ring, and paces by the clock (dropping the sound) while the
// host is away or its player is held, so the guest's mixer never stalls.
class Writer {
  public:
    // pace: the first ring full after a start takes the time the sound takes. Without it the guest's mixer fills the ring
    // at double speed out of the app's own buffer (40 ms for a page's tone), then has nothing to mix and sleeps.
    explicit Writer(uint32_t ringFrames, bool pace = true)
        : frames_(std::clamp(ringFrames, kMinFrames, kMaxFrames)), pace_(pace) {}
    ~Writer() { disconnect(); }
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    void start() {
        running_ = true;
        starting_ = true;
        filled_ = pace_ ? 0 : frames_;
        startedNs_ = nowNs();
        if (connect()) {
            startRd_ = ring_->rd.load(std::memory_order_acquire);
            send(kStart);
        }
    }
    void stop() {
        running_ = false;
        stoppedNs_ = nowNs();
        if (ring_) send(kStop);
    }
    // Drop what is queued (after a stop, or while held).
    void flush() {
        if (ring_) ring_->flushTo.store(wr_, std::memory_order_release);
        clockNs_ = 0;
        heard_ = int64_t(total_);
    }

    void write(const void* data, uint32_t n) {
        if (!ring_ && running_ && connect()) send(kStart);
        if (!ring_) return drop(n);
        if (held_) {
            // Held: the host's callback does not run. It moves rd again as soon as it does (it jumps to flushTo).
            if (ring_->rd.load(std::memory_order_acquire) == heldRd_) {
                if (gone()) disconnect();
                return drop(n);
            }
            held_ = false;
            clockNs_ = 0;
        }
        if (filled_ < frames_) {
            filled_ += n;
            sleepUntil(startedNs_ + framesToNs(std::min(filled_, frames_)));
        }
        auto* p = static_cast<const uint8_t*>(data);
        uint32_t left = n;
        // A player that has to be opened needs longer for its first callback than one that runs.
        int64_t deadline = nowNs() + framesToNs(frames_) + (starting_ ? 1500000000LL : 250000000LL);
        while (left) {
            uint32_t k = std::min(left, space());
            if (k) {
                uint32_t at = uint32_t(wr_ % frames_), a = std::min(k, frames_ - at);
                uint8_t* d = reinterpret_cast<uint8_t*>(ring_) + kDataOffset;
                memcpy(d + size_t(at) * kFrameBytes, p, size_t(a) * kFrameBytes);
                memcpy(d, p + size_t(a) * kFrameBytes, size_t(k - a) * kFrameBytes);
                p += size_t(k) * kFrameBytes;
                left -= k;
                wr_ += k;
                total_ += k;
                ring_->wr.store(wr_, std::memory_order_release);
                continue;
            }
            if (!waitForRoom(std::min(left, frames_), deadline)) {
                held_ = true;
                heldRd_ = ring_->rd.load(std::memory_order_acquire);
                ring_->flushTo.store(wr_, std::memory_order_release);
                if (gone()) disconnect();
                holds_++;
                return drop(left);
            }
        }
        starting_ = false;
    }

    // Frame of everything given to write() that is heard at *ns, never going back. false: not known yet, for half a
    // second after a start at most while the host takes the sound; the guest's mixer waits for the end of a sound here.
    bool position(int64_t* frame, int64_t* ns) {
        int64_t f = 0, t = 0;
        if (ring_ && !held_) {
            for (int i = 0; i < 8; i++) {
                uint32_t s = ring_->posSeq.load(std::memory_order_acquire);
                f = ring_->posFrame.load(std::memory_order_relaxed);
                t = ring_->posNs.load(std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_acquire);
                if (!(s & 1) && s == ring_->posSeq.load(std::memory_order_relaxed)) break;
                t = 0;
            }
            int64_t now = nowNs();
            uint64_t rd = ring_->rd.load(std::memory_order_acquire);
            if (!running_ && now - stoppedNs_ > framesToNs(frames_) + 200000000LL) {
                f = int64_t(wr_);  // stopped, and the host's own buffer is long empty
                t = now;
            } else if (now - std::max(t, startedNs_) > 500000000LL && rd != startRd_) {
                f = int64_t(rd) - int64_t(frames_);  // the host takes the sound and names no position: a ring's worth behind
                t = now;
            } else if (t <= startedNs_) {
                return false;  // none since the last start
            }
            f += int64_t(total_ - wr_);
        } else {
            t = nowNs();
            f = int64_t(total_) - (clockNs_ > t ? (clockNs_ - t) * kRate / 1000000000LL : 0);
        }
        heard_ = std::clamp<int64_t>(f, heard_, int64_t(total_));
        *frame = heard_;
        *ns = t;
        return true;
    }

    bool connected() const { return ring_ != nullptr; }
    bool held() const { return held_; }
    uint32_t holds() const { return holds_; }
    uint64_t dropped() const { return dropped_; }
    uint32_t ringFrames() const { return frames_; }
    uint32_t queued() const { return ring_ && !held_ ? frames_ - space() : 0; }
    const Ring* ring() const { return ring_; }

  private:
    uint32_t space() const {
        uint64_t rd = std::max(ring_->rd.load(std::memory_order_seq_cst), ring_->flushTo.load(std::memory_order_relaxed));
        uint64_t used = wr_ - rd;
        return used >= frames_ ? 0 : frames_ - uint32_t(used);
    }
    bool waitForRoom(uint32_t need, int64_t deadline) {
        for (;;) {
            uint32_t seen = ring_->wake.load(std::memory_order_seq_cst);
            ring_->wantRd.store(wr_ + need - frames_, std::memory_order_seq_cst);
            if (space() >= need) break;
            int64_t left = deadline - nowNs();
            if (left <= 0) {
                ring_->wantRd.store(0, std::memory_order_relaxed);
                return false;
            }
            timespec ts{time_t(left / 1000000000LL), long(left % 1000000000LL)};
            syscall(__NR_futex, &ring_->wake, FUTEX_WAIT, seen, &ts, nullptr, 0);
        }
        ring_->wantRd.store(0, std::memory_order_relaxed);
        return true;
    }
    void drop(uint32_t n) {
        int64_t now = nowNs();
        if (clockNs_ < now - 1000000000LL) clockNs_ = now;
        clockNs_ += framesToNs(n);
        total_ += n;
        dropped_ += n;
        // Stay one ring ahead of the clock, as a real card would.
        int64_t until = clockNs_ - framesToNs(frames_);
        if (until > now) sleepUntil(until);
    }
    bool connect() {
        if (ring_) return true;
        int64_t now = nowNs();
        if (now < nextTryNs_) return false;
        nextTryNs_ = now + 1000000000LL;
        int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (s < 0) return false;
        timeval tv{0, 500000};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        sockaddr_un a;
        socklen_t len = address(&a);
        Msg hello{kHello, frames_};
        int fd = -1;
        if (!::connect(s, reinterpret_cast<sockaddr*>(&a), len) && ::send(s, &hello, sizeof hello, MSG_NOSIGNAL) == sizeof hello)
            fd = receiveFd(s);
        size_t bytes = kDataOffset + size_t(frames_) * kFrameBytes;
        void* m = fd >= 0 ? mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
        if (fd >= 0) close(fd);
        if (m == MAP_FAILED) {
            close(s);
            return false;
        }
        ring_ = static_cast<Ring*>(m);
        if (ring_->magic != kMagic || ring_->frames != frames_) {
            munmap(m, bytes);
            ring_ = nullptr;
            close(s);
            return false;
        }
        sock_ = s;
        wr_ = startRd_ = 0;
        held_ = false;
        starting_ = true;
        return true;
    }
    void disconnect() {
        if (!ring_) return;
        munmap(ring_, kDataOffset + size_t(frames_) * kFrameBytes);
        ring_ = nullptr;
        close(sock_);
        sock_ = -1;
        held_ = false;
    }
    void send(Op op) {
        Msg m{op, 0};
        if (::send(sock_, &m, sizeof m, MSG_NOSIGNAL) != sizeof m) disconnect();
    }
    bool gone() const {
        pollfd p{sock_, POLLIN, 0};
        return poll(&p, 1, 0) > 0;  // the host never sends after the hello: anything here is a hang-up
    }
    static int receiveFd(int s) {
        Msg m{};
        iovec v{&m, sizeof m};
        alignas(cmsghdr) char c[CMSG_SPACE(sizeof(int))] = {};
        msghdr h{};
        h.msg_iov = &v;
        h.msg_iovlen = 1;
        h.msg_control = c;
        h.msg_controllen = sizeof c;
        if (recvmsg(s, &h, MSG_CMSG_CLOEXEC) != sizeof m) return -1;
        cmsghdr* x = CMSG_FIRSTHDR(&h);
        if (!x || x->cmsg_level != SOL_SOCKET || x->cmsg_type != SCM_RIGHTS) return -1;
        int fd;
        memcpy(&fd, CMSG_DATA(x), sizeof fd);
        return fd;
    }

    const uint32_t frames_;
    const bool pace_;
    uint32_t filled_ = UINT32_MAX;  // frames given since the start, up to the first full ring
    Ring* ring_ = nullptr;
    int sock_ = -1;
    bool running_ = false, starting_ = false, held_ = false;
    uint64_t wr_ = 0, total_ = 0, dropped_ = 0, heldRd_ = 0, startRd_ = 0;
    int64_t heard_ = 0, clockNs_ = 0, nextTryNs_ = 0, startedNs_ = 0, stoppedNs_ = 0;
    uint32_t holds_ = 0;
};

}  // namespace rhsound
