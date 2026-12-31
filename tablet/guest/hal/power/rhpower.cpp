// rh-power: android.hardware.power IPower (AIDL V6, AOSP "current") for the rehost boundary vendor layer.
// No modes or boosts (the host kernel schedules the guest). Hint sessions (ADPF) are off unless the guest property
// ro.rh.hint_forward=1: then every session is forwarded to the host app, which opens a host APerformanceHint session
// for the same threads (guest threads are host threads of the app uid) and passes reports, targets and hints on.
// With ro.rh.sound=1 the process also carries the guest's audio HAL (guest/hal/audio, a library of its own).
// Host end: tools/tab/probe-r12/rhhint_r12.cpp, abstract SOCK_SEQPACKET "dev.iml1s.googlebook.rehostboot.hint".
#include <aidl/android/hardware/power/BnPower.h>
#include <aidl/android/hardware/power/BnPowerHintSession.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/log.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <sys/system_properties.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <mutex>
#include <string>

using namespace aidl::android::hardware::power;
using ndk::ScopedAStatus;

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "RhPower", __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, "RhPower", __VA_ARGS__)

// Wire format shared with rhhint_r12.cpp (one SOCK_SEQPACKET message per call, little-endian).
enum HintOp : uint32_t { kCreate = 1, kReport = 2, kTarget = 3, kClose = 4, kThreads = 5, kHint = 6, kEfficiency = 7,
                         kPreferredRate = 8 };
struct HintMsg {
    uint32_t op;
    uint32_t sid;
    int64_t a;
    uint32_t n;
    int32_t tids[32];
};
static_assert(sizeof(HintMsg) == 152, "wire format (rhhint_r12.cpp)");

class HostHint {
  public:
    static HostHint& get() { static HostHint h; return h; }
    // Request with a 64-bit answer (create: 0 or -errno; preferred rate: ns). Holds the lock across send + recv.
    int64_t call(const HintMsg& m) {
        std::lock_guard l(mu_);
        if (!connectLocked() || send(fd_, &m, sizeof m, MSG_NOSIGNAL) != (ssize_t)sizeof m) { dropLocked(); return -EPIPE; }
        int64_t r = 0;
        if (recv(fd_, &r, sizeof r, 0) != (ssize_t)sizeof r) { dropLocked(); return -EPIPE; }
        return r;
    }
    void post(const HintMsg& m) {
        std::lock_guard l(mu_);
        if (!connectLocked() || send(fd_, &m, sizeof m, MSG_NOSIGNAL) != (ssize_t)sizeof m) dropLocked();
    }

  private:
    bool connectLocked() {
        if (fd_ >= 0) return true;
        int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (s < 0) return false;
        static constexpr char kName[] = "dev.iml1s.googlebook.rehostboot.hint";
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        memcpy(a.sun_path + 1, kName, sizeof kName - 1);
        if (connect(s, reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + sizeof kName))) {
            LOGW("host hint bridge: connect failed: %s", strerror(errno));
            close(s);
            return false;
        }
        // A host that stops answering must not stall the guest system_server's binder calls.
        timeval tv{0, 500000};
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        fd_ = s;
        LOGI("host hint bridge connected");
        return true;
    }
    void dropLocked() { if (fd_ >= 0) { close(fd_); fd_ = -1; } }
    std::mutex mu_;
    int fd_ = -1;
};

static bool forwardEnabled() {
    static const bool on = [] {
        char v[PROP_VALUE_MAX] = {};
        __system_property_get("ro.rh.hint_forward", v);
        bool e = strcmp(v, "1") == 0;
        LOGI("hint sessions %s (ro.rh.hint_forward=%s)", e ? "forwarded to the host" : "unsupported", v);
        return e;
    }();
    return on;
}

static HintMsg msg(HintOp op, uint32_t sid, int64_t a = 0) {
    HintMsg m{};
    m.op = op;
    m.sid = sid;
    m.a = a;
    return m;
}

static void putTids(HintMsg& m, const std::vector<int32_t>& tids) {
    m.n = uint32_t(std::min<size_t>(tids.size(), 32));
    for (uint32_t i = 0; i < m.n; i++) m.tids[i] = tids[i];
}

class Session : public BnPowerHintSession {
  public:
    explicit Session(uint32_t sid) : sid_(sid) {}
    ~Session() override { closeOnce(); }
    ScopedAStatus updateTargetWorkDuration(int64_t ns) override { HostHint::get().post(msg(kTarget, sid_, ns)); return ScopedAStatus::ok(); }
    ScopedAStatus reportActualWorkDuration(const std::vector<WorkDuration>& d) override {
        for (const auto& w : d) HostHint::get().post(msg(kReport, sid_, w.durationNanos));
        return ScopedAStatus::ok();
    }
    ScopedAStatus pause() override { return ScopedAStatus::ok(); }
    ScopedAStatus resume() override { return ScopedAStatus::ok(); }
    ScopedAStatus close() override { closeOnce(); return ScopedAStatus::ok(); }
    ScopedAStatus sendHint(SessionHint h) override {
        if (int32_t(h) <= int32_t(SessionHint::CPU_LOAD_RESUME)) HostHint::get().post(msg(kHint, sid_, int32_t(h)));
        return ScopedAStatus::ok();
    }
    ScopedAStatus setThreads(const std::vector<int32_t>& tids) override {
        HintMsg m = msg(kThreads, sid_);
        putTids(m, tids);
        HostHint::get().post(m);
        return ScopedAStatus::ok();
    }
    ScopedAStatus setMode(SessionMode mode, bool on) override {
        if (mode == SessionMode::POWER_EFFICIENCY) HostHint::get().post(msg(kEfficiency, sid_, on ? 1 : 0));
        return ScopedAStatus::ok();
    }
    ScopedAStatus getSessionConfig(SessionConfig* c) override { c->id = sid_; return ScopedAStatus::ok(); }

