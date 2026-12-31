// SPDX-License-Identifier: Apache-2.0
// Host end of the guest's sound (guest end: guest/hal/audio/rhsound.cpp, on when ro.rh.sound=1): plays the shared ring
// (guest/hal/audio/rhsound_ring.h) with AAudio inside the app, so Android treats it as this app's media sound (volume
// keys, mute, routing; it asks for no audio focus, so another app's music plays on beside it). librhsound.so is loaded only when the switch is on; loading it starts
// the listener. While the guest's output is in standby the stream is stopped and one thread sleeps in poll(); after
// 30 s the stream is closed. While the app is not on the screen its sound is held (hold(), from SlotMain).
#include <aaudio/AAudio.h>
#include <android/log.h>
#include <fcntl.h>
#include <sys/eventfd.h>
#include <sys/system_properties.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include "../../../guest/hal/audio/rhsound_ring.h"

namespace rhsound {
#define SLOGI(...) __android_log_print(ANDROID_LOG_INFO, "RHSound", __VA_ARGS__)
#define SLOGW(...) __android_log_print(ANDROID_LOG_WARN, "RHSound", __VA_ARGS__)

constexpr int32_t kCallbackFrames = 480;  // 10 ms: 100 wake-ups a second while playing, whatever the device's burst is
constexpr int kCloseAfterMs = 30000;
constexpr int kMaxServed = 4;  // the guest's audio server needs one or two; each costs a thread and a ring
constexpr timeval kHelloWait{2, 0};
constexpr int64_t kNoPosition = kRate / 5;  // frames the device may take without a usable position before ours counts: 200 ms
constexpr int64_t kFarthest = kRate / 2;    // a position further behind what was written belongs to another count
// debug.rhsound.pos at load, for a test on an emulator, whose device does none of it. From the second start on the device's
// position is 1: an error, 2: counted from 0 again, 3: the last one for good. Anything else: as it is.
static int gBadPosition;
static std::atomic<int> gPlaying;  // players the guest started and has not stopped (ro.rh.keep asks)

static std::atomic<bool> held{false};
static std::mutex eventsMu;
static std::set<int> events;  // one per player: something changed, look

class Player {
  public:
    explicit Player(uint32_t frames) : frames_(frames), event_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
        std::lock_guard l(eventsMu);
        events.insert(event_);
    }
    ~Player() {
        {
            std::lock_guard l(eventsMu);
            events.erase(event_);
        }
        closeStream();
        if (ring_) munmap(ring_, bytes());
        close(event_);
    }
    // The ring's memfd for the guest, -1 on failure. Sealed: a shrunk file would crash the playing thread.
    int makeRing() {
        int fd = int(syscall(__NR_memfd_create, "rhsound", MFD_CLOEXEC | MFD_ALLOW_SEALING));
        if (fd < 0) return -1;
        void* m = ftruncate(fd, off_t(bytes())) ? MAP_FAILED : mmap(nullptr, bytes(), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m == MAP_FAILED || fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL)) {
            if (m != MAP_FAILED) munmap(m, bytes());
            close(fd);
            return -1;
        }
        ring_ = new (m) Ring{};
        ring_->magic = kMagic;
        ring_->frames = frames_;
        return fd;
    }
    void start() {
        if (!playing_) ++gPlaying;
        playing_ = true;
        run();
    }
    void stop() {
        if (playing_) --gPlaying;
        playing_ = false;
        halt();
    }
    // Called when event() is set: the output went away (headset pulled, audio server restarted: open the new default
    // one), or the app was left or came back. Held, the guest's HAL sees that nothing reads its ring and drops the sound
    // at the speed of the clock, as without a player.
    void onEvent() {
        if (verdict_.load(std::memory_order_acquire)) {
            sayPosition();
            verdict_.store(false, std::memory_order_release);   // only now may decide() write saw_ again
        }
        if (lost_.exchange(false)) closeStream();
        if (held) halt();
        else if (playing_) run();
    }
    void run() {
        if (running_ || held || (!stream_ && !openStream())) return;
        began_ = rd_;
        gaps_[0] = '\0';
        startNs_ = nowNs();
        ++starts_;
        fresh_.store(true, std::memory_order_release);
        aaudio_result_t r = AAudioStream_requestStart(stream_);
        if (r != AAUDIO_OK) SLOGW("start: %s", AAudio_convertResultToText(r));
        running_ = true;
    }
    void halt() {
        if (!running_) return;
        running_ = false;
        aaudio_result_t r = AAudioStream_requestStop(stream_);
        SLOGI("stopped (%s): played %llu ms, peak %d/%d, ran dry at ms:%s, underruns so far %u (%llu frames), device xruns %d, buffer %d frames",
              AAudio_convertResultToText(r), (unsigned long long)(rd_ - began_) * 1000 / kRate, peak_[0], peak_[1],
              gaps_[0] ? gaps_ : " never", ring_->underruns.load(), (unsigned long long)ring_->underrunFrames.load(),
              AAudioStream_getXRunCount(stream_), AAudioStream_getBufferSizeInFrames(stream_));
        peak_[0] = peak_[1] = 0;
    }
    void closeStream() {
        running_ = false;
        if (!stream_) return;
        AAudioStream_close(stream_);  // returns after the last callback
        stream_ = nullptr;
    }
    // How long the control thread may sleep: for good, unless a stream waits to be closed or to be opened again.
    int pollMs() const { return stream_ && !running_ ? kCloseAfterMs : !stream_ && playing_ && !held ? 1000 : -1; }
    void onTimeout() {
        if (playing_ && !held) return run();
        closeStream();
        SLOGI("output closed after %d s without sound", kCloseAfterMs / 1000);
    }
    int event() const { return event_; }

  private:
    size_t bytes() const { return kDataOffset + size_t(frames_) * kFrameBytes; }

    bool openStream() {
        int64_t t0 = nowNs();
        AAudioStreamBuilder* b = nullptr;
        if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
        AAudioStreamBuilder_setSampleRate(b, kRate);
        AAudioStreamBuilder_setChannelCount(b, kChannels);
        AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
        AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
        AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_MEDIA);
        AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
        AAudioStreamBuilder_setFramesPerDataCallback(b, kCallbackFrames);
        AAudioStreamBuilder_setDataCallback(b, [](AAudioStream* s, void* self, void* out, int32_t n) {
            static_cast<Player*>(self)->fill(s, static_cast<int16_t*>(out), uint32_t(n));
            return aaudio_data_callback_result_t(AAUDIO_CALLBACK_RESULT_CONTINUE);
        }, this);
        AAudioStreamBuilder_setErrorCallback(b, [](AAudioStream*, void* self, aaudio_result_t e) {
            SLOGW("output lost: %s", AAudio_convertResultToText(e));
            static_cast<Player*>(self)->lost_ = true;
            eventfd_write(static_cast<Player*>(self)->event_, 1);
        }, this);
        // Before the first callback can run: its counters restart with the stream.
        written_ = 0;
        device_ = -1;
        xruns_ = 0;
        primed_ = dry_ = false;
        segs_ = 0;
        aaudio_result_t r = AAudioStreamBuilder_openStream(b, &stream_);
        AAudioStreamBuilder_delete(b);
        if (r != AAUDIO_OK) {
            SLOGW("open: %s", AAudio_convertResultToText(r));
            stream_ = nullptr;
            return false;
        }
        burst_ = AAudioStream_getFramesPerBurst(stream_);
        AAudioStream_setBufferSizeInFrames(stream_, std::max(2 * burst_, kCallbackFrames + burst_));
        SLOGI("output open in %.1f ms: %d Hz, burst %d, buffer %d of %d frames, performance mode %d, sharing %d, device %d",
              double(nowNs() - t0) / 1e6, AAudioStream_getSampleRate(stream_), burst_,
              AAudioStream_getBufferSizeInFrames(stream_), AAudioStream_getBufferCapacityInFrames(stream_),
              AAudioStream_getPerformanceMode(stream_), AAudioStream_getSharingMode(stream_),
              AAudioStream_getDeviceId(stream_));
        return true;
    }

    // Real-time thread: no locks, no allocation, no log.
    void fill(AAudioStream* s, int16_t* out, uint32_t n) {
        if (fresh_.exchange(false, std::memory_order_acquire)) {
            moved_ = from_ = written_;
            lastNs_ = startNs_;
            kind_ = told_ = 0;
        }
        uint64_t wr = ring_->wr.load(std::memory_order_acquire), skip = ring_->flushTo.load(std::memory_order_acquire);
        if (skip > rd_ && skip <= wr) {
            rd_ = skip;
            primed_ = dry_ = false;
        }
        uint64_t avail = wr - rd_;
        if (avail > frames_) {  // not a state our writer makes: drop it rather than read outside
            rd_ = wr;
            avail = 0;
            primed_ = dry_ = false;
        }
        // A full ring, not half of it: the writer keeps it full anyway, so waiting costs no delay later, and the server
        // writes slowly at first (half a ring ran dry 110 to 160 ms after nearly every start).
        if (!primed_ && avail == frames_) {
            primed_ = true;
            dry_ = false;
        }
        uint32_t k = primed_ ? uint32_t(std::min<uint64_t>(avail, n)) : 0;
        if (k) {
            mark(written_, rd_, true);
            uint32_t at = uint32_t(rd_ % frames_), a = std::min(k, frames_ - at);
            auto* d = reinterpret_cast<const int16_t*>(reinterpret_cast<const uint8_t*>(ring_) + kDataOffset);
            memcpy(out, d + at * kChannels, size_t(a) * kFrameBytes);
            memcpy(out + a * kChannels, d, size_t(k - a) * kFrameBytes);
            for (uint32_t i = 0; i < k * kChannels; i++) peak_[i & 1] = std::max(peak_[i & 1], std::abs(int(out[i])));
            rd_ += k;
        }
        if (k < n) {
            memset(out + size_t(k) * kChannels, 0, size_t(n - k) * kFrameBytes);
            mark(written_ + k, rd_, false);
            if (primed_) {
                ring_->underruns.fetch_add(1, std::memory_order_relaxed);
                if (size_t at = strlen(gaps_); at + 12 < sizeof gaps_)
                    snprintf(gaps_ + at, sizeof gaps_ - at, " %u", unsigned((rd_ - began_) * 1000 / kRate));
                primed_ = false;
                dry_ = true;
            }
            if (dry_) ring_->underrunFrames.fetch_add(n - k, std::memory_order_relaxed);
        }
        written_ += n;
        ring_->rd.store(rd_, std::memory_order_seq_cst);
        uint64_t want = ring_->wantRd.load(std::memory_order_seq_cst);
        if (want && rd_ >= want) {
            ring_->wantRd.store(0, std::memory_order_relaxed);
            ring_->wake.fetch_add(1, std::memory_order_seq_cst);
            syscall(__NR_futex, &ring_->wake, FUTEX_WAKE, 1, nullptr, nullptr, 0);
        }
        position(s);
        int32_t x = AAudioStream_getXRunCount(s);
        if (x > xruns_) {
            xruns_ = x;
            AAudioStream_setBufferSizeInFrames(s, AAudioStream_getBufferSizeInFrames(s) + burst_);
        }
    }

    // The guest's mixer ends a sound only when the position has reached its last frame, so there must be one after every
    // start: the device's, or when that gave nothing usable for 200 ms of callbacks, what was written less the stream's
    // own buffer, until the device's moves again. The guest's end never goes back.
    void position(AAudioStream* s) {
        int64_t f = 0, t = 0;
        aaudio_result_t e = AAudioStream_getTimestamp(s, CLOCK_MONOTONIC, &f, &t);
        if (gBadPosition && starts_ > 1) {
            if (gBadPosition == 1) e = AAUDIO_ERROR_INVALID_STATE;
            else f = gBadPosition == 2 ? f - from_ : device_;
        }
        if (e == AAUDIO_OK && t > lastNs_ && f > device_ && f <= written_ && written_ - f <= kFarthest && publish(f, t)) {
            device_ = f;
            moved_ = written_;
            return decide(1, e, f, t);
        }
        if (written_ - moved_ <= kNoPosition) return;
        publish(written_ - AAudioStream_getBufferSizeInFrames(s), nowNs());
        decide(2, e, f, t);
    }
    // Whose position counts, told once per start and again when it changes (at most three times): the control thread logs it.
    void decide(int kind, aaudio_result_t e, int64_t f, int64_t t) {
        if (kind == kind_ || told_ == 3 || verdict_.load(std::memory_order_acquire)) return;
        kind_ = kind;
        ++told_;
        saw_ = {kind, e, f, device_, segs_ ? seg_[segs_ > kSegs ? segs_ % kSegs : 0].stream : -1, written_, t - startNs_};
        verdict_.store(true, std::memory_order_release);
        eventfd_write(event_, 1);
    }
    void sayPosition() const {
        const Saw& w = saw_;
        if (w.kind == 1) SLOGI("position: device");
        else if (w.error != AAUDIO_OK) SLOGW("position: ours (error %d, %s)", w.error, AAudio_convertResultToText(w.error));
        else SLOGW("position: ours (frame %lld, last good %lld, oldest segment %lld, written %lld, %lld ms from the start)",
                   (long long)w.frame, (long long)w.good, (long long)w.oldest, (long long)w.written, (long long)w.ns / 1000000);
    }

    // Which ring frame a frame of the output stream carried: a new segment whenever sound starts, stops or jumps.
    struct Seg {
        int64_t stream, ring;
        bool moving;
    };
    void mark(int64_t stream, uint64_t ring, bool moving) {
        if (segs_) {
            const Seg& l = seg_[(segs_ - 1) % kSegs];
            if (l.moving == moving && int64_t(ring) == (moving ? l.ring + stream - l.stream : l.ring)) return;
        }
        seg_[segs_++ % kSegs] = {stream, int64_t(ring), moving};
    }
    bool publish(int64_t streamFrame, int64_t ns) {
        for (uint32_t i = 0; i < std::min(segs_, kSegs); i++) {
            const Seg& g = seg_[(segs_ - 1 - i) % kSegs];
            if (g.stream > streamFrame) continue;
            int64_t f = g.moving ? g.ring + streamFrame - g.stream : g.ring;
            uint32_t q = ring_->posSeq.load(std::memory_order_relaxed);
            ring_->posSeq.store(q + 1, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            ring_->posFrame.store(std::min<int64_t>(f, int64_t(rd_)), std::memory_order_relaxed);
            ring_->posNs.store(ns, std::memory_order_relaxed);
            ring_->posSeq.store(q + 2, std::memory_order_release);
            lastNs_ = ns;
            return true;
        }
        return false;
    }

    static constexpr uint32_t kSegs = 16;
    const uint32_t frames_;
    const int event_;
    Ring* ring_ = nullptr;
    AAudioStream* stream_ = nullptr;
    bool playing_ = false;             // the guest wants to be heard
    bool running_ = false;             // and the stream was started
    std::atomic<bool> lost_{false};
    std::atomic<bool> fresh_{false};   // a start the callback has not seen yet
    std::atomic<bool> verdict_{false}; // saw_ is new, to be logged
    int64_t startNs_ = 0;
    int starts_ = 0;
    int32_t burst_ = 0;
    // The callback's own state (the control thread touches it only while no callback can run, or to log it).
    uint64_t rd_ = 0;
    int64_t written_ = 0;
    int32_t xruns_ = 0;
    int peak_[2] = {};
    uint64_t began_ = 0;   // rd_ when this playing started
    char gaps_[96] = {};   // where in it the ring ran dry, for the log
    bool primed_ = false;  // enough queued to play
    bool dry_ = false;     // ran out while playing, waiting to be primed again
    Seg seg_[kSegs] = {};
    uint32_t segs_ = 0;
    int64_t device_ = -1;  // the last usable frame the device named
    int64_t moved_ = 0;    // written_ then, or at the start
    int64_t from_ = 0;     // written_ at the start
    int64_t lastNs_ = 0;   // time of the last position given to the guest, or of the start
    int kind_ = 0, told_ = 0;
    struct Saw {
        int kind;
        aaudio_result_t error;
        int64_t frame, good, oldest, written, ns;
    } saw_ = {};
};

