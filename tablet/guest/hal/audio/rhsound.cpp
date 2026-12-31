// SPDX-License-Identifier: Apache-2.0
// librhsoundhal: a playback-only audio HAL (AIDL android.hardware.audio.core V4, effect V4) for Google's audioserver.
// One speaker, one mixer output (48 kHz, stereo, PCM16), no effects, no input. The samples go to the host app's player
// over the ring in rhsound_ring.h. It lives as one thread and three binder objects inside rh-power, which loads it only
// when ro.rh.sound=1 (guest/hal/power/rhpower.cpp), so sound adds no process of ours.
// Port, patch and stream-state rules follow the interface's documentation and AOSP's example HAL
// (hardware/interfaces/audio/aidl/default, Apache-2.0).
#include <aidl/android/hardware/audio/core/BnConfig.h>
#include <aidl/android/hardware/audio/core/BnModule.h>
#include <aidl/android/hardware/audio/core/BnStreamCommon.h>
#include <aidl/android/hardware/audio/core/BnStreamOut.h>
#include <aidl/android/hardware/audio/effect/BnFactory.h>
#include <aidl/android/media/audio/common/AudioOutputFlags.h>
#include <android/binder_manager.h>
#include <android/log.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/system_properties.h>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "rhsound_ring.h"

namespace {

using namespace aidl::android::hardware::audio::core;
using namespace aidl::android::media::audio::common;
using aidl::android::hardware::audio::common::AudioOffloadMetadata;
using aidl::android::hardware::audio::common::SourceMetadata;
using aidl::android::hardware::audio::core::sounddose::ISoundDose;
using aidl::android::hardware::audio::effect::BnFactory;
using aidl::android::hardware::audio::effect::Descriptor;
using aidl::android::hardware::audio::effect::IEffect;
using aidl::android::hardware::audio::effect::Processing;
using aidl::android::hardware::common::fmq::GrantorDescriptor;
using aidl::android::hardware::common::fmq::MQDescriptor;
using aidl::android::hardware::common::fmq::SynchronizedReadWrite;
using ndk::ScopedAStatus;
using Command = StreamDescriptor::Command;
using Reply = StreamDescriptor::Reply;
using State = StreamDescriptor::State;

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhSoundHal", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "RhSoundHal", __VA_ARGS__)

constexpr int32_t kBufferMs = 40, kBufferFrames = kBufferMs * int32_t(rhsound::kRate) / 1000;

ScopedAStatus ok() { return ScopedAStatus::ok(); }
ScopedAStatus unsupported() { return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION); }
ScopedAStatus illegalArg(const char* what) {
    LOGW("illegal argument: %s", what);
    return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
}

// --- Fast message queues, the HAL's side only, in libfmq's layout: 64-bit byte counters and an optional event flag word
// (futex) in shared memory. Command: we read; reply: we write; data: we read.

constexpr uint32_t kNotFull = 0x01, kNotEmpty = 0x02, kExit = 0x100;  // kExit is ours: nobody else waits for it

void futexWakeBits(std::atomic<uint32_t>* w, uint32_t bits) {
    if (~w->fetch_or(bits) & bits) syscall(__NR_futex, w, FUTEX_WAKE_BITSET, INT32_MAX, nullptr, nullptr, bits);
}
void futexWaitBits(std::atomic<uint32_t>* w, uint32_t bits, int64_t timeoutNs) {
    uint32_t old = w->fetch_and(~bits);
    if (old & bits) return;
    timespec ts{}, *t = nullptr;
    if (timeoutNs) {
        int64_t at = rhsound::nowNs() + timeoutNs;
        ts = {time_t(at / 1000000000LL), long(at % 1000000000LL)};
        t = &ts;
    }
    syscall(__NR_futex, w, FUTEX_WAIT_BITSET, old & ~bits, t, nullptr, bits);
    // The caller looks at the queue again and leaves the bits to the next wait, which returns at once.
}

struct Queue {
    std::atomic<uint64_t>*rd = nullptr, *wr = nullptr;
    uint8_t* data = nullptr;
    std::atomic<uint32_t>* event = nullptr;
    uint64_t size = 0;

