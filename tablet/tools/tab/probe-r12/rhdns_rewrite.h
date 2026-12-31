// Guest netId rewrite for the host dnsproxyd (see rhdns_r12.cpp). Pure, unit-tested in test_rhdns_rewrite.cpp.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace rhdns {

constexpr uint32_t kLocalNameservers = 0x80000000u;  // NETID_USE_LOCAL_NAMESERVERS
constexpr uint32_t kGuestNetIdMin = 100, kGuestNetIdMax = 65535;

// Index of the netId argument in a dnsproxyd command (FrameworkListener words), or -1.
//   getaddrinfo <host> <serv> <flags> <family> <socktype> <protocol> <netid>   (bionic)
//   gethostbyname <netid> <name> <af>  ·  gethostbyaddr <addr> <len> <af> <netid>
//   resnsend <flags> <netid> <base64>  ·  getdnsnetid <netid>                    (libnetd_client)
inline int netIdIndex(const std::string& verb) {
    if (verb == "getaddrinfo") return 7;
    if (verb == "gethostbyname") return 1;
    if (verb == "gethostbyaddr") return 4;
    if (verb == "resnsend") return 2;
    if (verb == "getdnsnetid") return 1;
    return -1;
}

// Returns `cmd` (without its NUL) with a guest netId (100..65535, with or without NETID_USE_LOCAL_NAMESERVERS)
// replaced by NETID_UNSET, keeping the flag. Anything else comes back unchanged; *changed says which.
inline std::string rewriteCommand(const std::string& cmd, bool* changed) {
    *changed = false;
    std::vector<std::string> w;
    size_t i = 0;
    for (;;) {
        size_t j = cmd.find(' ', i);
        w.push_back(cmd.substr(i, j == std::string::npos ? std::string::npos : j - i));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    int k = netIdIndex(w[0]);
    if (k < 0 || size_t(k) >= w.size() || w[k].empty()) return cmd;
    char* end = nullptr;
    unsigned long long v = strtoull(w[k].c_str(), &end, 10);
    if (*end || v > 0xffffffffull) return cmd;
    uint32_t net = uint32_t(v) & ~kLocalNameservers;
    if (net < kGuestNetIdMin || net > kGuestNetIdMax) return cmd;
    w[k] = std::to_string(uint32_t(v) & kLocalNameservers);
    std::string out = w[0];
    for (size_t n = 1; n < w.size(); n++) out += ' ' + w[n];
    *changed = true;
    return out;
}

}  // namespace rhdns
