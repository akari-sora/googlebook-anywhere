// Host end of the guest DNS relay. A guest process's connect() to /dev/socket/dnsproxyd comes here first (tawcroot
// tries the abstract name below and falls back to the host socket when nothing listens). The guest's
// ConnectivityService numbers its networks from 100 (RhNetAgent's network); the host netd has no such network, so
// netId-bound lookups fail: getaddrinfo with netId 100 answers EAI_FAIL (s8 round 4), and NetworkMonitor's
// validation probes fail, which leaves the guest network unvalidated. The guest network IS this app's host network,
// so the right host request is "no explicit network" (NETID_UNSET), exactly as tawcroot does for fwmarkd's
// SELECT_NETWORK. The relay rewrites the netId of each connection's first command (rhdns_rewrite.h) and then copies
// bytes both ways to the host's dnsproxyd. Same uid only (abstract socket, this app). Off: files/dns-relay-off.
#include <android/log.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <string>
#include <thread>
#include "rhdns_rewrite.h"

namespace rhdns {

#define DLOGI(...) __android_log_print(ANDROID_LOG_INFO, "RHDns", __VA_ARGS__)
#define DLOGW(...) __android_log_print(ANDROID_LOG_WARN, "RHDns", __VA_ARGS__)

static constexpr char kName[] = "dev.iml1s.googlebook.rehostboot.dns";
static std::atomic<long> gConns{0}, gRewritten{0}, gFailed{0};

static bool writeAll(int fd, const char* p, size_t n) {
    while (n) {
        ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return false;
        p += w;
        n -= size_t(w);
    }
    return true;
}

static void serveClient(int c) {
    long id = ++gConns;
    std::string buf;
    char tmp[4096];
    size_t nul = std::string::npos;
    bool clientEof = false;
    while (nul == std::string::npos && buf.size() < 65536) {
        ssize_t n = recv(c, tmp, sizeof tmp, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { clientEof = true; break; }
        buf.append(tmp, size_t(n));
        nul = buf.find('\0');
    }
    int h = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, "/dev/socket/dnsproxyd");
    if (h < 0 || connect(h, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        if (++gFailed <= 5) DLOGW("conn %ld: host dnsproxyd connect failed: %s", id, strerror(errno));
        if (h >= 0) close(h);
        close(c);
        return;
    }
    std::string out;
    if (nul != std::string::npos) {
        bool changed = false;
        std::string cmd = rewriteCommand(buf.substr(0, nul), &changed);
        if (changed) {
            long r = ++gRewritten;
            if (r <= 5 || r % 500 == 0)
                DLOGI("conn %ld: guest netId -> NETID_UNSET (%.*s ...); %ld rewritten of %ld", id,
                      int(cmd.find(' ') == std::string::npos ? cmd.size() : cmd.find(' ')), cmd.c_str(), r,
                      gConns.load());
        }
        out = cmd;
        out.push_back('\0');
        out.append(buf, nul + 1, std::string::npos);
    } else {
        out = buf;
    }
    bool ok = writeAll(h, out.data(), out.size());
    if (clientEof) shutdown(h, SHUT_WR);
    // Copy both ways until the host side closes (it answers, then closes); the client may half-close first.
    while (ok) {
        pollfd p[2] = {{h, POLLIN, 0}, {c, short(clientEof ? 0 : POLLIN), 0}};
        int r = poll(p, clientEof ? 1 : 2, 60000);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = recv(h, tmp, sizeof tmp, 0);
            if (n <= 0) break;
            if (!writeAll(c, tmp, size_t(n))) break;
        }
        if (!clientEof && (p[1].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t n = recv(c, tmp, sizeof tmp, 0);
            if (n <= 0) {
                clientEof = true;
                shutdown(h, SHUT_WR);
            } else if (!writeAll(h, tmp, size_t(n))) {
                break;
            }
        }
    }
    close(h);
    close(c);
}

static void serve(int listener) {
    for (;;) {
        int c = accept4(listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            DLOGW("accept failed: %s", strerror(errno));
            return;
        }
        ucred cr{};
        socklen_t cl = sizeof cr;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cr, &cl) != 0 || cr.uid != getuid()) {
            close(c);
            continue;
        }
        std::thread(serveClient, c).detach();
    }
}

void start(const char* filesDir) {
    if (filesDir) {
        std::string off = std::string(filesDir) + "/dns-relay-off";
        struct stat st {};
        if (stat(off.c_str(), &st) == 0) {
            DLOGI("relay off (%s)", off.c_str());
            return;
        }
    }
    int l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    memcpy(a.sun_path + 1, kName, sizeof kName - 1);
    auto len = socklen_t(offsetof(sockaddr_un, sun_path) + 1 + sizeof kName - 1);
    if (l < 0 || bind(l, reinterpret_cast<sockaddr*>(&a), len) != 0 || listen(l, 64) != 0) {
        DLOGW("relay not started: %s", strerror(errno));
        if (l >= 0) close(l);
        return;
    }
    DLOGI("relay listening on @%s", kName);
    std::thread(serve, l).detach();
}

}  // namespace rhdns
