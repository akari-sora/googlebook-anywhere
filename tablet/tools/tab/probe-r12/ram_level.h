/* The memory watcher's level (ram_main in zygote_broker.cpp), as functions of the sample alone, so that
 * test_ram_level.cpp runs them off-device. 0: enough, 1: low, 2: critical.
 *
 * Free memory alone does not tell a tablet that is about to end programs from one that is not: with 700 to 900 MB free it
 * ended 11 of its own programs in 390 s in two starts and 111 in 450 s in two others. The free swap was different: under
 * 1300 MB 137 ends in 480 s, from 1300 to 2200 MB 18 in 820 s, over 2200 MB none in 330 s (four starts on one tablet). */
#pragma once

struct ram_limits {
    int low_mb, crit_mb;            /* level 1 / 2 below this MemAvailable */
    int low_psi, crit_psi;          /* level 1 / 2 from this psi "some avg10" on */
    int low_swap_mb, crit_swap_mb;  /* level 1 / 2 below this SwapFree; 0: not looked at */
};

/* With little or no swap the free part is always small and says nothing: then only memory and psi count. */
constexpr long kRamSwapLeastMb = 4000;

enum { RAM_BY_FREE = 1, RAM_BY_PSI = 2, RAM_BY_SWAP = 4 };

/* The level this sample asks for: the highest of what the signals ask for one by one. A value that was not read is < 0 and
 * asks for nothing. by: the signals that ask for that level (0 at level 0). */
inline int ram_want(long avail_mb, double psi10, long swap_free_mb, long swap_total_mb, const ram_limits &l, int *by) {
    const int m = avail_mb < 0 ? 0 : avail_mb < l.crit_mb ? 2 : avail_mb < l.low_mb ? 1 : 0;
    const int p = psi10 >= l.crit_psi ? 2 : psi10 >= l.low_psi ? 1 : 0;
    const bool look = swap_total_mb >= kRamSwapLeastMb && swap_free_mb >= 0;
    const int s = !look ? 0 : swap_free_mb < l.crit_swap_mb ? 2 : swap_free_mb < l.low_swap_mb ? 1 : 0;
    const int want = m > p ? (m > s ? m : s) : (p > s ? p : s);
    if (by) *by = want == 0 ? 0 : (m == want ? RAM_BY_FREE : 0) | (p == want ? RAM_BY_PSI : 0) | (s == want ? RAM_BY_SWAP : 0);
    return want;
}

/* Up at once, down only after every signal has asked for less for hold_ms. below_since: kept between two calls, 0 at first. */
inline int ram_next(int level, int want, double now_ms, double hold_ms, double *below_since) {
    if (want >= level) {
        *below_since = 0;
        return want;
    }
    if (*below_since == 0) *below_since = now_ms;
    if (now_ms - *below_since < hold_ms) return level;
    *below_since = 0;
    return want;
}

inline const char *ram_by_text(int by) {
    static const char *const k[] = {"-", "free", "psi", "free+psi", "swap", "free+swap", "psi+swap", "free+psi+swap"};
    return k[by & 7];
}