    uint64_t readable() const {
        uint64_t n = wr->load(std::memory_order_acquire) - rd->load(std::memory_order_relaxed);
        return n > size ? 0 : n;
    }
    bool full() const { return readable() == size; }
    void read(void* to, uint64_t n) {
        uint64_t r = rd->load(std::memory_order_relaxed), at = r % size, a = std::min(n, size - at);
        memcpy(to, data + at, a);
        memcpy(static_cast<uint8_t*>(to) + a, data, n - a);
        rd->store(r + n, std::memory_order_release);
    }
    void write(const void* from, uint64_t n) {
        uint64_t w = wr->load(std::memory_order_relaxed), at = w % size, a = std::min(n, size - at);
        memcpy(data + at, from, a);
        memcpy(data, static_cast<const uint8_t*>(from) + a, n - a);
        wr->store(w + n, std::memory_order_release);
    }
};

// One shared region for a stream's three queues, a page or more each.
class Queues {
  public:
    ~Queues() {
        if (base_) munmap(base_, bytes_);
        if (fd_ >= 0) close(fd_);
    }
    bool make(uint32_t frames) {
        dataBytes_ = uint64_t(frames) * rhsound::kFrameBytes;
        bytes_ = 3 * kPage + (dataBytes_ + kPage - 1) / kPage * kPage;
        fd_ = int(syscall(__NR_memfd_create, "rhsound-mq", 1u /* MFD_CLOEXEC */));
        if (fd_ < 0 || ftruncate(fd_, off_t(bytes_))) return false;
        void* m = mmap(nullptr, bytes_, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, 0);
        if (m == MAP_FAILED) return false;
        base_ = static_cast<uint8_t*>(m);
        command = queue(0, sizeof(Command), true);
        reply = queue(kPage, sizeof(Reply), true);
        data = queue(2 * kPage, dataBytes_, false);
        return true;
    }
    template <typename T>
    MQDescriptor<T, SynchronizedReadWrite> describe(const Queue& q) const {
        MQDescriptor<T, SynchronizedReadWrite> d;
        auto at = [&](const void* p, uint64_t extent) {
            GrantorDescriptor g;
            g.fdIndex = 0;
            g.offset = int32_t(static_cast<const uint8_t*>(p) - base_);
            g.extent = int64_t(extent);
            d.grantors.push_back(g);
        };
        at(q.rd, 8);
        at(q.wr, 8);
        at(q.data, q.size);
        if (q.event) at(q.event, 4);
        d.handle.fds.emplace_back(dup(fd_));
        d.quantum = sizeof(T);
        d.flags = 1;  // libfmq's kSynchronizedReadWrite
        return d;
    }
    Queue command, reply, data;

  private:
    static constexpr uint64_t kPage = 4096;
    Queue queue(uint64_t at, uint64_t size, bool event) {
        uint8_t* p = base_ + at;
        Queue q;
        q.rd = new (p) std::atomic<uint64_t>(0);
        q.wr = new (p + 8) std::atomic<uint64_t>(0);
        if (event) q.event = new (p + 16) std::atomic<uint32_t>(0);
        q.data = p + 64;
        q.size = size;
        return q;
    }
    uint8_t* base_ = nullptr;
    uint64_t bytes_ = 0, dataBytes_ = 0;
    int fd_ = -1;
};

// --- The output stream: audioserver's mixer thread sends a command and waits for its reply, 25 times a second while
// something plays. The worker sleeps on the command queue otherwise.

