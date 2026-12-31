// Host end of the guest ADPF bridge (guest side: guest/hal/power/rhpower.cpp, on when ro.rh.hint_forward=1).
// The guest's HWUI / SurfaceFlinger hint sessions reach the guest power HAL, which forwards each one here. Guest
// threads are host threads of this app's uid, so a host APerformanceHint session for the same thread ids lets the
// host power HAL boost them like a stock app's RenderThread. Abstract SOCK_SEQPACKET, same uid only.
#include <android/log.h>
#include <android/performance_hint.h>
#include <dlfcn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <map>
#include <thread>

namespace rhhint {

#define HLOGI(...) __android_log_print(ANDROID_LOG_INFO, "RHHint", __VA_ARGS__)
#define HLOGW(...) __android_log_print(ANDROID_LOG_WARN, "RHHint", __VA_ARGS__)

// Wire format shared with rhpower.cpp.
enum : uint32_t { kCreate = 1, kReport = 2, kTarget = 3, kClose = 4, kThreads = 5, kHint = 6, kEfficiency = 7,
                  kPreferredRate = 8 };
struct Msg {
    uint32_t op;
    uint32_t sid;
    int64_t a;
    uint32_t n;
    int32_t tids[32];
};
static_assert(sizeof(Msg) == 152, "wire format");

// API 34/35 calls, looked up at run time.
using SetThreadsFn = int (*)(APerformanceHintSession*, const pid_t*, size_t);
using SendHintFn = int (*)(APerformanceHintSession*, int32_t);
using EfficiencyFn = int (*)(APerformanceHintSession*, bool);

static int64_t nowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t(t.tv_sec) * 1000000000LL + t.tv_nsec;
}

static void serveClient(int c, pid_t peerPid) {
    APerformanceHintManager* mgr = APerformanceHint_getManager();
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    auto setThreads = lib ? reinterpret_cast<SetThreadsFn>(dlsym(lib, "APerformanceHint_setThreads")) : nullptr;
    auto sendHint = lib ? reinterpret_cast<SendHintFn>(dlsym(lib, "APerformanceHint_sendHint")) : nullptr;
    auto efficiency = lib ? reinterpret_cast<EfficiencyFn>(dlsym(lib, "APerformanceHint_setPreferPowerEfficiency")) : nullptr;
    HLOGI("guest power HAL connected pid=%d manager=%p preferred_rate_ns=%lld", peerPid, mgr,
          (long long)(mgr ? APerformanceHint_getPreferredUpdateRateNanos(mgr) : -1));
    std::map<uint32_t, APerformanceHintSession*> sessions;
    long creates = 0, refused = 0, reports = 0, errors = 0;
    int64_t lastSummary = nowNs();
    for (;;) {
        Msg m{};
        ssize_t n = recv(c, &m, sizeof m, 0);
        if (n <= 0) break;
        if (n != ssize_t(sizeof m)) continue;
        auto it = sessions.find(m.sid);
        APerformanceHintSession* s = it == sessions.end() ? nullptr : it->second;
        switch (m.op) {
        case kPreferredRate: {
            int64_t r = mgr ? APerformanceHint_getPreferredUpdateRateNanos(mgr) : -1;
            send(c, &r, sizeof r, MSG_NOSIGNAL);
            break;
        }
        case kCreate: {
            int64_t r = -ENOTSUP;
            if (mgr && m.n > 0 && m.n <= 32 && m.a > 0) {
                APerformanceHintSession* ns = APerformanceHint_createSession(mgr, m.tids, m.n, m.a);
                if (ns) {
                    if (s) APerformanceHint_closeSession(s);
                    sessions[m.sid] = ns;
                    r = 0;
                    creates++;
                } else {
                    r = -EINVAL;
                    refused++;
                }
            }
            HLOGI("session %u: %u tids (first %d), target %lld ns -> %s", m.sid, m.n, m.n ? m.tids[0] : 0,
                  (long long)m.a, r == 0 ? "host session" : "refused");
            send(c, &r, sizeof r, MSG_NOSIGNAL);
            break;
        }
        case kReport:
            if (s && m.a > 0) {
                if (APerformanceHint_reportActualWorkDuration(s, m.a)) errors++;
                reports++;
            }
            break;
        case kTarget:
            if (s && m.a > 0 && APerformanceHint_updateTargetWorkDuration(s, m.a)) errors++;
            break;
        case kClose:
            if (s) {
                APerformanceHint_closeSession(s);
                sessions.erase(it);
            }
            break;
        case kThreads:
            if (s && setThreads && m.n > 0 && m.n <= 32 && setThreads(s, m.tids, m.n)) errors++;
            break;
        case kHint:
            if (s && sendHint && sendHint(s, int32_t(m.a))) errors++;
            break;
        case kEfficiency:
            if (s && efficiency && efficiency(s, m.a != 0)) errors++;
            break;
        default:
            break;
        }
        int64_t t = nowNs();
        if (t - lastSummary > 10000000000LL) {
            HLOGI("hint summary: open %zu, created %ld, refused %ld, reports %ld, errors %ld", sessions.size(), creates,
                  refused, reports, errors);
            lastSummary = t;
        }
    }
    for (auto& [sid, s] : sessions) APerformanceHint_closeSession(s);
    HLOGI("guest power HAL disconnected pid=%d: closed %zu sessions (created %ld, refused %ld, reports %ld, errors %ld)",
          peerPid, sessions.size(), creates, refused, reports, errors);
}

static void start() {
    static bool started = false;
    if (started) return;
    started = true;
    static constexpr char kName[] = "dev.iml1s.googlebook.rehostboot.hint";
    int ls = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path + 1, kName, sizeof kName - 1);
    if (ls < 0 || bind(ls, reinterpret_cast<sockaddr*>(&a), socklen_t(offsetof(sockaddr_un, sun_path) + sizeof kName)) ||
        listen(ls, 4)) {
        HLOGW("hint bridge listen failed: %s", strerror(errno));
        if (ls >= 0) close(ls);
        return;
    }
    std::thread([ls] {
        for (;;) {
            int c = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) {
                if (errno == EINTR) continue;
                return;
            }
            ucred cr{};
            socklen_t len = sizeof cr;
            if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &len) || cr.uid != getuid()) {
                close(c);
                continue;
            }
            std::thread([c, pid = cr.pid] {
                serveClient(c, pid);
                close(c);
            }).detach();
        }
    }).detach();
    HLOGI("hint bridge listening @%s", kName);
}

}  // namespace rhhint