static void serve(int c, pid_t pid) {
    Msg m{};
    // For the first word only: later poll() waits, and recv() has something to read.
    if (setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &kHelloWait, sizeof kHelloWait)) return;
    if (recv(c, &m, sizeof m, 0) != sizeof m || m.op != kHello || m.arg < kMinFrames || m.arg > kMaxFrames) return;
    auto player = std::make_unique<Player>(m.arg);
    int fd = player->makeRing();
    if (fd < 0) {
        SLOGW("no ring for pid %d: %s", pid, strerror(errno));
        return;
    }
    iovec v{&m, sizeof m};
    alignas(cmsghdr) char ctl[CMSG_SPACE(sizeof(int))] = {};
    msghdr h{};
    h.msg_iov = &v;
    h.msg_iovlen = 1;
    h.msg_control = ctl;
    h.msg_controllen = sizeof ctl;
    cmsghdr* x = CMSG_FIRSTHDR(&h);
    x->cmsg_level = SOL_SOCKET;
    x->cmsg_type = SCM_RIGHTS;
    x->cmsg_len = CMSG_LEN(sizeof fd);
    memcpy(CMSG_DATA(x), &fd, sizeof fd);
    bool ok = sendmsg(c, &h, MSG_NOSIGNAL) == sizeof m;
    close(fd);
    if (!ok) return;
    SLOGI("guest sound connected: pid %d, ring %u frames (%u ms)", pid, m.arg, m.arg * 1000 / kRate);
    for (;;) {
        pollfd p[2] = {{c, POLLIN, 0}, {player->event(), POLLIN, 0}};
        int n = poll(p, 2, player->pollMs());
        if (n < 0 && errno != EINTR) break;
        if (n == 0) {
            player->onTimeout();
            continue;
        }
        if (n > 0 && p[1].revents) {
            eventfd_t e;
            eventfd_read(player->event(), &e);
            player->onEvent();
        }
        if (n > 0 && p[0].revents) {
            if (recv(c, &m, sizeof m, 0) != sizeof m) break;
            if (m.op == kStart) player->start();
            if (m.op == kStop) player->stop();
        }
    }
    player->stop();
    SLOGI("guest sound disconnected: pid %d", pid);
}