  private:
    void closeOnce() { if (!closed_.exchange(true)) HostHint::get().post(msg(kClose, sid_)); }
    const uint32_t sid_;
    std::atomic<bool> closed_{false};
};

class Power : public BnPower {
    static ScopedAStatus unsupported() { return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION); }
    ScopedAStatus create(int32_t tgid, int32_t uid, const std::vector<int32_t>& tids, int64_t ns, SessionConfig* cfg,
                         std::shared_ptr<IPowerHintSession>* o) {
        *o = nullptr;
        if (!forwardEnabled()) return unsupported();
        uint32_t sid = ++nextSid_;
        HintMsg m = msg(kCreate, sid, ns);
        putTids(m, tids);
        int64_t r = HostHint::get().call(m);
        if (r != 0) {
            LOGW("session %u (tgid %d uid %d, %zu tids, target %lld ns): host refused %lld", sid, tgid, uid, tids.size(),
                 (long long)ns, (long long)r);
            return ScopedAStatus::fromServiceSpecificError(int32_t(-r));
        }
        if (cfg) cfg->id = sid;
        *o = ndk::SharedRefBase::make<Session>(sid);
        LOGI("session %u: tgid %d uid %d, %zu tids, target %lld ns", sid, tgid, uid, tids.size(), (long long)ns);
        return ScopedAStatus::ok();
    }
    std::atomic<uint32_t> nextSid_{0};

  public:
    ScopedAStatus setMode(Mode, bool) override { return ScopedAStatus::ok(); }
    ScopedAStatus isModeSupported(Mode, bool* o) override { *o = false; return ScopedAStatus::ok(); }
    ScopedAStatus setBoost(Boost, int32_t) override { return ScopedAStatus::ok(); }
    ScopedAStatus isBoostSupported(Boost, bool* o) override { *o = false; return ScopedAStatus::ok(); }
    ScopedAStatus createHintSession(int32_t tgid, int32_t uid, const std::vector<int32_t>& tids, int64_t ns,
                                    std::shared_ptr<IPowerHintSession>* o) override {
        return create(tgid, uid, tids, ns, nullptr, o);
    }
    ScopedAStatus getHintSessionPreferredRate(int64_t* o) override {
        *o = -1;
        if (!forwardEnabled()) return unsupported();
        int64_t r = HostHint::get().call(msg(kPreferredRate, 0));
        *o = r > 0 ? r : 16666666;
        return ScopedAStatus::ok();
    }
    ScopedAStatus createHintSessionWithConfig(int32_t tgid, int32_t uid, const std::vector<int32_t>& tids, int64_t ns,
                                              SessionTag, SessionConfig* cfg,
                                              std::shared_ptr<IPowerHintSession>* o) override {
        return create(tgid, uid, tids, ns, cfg, o);
    }
    ScopedAStatus getSessionChannel(int32_t, int32_t, ChannelConfig*) override { return unsupported(); }
    ScopedAStatus closeSessionChannel(int32_t, int32_t) override { return ScopedAStatus::ok(); }
    ScopedAStatus getSupportInfo(SupportInfo* o) override {
        *o = SupportInfo{};
        if (forwardEnabled()) {
            o->usesSessions = true;
            o->sessionHints = (1 << int(SessionHint::CPU_LOAD_UP)) | (1 << int(SessionHint::CPU_LOAD_DOWN)) |
                              (1 << int(SessionHint::CPU_LOAD_RESET)) | (1 << int(SessionHint::CPU_LOAD_RESUME));
            o->sessionModes = 1 << int(SessionMode::POWER_EFFICIENCY);
            o->sessionTags = (1 << int(SessionTag::OTHER)) | (1 << int(SessionTag::SURFACEFLINGER)) |
                             (1 << int(SessionTag::HWUI)) | (1 << int(SessionTag::GAME)) | (1 << int(SessionTag::APP)) |
                             (1 << int(SessionTag::SYSUI));
        }
        return ScopedAStatus::ok();
    }
    ScopedAStatus getCpuHeadroom(const CpuHeadroomParams&, CpuHeadroomResult*) override { return unsupported(); }
    ScopedAStatus getGpuHeadroom(const GpuHeadroomParams&, GpuHeadroomResult*) override { return unsupported(); }
    ScopedAStatus sendCompositionData(const std::vector<CompositionData>&) override { return unsupported(); }
    ScopedAStatus sendCompositionUpdate(const CompositionUpdate&) override { return unsupported(); }
};

static void startSound() {
    char v[PROP_VALUE_MAX] = {};
    __system_property_get("ro.rh.sound", v);
    if (strcmp(v, "1")) return;
    void* lib = dlopen("/vendor/lib64/librhsoundhal.so", RTLD_NOW);
    auto start = lib ? reinterpret_cast<int (*)()>(dlsym(lib, "rhsound_register")) : nullptr;
    if (start) LOGI("sound HAL: %d", start());
    else LOGW("no sound: %s", dlerror());
}

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();
    auto p = ndk::SharedRefBase::make<Power>();
    const std::string name = std::string(Power::descriptor) + "/default";
    binder_status_t st = AServiceManager_addService(p->asBinder().get(), name.c_str());
    LOGI("%s registered: %d", name.c_str(), st);
    fprintf(stderr, "rhpower: %s registered: %d\n", name.c_str(), st);
    forwardEnabled();
    startSound();
    ABinderProcess_joinThreadPool();
    return 1;
}