class StreamCommon : public BnStreamCommon {
  public:
    explicit StreamCommon(std::function<bool()> close) : close_(std::move(close)) {}
    ScopedAStatus close() override { return close_() ? ok() : ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE); }
    ScopedAStatus prepareToClose() override { return ok(); }
    ScopedAStatus updateHwAvSyncId(int32_t) override { return unsupported(); }
    ScopedAStatus getVendorParameters(const std::vector<std::string>&, std::vector<VendorParameter>*) override {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    ScopedAStatus setVendorParameters(const std::vector<VendorParameter>&, bool) override {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    ScopedAStatus addEffect(const std::shared_ptr<IEffect>&) override { return unsupported(); }
    ScopedAStatus removeEffect(const std::shared_ptr<IEffect>&) override { return unsupported(); }
    ScopedAStatus createMmapBuffer(MmapBufferDescriptor*) override { return unsupported(); }

  private:
    const std::function<bool()> close_;
};

class StreamOut : public BnStreamOut {
  public:
    StreamOut(uint32_t ringFrames, bool pace, uint32_t frames)
        : writer_(ringFrames, pace), frames_(frames), pcm_(size_t(frames) * 2) {}
    ~StreamOut() override { finish(); }
    bool open(StreamDescriptor* d, std::function<bool()> close) {
        if (!mq_.make(frames_)) return false;
        d->command = mq_.describe<Command>(mq_.command);
        d->reply = mq_.describe<Reply>(mq_.reply);
        d->frameSizeBytes = rhsound::kFrameBytes;
        d->bufferSizeFrames = frames_;
        d->audio.set<StreamDescriptor::AudioBuffer::Tag::fmq>(mq_.describe<int8_t>(mq_.data));
        common_ = ndk::SharedRefBase::make<StreamCommon>(std::move(close));
        worker_ = std::thread([this] { run(); });
        return true;
    }
    void finish() {
        std::lock_guard l(finishMu_);
        if (!worker_.joinable()) return;
        exit_ = true;
        futexWakeBits(mq_.command.event, kExit);
        worker_.join();
    }
    ScopedAStatus getStreamCommon(std::shared_ptr<IStreamCommon>* o) override {
        *o = common_;
        return ok();
    }
    ScopedAStatus updateMetadata(const SourceMetadata&) override { return ok(); }
    ScopedAStatus updateOffloadMetadata(const AudioOffloadMetadata&) override { return unsupported(); }
    ScopedAStatus getHwVolume(std::vector<float>*) override { return unsupported(); }
    ScopedAStatus setHwVolume(const std::vector<float>&) override { return unsupported(); }
    ScopedAStatus getAudioDescriptionMixLevel(float*) override { return unsupported(); }
    ScopedAStatus setAudioDescriptionMixLevel(float) override { return unsupported(); }
    ScopedAStatus getDualMonoMode(AudioDualMonoMode*) override { return unsupported(); }
    ScopedAStatus setDualMonoMode(AudioDualMonoMode) override { return unsupported(); }
    ScopedAStatus getRecommendedLatencyModes(std::vector<AudioLatencyMode>*) override { return unsupported(); }
    ScopedAStatus setLatencyMode(AudioLatencyMode) override { return unsupported(); }
    ScopedAStatus getPlaybackRateParameters(AudioPlaybackRate*) override { return unsupported(); }
    ScopedAStatus setPlaybackRateParameters(const AudioPlaybackRate&) override { return unsupported(); }
    ScopedAStatus selectPresentation(int32_t, int32_t) override { return unsupported(); }

  private:
    bool next(Command* c) {
        while (!exit_) {
            if (mq_.command.readable() >= sizeof *c) {
                mq_.command.read(c, sizeof *c);
                futexWakeBits(mq_.command.event, kNotFull);
                return true;
            }
            futexWaitBits(mq_.command.event, kNotEmpty | kExit, 0);
        }
        return false;
    }
    void answer(const Reply& r) {
        for (int i = 0; mq_.reply.full(); i++) {
            if (exit_ || i == 10) return;  // the client left the last reply unread for a second: it is gone
            futexWaitBits(mq_.reply.event, kNotFull, 100000000);
        }
        mq_.reply.write(&r, sizeof r);
        futexWakeBits(mq_.reply.event, kNotEmpty);
    }

    void run() {
        prctl(PR_SET_NAME, "rh-sound");
        setpriority(PRIO_PROCESS, 0, -16);  // as audioserver's own threads; more is refused to an app, less is not needed
        LOGI("output open: ring %u ms, buffer %u frames", writer_.ringFrames() * 1000 / rhsound::kRate, frames_);
        Command c;
        while (next(&c)) {
            Reply r{};
            r.status = STATUS_OK;
            r.latencyMs = int32_t(writer_.ringFrames() * 1000 / rhsound::kRate) + 20;
            handle(c, &r);
            if (r.status == STATUS_INVALID_OPERATION)
                LOGW("%s refused in %s", toString(c.getTag()).c_str(), toString(state_).c_str());
            int64_t frame = 0, ns = 0;
            bool known = writer_.position(&frame, &ns);
            r.observable.frames = known ? frame : StreamDescriptor::Position::UNKNOWN;
            r.observable.timeNs = known ? ns : StreamDescriptor::Position::UNKNOWN;
            r.hardware.frames = r.hardware.timeNs = StreamDescriptor::Position::UNKNOWN;
            r.state = state_;
            answer(r);
        }
        writer_.stop();
        LOGI("output closed");
    }

    void handle(const Command& c, Reply* r) {
        using Tag = Command::Tag;
        auto to = [&](State s) { state_ = s; };
        auto refuse = [&] { r->status = STATUS_INVALID_OPERATION; };
        switch (c.getTag()) {
        case Tag::halReservedExit:  // only the HAL may send it, and ours does not
            return refuse();
        case Tag::getStatus:
            return;
        case Tag::start:
            if (state_ == State::STANDBY) return to(State::IDLE);
            if (state_ == State::PAUSED) return play();
            return refuse();
        case Tag::burst: {
            int32_t want = c.get<Tag::burst>();
            uint64_t have = mq_.data.readable();
            if (want < 0 || uint64_t(want) > have) {
                r->status = STATUS_BAD_VALUE;
                return;
            }
            uint32_t frames = uint32_t(want) / rhsound::kFrameBytes;
            mq_.data.read(pcm_.data(), uint64_t(frames) * rhsound::kFrameBytes);
            r->fmqByteCount = int32_t(frames * rhsound::kFrameBytes);
            if (state_ == State::STANDBY || state_ == State::PAUSED) {
                to(State::PAUSED);  // priming before a start: not needed for a mixer, so the sound is dropped
                return;
            }
            if (state_ == State::IDLE) play();
            trace();
            writer_.write(pcm_.data(), frames);
            return;
        }
        case Tag::drain:
            if (state_ != State::ACTIVE) return refuse();
            usleep(useconds_t(rhsound::framesToNs(writer_.ringFrames()) / 1000));  // everything given is heard by then
            writer_.stop();
            return to(State::IDLE);
        case Tag::pause:
            if (state_ != State::ACTIVE) return refuse();
            writer_.stop();
            report();
            return to(State::PAUSED);
        case Tag::flush:
            if (state_ != State::PAUSED) return refuse();
            writer_.flush();
            return to(State::IDLE);
        case Tag::standby:
            if (state_ != State::IDLE) return refuse();
            return to(State::STANDBY);
        case Tag::flushFromFrame:
            return refuse();
        }
        r->status = STATUS_BAD_VALUE;
    }
    void play() {
        writer_.start();
        state_ = State::ACTIVE;
        startedNs_ = rhsound::nowNs();
        first_.clear();
        firsts_ = 0;
        LOGI("playing%s", writer_.connected() ? "" : " to nobody: the host player is not there");
    }
    // When the first writes after a start came and what was queued then, both in ms: a start with a gap shows there.
    void trace() {
        if (firsts_ == 10) return;
        first_ += " " + std::to_string((rhsound::nowNs() - startedNs_) / 1000000) + ":" +
                  std::to_string(writer_.queued() * 1000 / rhsound::kRate);
        if (++firsts_ == 10) LOGI("first writes (ms:queued):%s", first_.c_str());
    }
    void report() {
        const rhsound::Ring* g = writer_.ring();
        LOGI("paused: underruns %u (%llu frames), holds %u, dropped %llu frames", g ? g->underruns.load() : 0,
             (unsigned long long)(g ? g->underrunFrames.load() : 0), writer_.holds(), (unsigned long long)writer_.dropped());
    }

    rhsound::Writer writer_;
    const uint32_t frames_;
    std::vector<int16_t> pcm_;
    std::string first_;
    int firsts_ = 0;
    int64_t startedNs_ = 0;
    Queues mq_;
    std::shared_ptr<StreamCommon> common_;
    State state_ = State::STANDBY;  // the worker's own
    std::atomic<bool> exit_{false};
    std::mutex finishMu_;
    std::thread worker_;
};

// --- The module: port 1 is the speaker, port 2 the mixer output, one route between them.

constexpr int32_t kSpeakerPort = 1, kMixPort = 2, kSpeakerConfig = 1;

AudioFormatDescription pcm16() {
    AudioFormatDescription f;
    f.type = AudioFormatType::PCM;
    f.pcm = PcmType::INT_16_BIT;
    return f;
}
AudioChannelLayout stereo() { return AudioChannelLayout::make<AudioChannelLayout::layoutMask>(AudioChannelLayout::LAYOUT_STEREO); }
Int rate(int32_t v) {
    Int i;
    i.value = v;
    return i;
}
AudioPortExt speakerExt(int32_t flags) {
    AudioPortDeviceExt d;
    d.device.type.type = AudioDeviceType::OUT_SPEAKER;
    d.flags = flags;
    return AudioPortExt::make<AudioPortExt::Tag::device>(d);
}
AudioIoFlags outputFlags(int32_t f) { return AudioIoFlags::make<AudioIoFlags::Tag::output>(f); }

class Module : public BnModule {
  public:
    Module(uint32_t ringFrames, bool pace) : ringFrames_(ringFrames), pace_(pace) {
        AudioPort speaker;
        speaker.id = kSpeakerPort;
        speaker.name = "Speaker";
        speaker.flags = outputFlags(0);
        speaker.ext = speakerExt(1 << AudioPortDeviceExt::FLAG_INDEX_DEFAULT_DEVICE);
        AudioProfile profile;
        profile.format = pcm16();
        profile.channelMasks = {stereo()};
        profile.sampleRates = {int32_t(rhsound::kRate)};
        AudioPort mix;
        mix.id = kMixPort;
        mix.name = "primary output";
        mix.profiles = {profile};
        mix.flags = outputFlags(1 << int(AudioOutputFlags::PRIMARY));
        AudioPortMixExt m;
        m.maxOpenStreamCount = 1;
        m.maxActiveStreamCount = 1;
        mix.ext = AudioPortExt::make<AudioPortExt::Tag::mix>(m);
        ports_ = {speaker, mix};
        // The speaker takes what the mixer output gives, so its config names no format of its own.
        speakerConfig_.id = kSpeakerConfig;
        speakerConfig_.portId = kSpeakerPort;
        speakerConfig_.sampleRate = rate(0);
        speakerConfig_.channelMask = AudioChannelLayout{};
        speakerConfig_.format = AudioFormatDescription{};
        speakerConfig_.gain = AudioGainConfig{};
        speakerConfig_.flags = outputFlags(0);
        speakerConfig_.ext = speakerExt(0);
        configs_[kSpeakerConfig] = speakerConfig_;
        route_.sourcePortIds = {kMixPort};
        route_.sinkPortId = kSpeakerPort;
    }

    ScopedAStatus getAudioPorts(std::vector<AudioPort>* o) override { *o = ports_; return ok(); }
    ScopedAStatus getAudioPort(int32_t id, AudioPort* o) override {
        for (const auto& p : ports_)
            if (p.id == id) return *o = p, ok();
        return illegalArg("getAudioPort");
    }
    ScopedAStatus getAudioRoutes(std::vector<AudioRoute>* o) override { *o = {route_}; return ok(); }
    ScopedAStatus getAudioRoutesForAudioPort(int32_t id, std::vector<AudioRoute>* o) override {
        if (id != kSpeakerPort && id != kMixPort) return illegalArg("getAudioRoutesForAudioPort");
        *o = {route_};
        return ok();
    }
    ScopedAStatus getAudioPortConfigs(std::vector<AudioPortConfig>* o) override {
        std::lock_guard l(mu_);
        o->clear();
        for (const auto& [id, c] : configs_) o->push_back(c);
        return ok();
    }
    ScopedAStatus getAudioPatches(std::vector<AudioPatch>* o) override {
        std::lock_guard l(mu_);
        o->clear();
        for (const auto& [id, p] : patches_) o->push_back(p);
        return ok();
    }

    // A complete request that the port can do is applied; anything else gets the nearest config back as a suggestion.
    ScopedAStatus setAudioPortConfig(const AudioPortConfig& in, AudioPortConfig* out, bool* applied) override {
        std::lock_guard l(mu_);
        *applied = false;
        auto old = configs_.find(in.id);
        if (in.id && old == configs_.end()) return illegalArg("setAudioPortConfig: no such config");
        int32_t port = in.id ? old->second.portId : in.portId;
        if (port != kSpeakerPort && port != kMixPort) return illegalArg("setAudioPortConfig: no such port");
        AudioPortConfig c;
        if (in.id) {
            c = old->second;
        } else if (port == kSpeakerPort) {
            c = speakerConfig_;
            c.id = 0;
        } else {
            c.portId = kMixPort;
            c.format = pcm16();
            c.channelMask = stereo();
            c.sampleRate = rate(rhsound::kRate);
            c.flags = ports_[1].flags;
            c.ext = ports_[1].ext;
        }
        bool valid = true, full = in.format && in.channelMask && in.sampleRate && in.flags;
        // The speaker accepts any description (Android converts nothing below the mixer output), the mixer output only its own.
        if (port == kSpeakerPort) {
            if (in.format) c.format = in.format;
            if (in.channelMask) c.channelMask = in.channelMask;
            if (in.sampleRate) c.sampleRate = in.sampleRate;
        } else {
            valid = (!in.format || *in.format == pcm16()) && (!in.channelMask || *in.channelMask == stereo()) &&
                    (!in.sampleRate || in.sampleRate->value == int32_t(rhsound::kRate));
        }
        if (in.flags && *in.flags != *c.flags) valid = false;
        if (in.gain) c.gain = in.gain;
        if (in.ext.getTag() != AudioPortExt::Tag::unspecified) {
            if (in.ext.getTag() != c.ext.getTag()) {
                valid = false;
            } else if (port == kMixPort) {
                auto& to = c.ext.get<AudioPortExt::Tag::mix>();
                const auto& from = in.ext.get<AudioPortExt::Tag::mix>();
                to.handle = from.handle;
                to.usecase = from.usecase;
            }
        }
        if (valid && (in.id || full)) {
            if (!c.id) c.id = nextConfig_++;
            configs_[c.id] = c;
            *applied = true;
        }
        *out = c;
        return ok();
    }
    ScopedAStatus resetAudioPortConfig(int32_t id) override {
        std::lock_guard l(mu_);
        if (!configs_.count(id)) return illegalArg("resetAudioPortConfig: no such config");
        if (id == streamConfig_ || usedByPatch(id)) return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        if (id == kSpeakerConfig) configs_[id] = speakerConfig_;
        else configs_.erase(id);
        return ok();
    }
    ScopedAStatus setAudioPatch(const AudioPatch& in, AudioPatch* o) override {
        std::lock_guard l(mu_);
        if (in.sourcePortConfigIds.size() != 1 || in.sinkPortConfigIds.size() != 1) return illegalArg("setAudioPatch: one to one only");
        auto src = configs_.find(in.sourcePortConfigIds[0]), sink = configs_.find(in.sinkPortConfigIds[0]);
        if (src == configs_.end() || sink == configs_.end()) return illegalArg("setAudioPatch: no such config");
        if (src->second.portId != kMixPort || sink->second.portId != kSpeakerPort) return illegalArg("setAudioPatch: no such route");
        if (in.id && !patches_.count(in.id)) return illegalArg("setAudioPatch: no such patch");
        *o = in;
        if (!o->id) o->id = nextPatch_++;
        o->minimumStreamBufferSizeFrames = kBufferFrames;
        o->latenciesMs = {int32_t(ringFrames_ * 1000 / rhsound::kRate) + 20};
        patches_[o->id] = *o;
        return ok();
    }
    ScopedAStatus resetAudioPatch(int32_t id) override {
        std::lock_guard l(mu_);
        return patches_.erase(id) ? ok() : illegalArg("resetAudioPatch: no such patch");
    }

    ScopedAStatus openOutputStream(const OpenOutputStreamArguments& in, OpenOutputStreamReturn* o) override {
        std::shared_ptr<StreamOut> old, s;
        {
            std::lock_guard l(mu_);
            auto c = configs_.find(in.portConfigId);
            if (c == configs_.end() || c->second.portId != kMixPort) return illegalArg("openOutputStream: not a mixer output config");
            if (in.bufferSizeFrames < kBufferFrames || in.bufferSizeFrames > int64_t(rhsound::kMaxFrames))
                return illegalArg("openOutputStream: buffer size");
            s = ndk::SharedRefBase::make<StreamOut>(std::max(ringFrames_, uint32_t(in.bufferSizeFrames)), pace_, uint32_t(in.bufferSizeFrames));
            std::weak_ptr<Module> self = ref<Module>();
            if (!s->open(&o->desc, [self, stream = std::weak_ptr<StreamOut>(s)] {
                    auto m = self.lock();
                    return m && m->closeStream(stream.lock());
                }))
                return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
            old = std::move(stream_);  // one client, one output: what a dead audioserver left makes room
            stream_ = s;
            streamConfig_ = in.portConfigId;
            client_ = in.eventCallback;
            if (client_) AIBinder_linkToDeath(client_->asBinder().get(), death_, this);
        }
        if (old) old->finish();
        o->stream = std::move(s);
        return ok();
    }
    ScopedAStatus openInputStream(const OpenInputStreamArguments&, OpenInputStreamReturn*) override { return illegalArg("openInputStream: no input"); }

    ScopedAStatus getMmapPolicyInfos(AudioMMapPolicyType, std::vector<AudioMMapPolicyInfo>* o) override {
        AudioMMapPolicyInfo never;
        never.mmapPolicy = AudioMMapPolicy::NEVER;
        *o = {never};
        return ok();
    }
    ScopedAStatus supportsVariableLatency(bool* o) override { *o = false; return ok(); }
    ScopedAStatus getAAudioMixerBurstCount(int32_t*) override { return unsupported(); }
    ScopedAStatus getAAudioHardwareBurstMinUsec(int32_t*) override { return unsupported(); }
    ScopedAStatus getFlushFromFrameSupport(const AudioPortConfig&, FlushFromFrameSupport*) override { return unsupported(); }
    ScopedAStatus getSupportedPlaybackRateFactors(SupportedPlaybackRateFactors*) override { return unsupported(); }

    // Volume and mute stay in the mixer: the guest scales the samples, the host's own media volume comes after.
    ScopedAStatus getMasterMute(bool*) override { return unsupported(); }
    ScopedAStatus setMasterMute(bool) override { return unsupported(); }
    ScopedAStatus getMasterVolume(float*) override { return unsupported(); }
    ScopedAStatus setMasterVolume(float) override { return unsupported(); }
    ScopedAStatus getMicMute(bool* o) override { *o = micMute_; return ok(); }
    ScopedAStatus setMicMute(bool m) override { micMute_ = m; return ok(); }
    ScopedAStatus getMicrophones(std::vector<MicrophoneInfo>* o) override { o->clear(); return ok(); }
    ScopedAStatus updateAudioMode(AudioMode) override { return ok(); }
    ScopedAStatus updateScreenRotation(ScreenRotation) override { return ok(); }
    ScopedAStatus updateScreenState(bool) override { return ok(); }

    // Optional parts we do not have.
    ScopedAStatus getTelephony(std::shared_ptr<ITelephony>* o) override { *o = nullptr; return ok(); }
    ScopedAStatus getBluetooth(std::shared_ptr<IBluetooth>* o) override { *o = nullptr; return ok(); }
    ScopedAStatus getBluetoothA2dp(std::shared_ptr<IBluetoothA2dp>* o) override { *o = nullptr; return ok(); }
    ScopedAStatus getBluetoothLe(std::shared_ptr<IBluetoothLe>* o) override { *o = nullptr; return ok(); }
    ScopedAStatus getSoundDose(std::shared_ptr<ISoundDose>* o) override { *o = nullptr; return ok(); }
    ScopedAStatus generateHwAvSyncId(int32_t*) override { return unsupported(); }
    ScopedAStatus setModuleDebug(const ModuleDebug&) override { return unsupported(); }
    ScopedAStatus connectExternalDevice(const AudioPort&, AudioPort*) override { return illegalArg("connectExternalDevice"); }
    ScopedAStatus disconnectExternalDevice(int32_t) override { return illegalArg("disconnectExternalDevice"); }
    ScopedAStatus prepareToDisconnectExternalDevice(int32_t) override { return illegalArg("prepareToDisconnectExternalDevice"); }
    ScopedAStatus getVendorParameters(const std::vector<std::string>&, std::vector<VendorParameter>*) override {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    ScopedAStatus setVendorParameters(const std::vector<VendorParameter>&, bool) override {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    ScopedAStatus addDeviceEffect(int32_t, const std::shared_ptr<IEffect>&) override { return unsupported(); }
    ScopedAStatus removeDeviceEffect(int32_t, const std::shared_ptr<IEffect>&) override { return unsupported(); }

  private:
    bool closeStream(const std::shared_ptr<StreamOut>& s) {
        {
            std::lock_guard l(mu_);
            if (!s || stream_ != s) return false;
            stream_ = nullptr;
            streamConfig_ = 0;
            client_ = nullptr;
        }
        s->finish();
        return true;
    }
    // audioserver died without closing anything. A HAL of its own would be restarted with it; this one starts over.
    void clientDied() {
        LOGW("audioserver died");
        std::shared_ptr<StreamOut> s;
        {
            std::lock_guard l(mu_);
            s = std::move(stream_);
            streamConfig_ = 0;
            client_ = nullptr;
            patches_.clear();
            configs_ = {{kSpeakerConfig, speakerConfig_}};
        }
        if (s) s->finish();
    }
    bool usedByPatch(int32_t id) const {
        for (const auto& [pid, p] : patches_)
            if (p.sourcePortConfigIds[0] == id || p.sinkPortConfigIds[0] == id) return true;
        return false;
    }
    const uint32_t ringFrames_;
    const bool pace_;
    std::vector<AudioPort> ports_;
    AudioPortConfig speakerConfig_;
    AudioRoute route_;
    std::mutex mu_;
    std::map<int32_t, AudioPortConfig> configs_;
    std::map<int32_t, AudioPatch> patches_;
    int32_t nextConfig_ = 10, nextPatch_ = 1, streamConfig_ = 0;
    std::atomic<bool> micMute_{false};
    std::shared_ptr<StreamOut> stream_;
    std::shared_ptr<IStreamOutEventCallback> client_;  // held for its death notice
    AIBinder_DeathRecipient* const death_ =
            AIBinder_DeathRecipient_new([](void* self) { static_cast<Module*>(self)->clientDied(); });
};

// Empty answers make the audio policy use its built-in engine configuration.
class Config : public BnConfig {
    ScopedAStatus getSurroundSoundConfig(SurroundSoundConfig* o) override { *o = {}; return ok(); }
    // No strategies: the server has its own defaults for those. Volume groups it does not have (every maximum would be
    // 0): it copies the group of the music stream for the public streams and that of the patch stream for its own. The
    // steps of the public streams are left to AudioService. The curves are Android's defaults (audio_policy_volumes.xml, Apache-2.0).
    ScopedAStatus getEngineConfig(AudioHalEngineConfig* o) override {
        constexpr int kLater = AudioHalVolumeGroup::INDEX_DEFERRED_TO_AUDIO_SERVICE;
        auto group = [](const char* name, int min, int max, std::vector<AudioHalVolumeCurve::CurvePoint> points) {
            AudioHalVolumeGroup g{.name = name, .minIndex = min, .maxIndex = max};
            for (auto c : ndk::enum_range<AudioHalVolumeCurve::DeviceCategory>())
                g.volumeCurves.push_back({.deviceCategory = c, .curvePoints = points});
            return g;
        };
        *o = {};
        o->volumeGroups = {group("AUDIO_STREAM_MUSIC", kLater, kLater, {{1, -5800}, {20, -4000}, {60, -1700}, {100, 0}}),
                           group("AUDIO_STREAM_PATCH", 0, 100, {{0, 0}, {100, 0}})};
        return ok();
    }
};

class Effects : public BnFactory {
    ScopedAStatus queryEffects(const std::optional<AudioUuid>&, const std::optional<AudioUuid>&, const std::optional<AudioUuid>&,
                               std::vector<Descriptor>* o) override { o->clear(); return ok(); }
    ScopedAStatus queryProcessing(const std::optional<Processing::Type>&, std::vector<Processing>* o) override { o->clear(); return ok(); }
    ScopedAStatus createEffect(const AudioUuid&, std::shared_ptr<IEffect>*) override { return illegalArg("createEffect"); }
    ScopedAStatus destroyEffect(const std::shared_ptr<IEffect>&) override { return illegalArg("destroyEffect"); }
};

template <typename T>
binder_status_t publish(const std::shared_ptr<T>& service) {
    static std::vector<std::shared_ptr<ndk::ICInterface>> kept;
    kept.push_back(service);
    std::string name = std::string(T::descriptor) + "/default";
    binder_status_t st = AServiceManager_addService(service->asBinder().get(), name.c_str());
    LOGI("%s registered: %d", name.c_str(), st);
    return st;
}

}  // namespace

// Called once by rh-power, before it joins its binder threads. 0, or the first failure.
extern "C" __attribute__((visibility("default"))) int rhsound_register() {
    char v[PROP_VALUE_MAX] = {};
    int ms = __system_property_get("ro.rh.sound_ms", v) > 0 ? atoi(v) : 0;
    if (ms < 2 * kBufferMs || ms > 1000) ms = 2 * kBufferMs;
    bool pace = !(__system_property_get("ro.rh.sound_pace", v) > 0 && v[0] == '0');
    binder_status_t a = publish(ndk::SharedRefBase::make<Effects>());
    binder_status_t b = publish(ndk::SharedRefBase::make<Module>(uint32_t(ms) * rhsound::kRate / 1000, pace));
    binder_status_t c = publish(ndk::SharedRefBase::make<Config>());
    return a ? a : b ? b : c;
}