// The app left the screen (true) or is back.
void hold(bool on) {
    if (held.exchange(on) == on) return;
    SLOGI("%s", on ? "held: the app is not on the screen" : "no longer held");
    std::lock_guard l(eventsMu);
    for (int e : events) eventfd_write(e, 1);
}

static int listenHere() {
    int ls = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    sockaddr_un a;
    socklen_t len = address(&a);
    if (ls < 0 || (!bind(ls, reinterpret_cast<sockaddr*>(&a), len) && !listen(ls, 2))) return ls;
    int e = errno;
    close(ls);
    errno = e;
    return -1;
}

// false: no listener, and none will come. While the name is taken (an app process that is still going away) it is tried
// again for 10 s, off the caller's thread; the guest's end asks once a second.
bool startHost() {
    char v[PROP_VALUE_MAX] = {};
    if (__system_property_get("debug.rhsound.pos", v) == 1 && v[0] >= '1' && v[0] <= '3') gBadPosition = v[0] - '0';
    int first = listenHere();
    int why = first < 0 ? errno : 0;
    if (why && why != EADDRINUSE) {
        SLOGW("listen failed: %s", strerror(why));
        return false;
    }
    if (first >= 0) SLOGI("listening @%s", kSocket);
    std::thread([ls = first, why]() mutable {
        if (ls < 0) {
            int tries = 1;
            for (; ls < 0 && why == EADDRINUSE && tries <= 50; ++tries) {
                usleep(200000);
                ls = listenHere();
                why = errno;
            }
            if (ls < 0) return void(SLOGW("listen failed after %d tries: %s", tries, strerror(why)));
            SLOGI("listening @%s after %d tries: the name was taken", kSocket, tries);
        }
        static std::atomic<int> served;  // only this thread adds
        bool full = false;               // said once, until there is room again
        for (;;) {
            int c = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) {
                if (errno == EINTR) continue;
                return;
            }
            ucred cr{};
            socklen_t n = sizeof cr;
            if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &n) || cr.uid != getuid()) {
                close(c);
                continue;
            }
            if (served >= kMaxServed) {
                if (!full) SLOGW("pid %d turned away: %d players already", cr.pid, kMaxServed);
                full = true;
                close(c);
                continue;
            }
            full = false;
            ++served;
            std::thread([c, pid = cr.pid] {
                serve(c, pid);
                close(c);
                --served;
            }).detach();
        }
    }).detach();
    return true;
}

}  // namespace rhsound

#ifndef RHSOUND_NO_JNI
#include <jni.h>
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM*, void*) {
    rhsound::startHost();
    return JNI_VERSION_1_6;
}
extern "C" JNIEXPORT jboolean JNICALL Java_dev_iml1s_googlebook_rehostboot_SlotMain_soundPlaying(JNIEnv*, jclass) {
    return rhsound::gPlaying > 0;
}
extern "C" JNIEXPORT void JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_soundHold(JNIEnv*, jclass, jboolean on) {
    rhsound::hold(on);
}
#endif
