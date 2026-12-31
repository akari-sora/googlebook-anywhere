/* ro.rh.appzygote=1: eviction guard for the broker's victim choice (keeper and pool full).
 *
 * Seen on the Tab: the keeper evicted Chrome's freshly started renderers at guest
 * oom_adj 900 (Chrome binds a new renderer with a waived binding first) 0.5-3.3 s after they started, 2-4 times before
 * the page was visible; with a full pool, "pool full" evicted renderer :0 and the GPU process the same way in C.
 * Stock lmkd would not kill a cached process without memory pressure; the keeper does, to keep warm slots.
 *
 * Guarded (not a victim while another candidate exists):
 *   - a slot handed to a guest process less than grace_ms ago (its oom_adj is not settled yet);
 *   - a child process ("pkg:name") of a package whose main process ("pkg") is at oom_adj <= fg_adj
 *     (the app on top keeps its renderer, GPU and service children. A window behind it stands at 101 to 199 and is not
 *     covered here: az_instead_of_page).
 * The guard only diverts the choice to a victim at oom_adj >= floor_adj (default 800: SERVICE_B and cached); with
 * none there, the old choice stands (a foreground, perceptible or service process is never killed to keep a renderer).
 * Not covered: WebView renderers ("com.google.android.webview:sandboxed_process0:...") of another app (the Terminal):
 * their name prefix is the WebView package, not the client's.
 * Pure functions over the slot table, so tools/tab/probe-r12/tests/az_guard_test.cpp runs them off-device. */
#pragma once

#include <climits>
#include <string.h>

/* a child process of the package in front: its main process is at oom_adj <= fg_adj */
template <class S>
bool az_child_in_front(const S *s, int n, int i, int used_state, int fg_adj) {
    const char *c = strchr(s[i].nice, ':');
    if (!c || c == s[i].nice) return false;  /* a main process: its own oom_adj decides */
    size_t len = static_cast<size_t>(c - s[i].nice);
    for (int j = 0; j < n; j++) {
        if (j == i || s[j].state != used_state) continue;
        if (strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == '\0' && s[j].oom_adj <= fg_adj) return true;
    }
    return false;
}

template <class S>
bool az_guarded(const S *s, int n, int i, int used_state, double now, int grace_ms, int fg_adj) {
    if (s[i].t_used > 0 && now - s[i].t_used < grace_ms) return true;
    return az_child_in_front(s, n, i, used_state, fg_adj);
}

/* a page or graphics program, of any browser: Android calls a new one cached first, and the page comes after that */
inline bool az_page_program(const char *nice) {
    return strstr(nice, ":sandboxed_process") || strstr(nice, ":privileged_process");
}

/* Android itself has called it cached, and has sent no other value for ms: its first value (0, nobody has reported one) is none */
template <class S>
bool az_settled(const S &s, double now, double ms) {
    if constexpr (requires { s.adj_known; s.t_adj; }) return s.adj_known && s.oom_adj >= 900 && now - s.t_adj >= ms;
    else return false;
}

/* front_adj (spare_noticed: 100): in front = under it, or a window behind the front one. Android gives a visible program
 * 100 plus its place in the stack (101 to 199): with desktop windows that is every open app not on top, and ending it
 * closes its window. Exactly 100 is where services that are only perceptible by name stand, and stays free. */
inline bool az_in_front(int adj, int front_adj) {
    return adj < front_adj || (front_adj != INT_MIN && adj > front_adj && adj < 200);
}

/* The victim: highest oom_adj, then the oldest (lowest seq), among used slots at oom_adj >= min_adj.
 * keeper: protected names are never victims and there is no fallback (the keeper is only headroom).
 * pool full: pass 0 skips protected (and guarded), then fall back pass by pass so a spawn is never refused.
 * young_ms (pool full): a slot handed out less than that ago, with a value under young_below, is passed over while any
 * other unprotected one can go. It goes before every protected one and before the program in front, never never: the
 * last resort takes all of them together, as without the switch. A cached one goes as before: else a program in use
 * would pay for its place.
 * az: apply the guard; the guarded pass only takes victims at oom_adj >= floor_adj. Returns the slot index or -1.
 * spare_front_ms (pool full, with az; 0 = off): when the guarded pass finds nobody, look once more before the guard is given up. A
 * program inside its grace may go when it has been cached for that long (az_settled), but no child of the app in front and no page
 * or graphics program of any browser.
 * Seen in bursts of background starts: every other program was younger than the grace, so a page program of the browser in front
 * was ended, and 0.1 to 1.8 s later a helper of the same burst that had been cached all the time. */
template <class S, class P>
int az_pick_victim(const S *s, int n, int used_state, int min_adj, bool keeper, bool az, double now, int grace_ms,
                   int fg_adj, int floor_adj, P is_protected,
                   int front_adj = INT_MIN, bool (*spared)(const char *) = nullptr, int young_ms = 0, int young_below = 900,
                   int spare_front_ms = 0) {
    int passes = keeper ? 1 : (az ? 3 : 2);
    /* young_ms: first the passes that respect the protected ones without the young slots, then with them, then the last
     * resort as ever. The keeper only refills headroom and keeps its own rule. */
    const bool young = !keeper && young_ms > 0;
    const int rounds = young ? 3 : passes;
    for (int r = 0; r < rounds; r++) {
      const bool last = young && r == 2;
      const bool skip_young = young && r == 0;
      const int from = !young ? r : last ? passes - 1 : 0, to = !young ? r + 1 : last ? passes : passes - 1;
      for (int pass = from; pass < to; pass++) {
        bool skip_protected = keeper || pass < passes - 1;
        bool skip_guarded = az && pass == 0;
        int victim = -1;
        const int looks = skip_guarded && !keeper && spare_front_ms > 0 ? 2 : 1;
        for (int look = 0; look < looks && victim < 0; look++) {
            for (int i = 0; i < n; i++) {
                if (s[i].state != used_state || s[i].oom_adj < min_adj) continue;
                if constexpr (requires { s[i].marked; }) {  /* ro.rh.zb.confirm_ms: a start at a full pool asks about it */
                    if (s[i].marked) continue;
                }
                if (skip_young && s[i].oom_adj < young_below && s[i].t_used > 0 && now - s[i].t_used < young_ms) continue;
                if (skip_protected && (az_in_front(s[i].oom_adj, front_adj) || is_protected(s[i].nice) ||
                                       (spared && s[i].oom_adj < 900 && spared(s[i].nice))))
                    continue;
                if (skip_guarded && (s[i].oom_adj < floor_adj ||
                                     (look == 0 ? az_guarded(s, n, i, used_state, now, grace_ms, fg_adj)
                                                : !az_settled(s[i], now, spare_front_ms) || az_page_program(s[i].nice) ||
                                                  az_child_in_front(s, n, i, used_state, fg_adj))))
                    continue;
                if (victim < 0 || s[i].oom_adj > s[victim].oom_adj ||
                    (s[i].oom_adj == s[victim].oom_adj && s[i].seq < s[victim].seq)) {
                    victim = i;
                }
            }
        }
        if (victim >= 0) return victim;
      }
    }
    return -1;
}

/* Whose page or graphics program is slot i? By the value Android has reported for the main program of its browser ("pkg" of "pkg:name", the
 * same user's); that value goes to *main_adj. A fresh place stands at 0 before Android has said anything: that is no value. A program of
 * Android's WebView has no main program of its own name, so nobody knows whose it is. */
enum { AZ_NO_PAGE, AZ_UNKNOWN, AZ_AT_REST, AZ_VISIBLE, AZ_FRONT, AZ_KEPT, AZ_UNSAID };  /* the last two: az_whose alone */
template <class S>
int az_sight(const S *s, int n, int i, int used_state, int fg_adj, int *main_adj = nullptr) {
    const char *c = strchr(s[i].nice, ':');
    if (!c || !az_page_program(s[i].nice)) return AZ_NO_PAGE;
    const size_t len = static_cast<size_t>(c - s[i].nice);
    int adj = INT_MAX;
    for (int j = 0; j < n; j++) {
        if (s[j].state != used_state || !s[j].adj_known || s[j].uid / 100000 != s[i].uid / 100000) continue;
        if (strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == '\0' && s[j].oom_adj < adj) adj = s[j].oom_adj;
    }
    if (main_adj) *main_adj = adj;
    return adj == INT_MAX ? AZ_UNKNOWN : adj <= fg_adj ? AZ_FRONT : adj < 200 ? AZ_VISIBLE : AZ_AT_REST;
}

/* ro.rh.zb.spare_visible: the pool has chosen v. When that is a page or graphics program of the browser in front or of one that is
 * visible behind it (desktop windows: 101 to 199, which the guard above does not know), who can go instead? Only a program that Android
 * itself has called cached (900 or more): never one it has said nothing about, never one in use, none protected by name, and no page
 * program whose browser is not known. First one that is older than the grace, then a younger one, then another helper of the app in front.
 * Is there none, a page of a browser that is only visible goes before one of the browser in front. -1: v stays the choice.
 * So a start never fails or waits because of it, and what is ended without the switch is ended with it unless it is such a page.
 * keeper (it makes room before anybody asks for it): the first kind alone, that is one that got its place longer ago than the grace, no
 * helper of the app in front and no page of a browser in sight. min_adj: the keeper's own limit.
 * *kind: which of the four it is (AZ_OLDER to AZ_OTHER_PAGE). */
enum { AZ_OLDER, AZ_YOUNG, AZ_HELPER, AZ_OTHER_PAGE };
template <class S, class P>
int az_instead_of_page(const S *s, int n, int v, int used_state, double now, int grace_ms, int fg_adj, P is_protected, bool keeper = false,
                       int min_adj = 900, int *kind = nullptr) {
    const int whose = v < 0 ? AZ_NO_PAGE : az_sight(s, n, v, used_state, fg_adj);
    if (whose != AZ_VISIBLE && whose != AZ_FRONT) return -1;
    int best = -1, best_rank = INT_MAX;
    for (int i = 0; i < n; i++) {
        if (i == v || s[i].state != used_state || !s[i].adj_known || s[i].oom_adj < 900 || s[i].oom_adj < min_adj || is_protected(s[i].nice)) continue;
        if constexpr (requires { s[i].marked; }) {
            if (s[i].marked) continue;
        }
        const int of = az_sight(s, n, i, used_state, fg_adj);
        if (of == AZ_UNKNOWN || of == AZ_FRONT || (of == AZ_VISIBLE && whose != AZ_FRONT)) continue;
        const int rank = of == AZ_VISIBLE ? AZ_OTHER_PAGE : of == AZ_NO_PAGE && az_child_in_front(s, n, i, used_state, fg_adj) ? AZ_HELPER
                                                                                    : now - s[i].t_used < grace_ms ? AZ_YOUNG : AZ_OLDER;
        if (rank > best_rank || (keeper && rank != AZ_OLDER)) continue;
        if (rank == best_rank && (s[i].oom_adj < s[best].oom_adj || (s[i].oom_adj == s[best].oom_adj && s[i].seq > s[best].seq))) continue;
        best = i;
        best_rank = rank;
    }
    if (kind && best >= 0) *kind = best_rank;
    return best;
}

/* ro.rh.zb.spare_visible=2: whose page or graphics program is slot i, in finer words than az_sight's. Android keeps a program whose window
 * was put away above "cached" (200 to 899): in the source of Android 17 at 225 for five minutes, then at 700, for as long as the window can
 * come back. Its page programs are called cached all the same. And a browser that runs, of whose value Android has said nothing yet, is a
 * living one as well. No main program of that name at that user: AZ_UNKNOWN, as for every page of Android's WebView. */
template <class S>
int az_whose(const S *s, int n, int i, int used_state, int fg_adj, int *main_adj = nullptr) {
    int adj = INT_MAX;
    const int of = az_sight(s, n, i, used_state, fg_adj, &adj);
    if (of != AZ_NO_PAGE && main_adj) *main_adj = adj;
    if (of == AZ_AT_REST) return adj < 900 ? AZ_KEPT : AZ_AT_REST;
    if (of != AZ_UNKNOWN) return of;
    const size_t len = static_cast<size_t>(strchr(s[i].nice, ':') - s[i].nice);
    for (int j = 0; j < n; j++) {
        if (s[j].state == used_state && s[j].uid / 100000 == s[i].uid / 100000 && strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == '\0') return AZ_UNSAID;
    }
    return AZ_UNKNOWN;
}
/* how near its browser is to the person: 0 for no page program and for one whose browser does not run */
inline int az_near(int whose) {
    return whose == AZ_FRONT ? 5 : whose == AZ_VISIBLE ? 4 : whose == AZ_UNSAID ? 3 : whose == AZ_KEPT ? 2 : whose == AZ_AT_REST ? 1 : 0;
}
/* is slot i the main program of a browser whose page or graphics programs run? They end with it. */
template <class S>
bool az_has_pages(const S *s, int n, int i, int used_state) {
    const size_t len = strlen(s[i].nice);
    for (int j = 0; j < n; j++) {
        if (s[j].state == used_state && s[j].uid / 100000 == s[i].uid / 100000 && strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == ':' && az_page_program(s[j].nice)) return true;
    }
    return false;
}

/* ro.rh.zb.spare_visible=2: the pool has chosen v, a page or graphics program of any browser that runs. Who goes instead? Every program that
 * Android itself has called cached (900 or more) and that is no page program: first one older than the grace, then a younger one, then a
 * helper of the app in front. Never one that Android has said nothing about, none in use, none protected by name, no page of WebView, and no
 * main program of a browser with pages: they would end with it. Of two browsers that are not in sight none pays for the other. For a page of one in
 * sight a page of a browser farther from the person goes, the farthest first, and behind the pages at rest the main program of such a browser
 * (pages: a start at a full pool, or a keeper without a free place). -1: nobody, v stays the choice, so a start at a full pool gets its
 * place at once. keeper: as in az_instead_of_page, only one older than the grace, no helper of the app in front and no page in sight. */
template <class S, class P>
int az_instead_of_any_page(const S *s, int n, int v, int used_state, double now, int grace_ms, int fg_adj, P is_protected, bool keeper, int min_adj, bool pages,
                           int *kind = nullptr) {
    const int near = v < 0 ? 0 : az_near(az_whose(s, n, v, used_state, fg_adj));
    if (near == 0) return -1;
    int best = -1, best_rank = INT_MAX;
    for (int i = 0; i < n; i++) {
        if (i == v || s[i].state != used_state || !s[i].adj_known || s[i].oom_adj < 900 || s[i].oom_adj < min_adj || is_protected(s[i].nice)) continue;
        if constexpr (requires { s[i].marked; }) {
            if (s[i].marked) continue;
        }
        const int of = az_whose(s, n, i, used_state, fg_adj), at = az_near(of);
        const bool young = now - s[i].t_used < grace_ms;
        int rank;
        if (of == AZ_NO_PAGE && az_has_pages(s, n, i, used_state)) {
            if (!pages || near < az_near(AZ_VISIBLE) || (keeper && young)) continue;
            rank = AZ_OTHER_PAGE + 1;
        } else if (of == AZ_NO_PAGE) {
            rank = az_child_in_front(s, n, i, used_state, fg_adj) ? AZ_HELPER : young ? AZ_YOUNG : AZ_OLDER;
            if (keeper && rank != AZ_OLDER) continue;
        } else {
            if (!pages || at == 0 || near < az_near(AZ_VISIBLE) || at >= near || (keeper && (young || at >= az_near(AZ_VISIBLE)))) continue;
            rank = AZ_OTHER_PAGE + 2 * (at - 1);
        }
        if (rank > best_rank) continue;
        if (rank == best_rank && (s[i].oom_adj < s[best].oom_adj || (s[i].oom_adj == s[best].oom_adj && s[i].seq > s[best].seq))) continue;
        best = i;
        best_rank = rank;
    }
    if (kind && best >= 0) *kind = best_rank < AZ_OTHER_PAGE ? best_rank : AZ_OTHER_PAGE;
    return best;
}

/* ro.rh.zb.pages_last_ms: the pool has chosen v. When that is a page or graphics program of a browser that runs, who goes instead? A program
 * that Android itself has called cached (900 or more) and has said nothing else about for rest_ms. Only when there is none, a second look: at
 * rest for as long as v, but never less than AZ_JUST_MS. So nobody who has just finished a piece of work goes while another one has been at rest
 * for long. In both: one older than the grace first, then, for a start at a full pool alone, a younger one; of several the highest value (Android
 * gives a program with a window that somebody left a lower one than a program without), then the one at rest the longest, then the oldest. Never
 * one in use, however low it stands in Android's list (Google Play services at 800), none protected by name, no helper of the app in front, no page or graphics program and no main
 * program of a browser with such ones. -1: nobody, only pages are left, and v goes after all: this is an order, not a wall. Android gives the
 * highest value to the one used longest ago, so v is that page. *early: how many would have gone, but have not been at rest that long (in the last look).
 * Beside spare_visible=1, which speaks first and only for a browser in sight; spare_visible=2 has the same order, but its keeper leaves. */
constexpr double AZ_JUST_MS = 150;  /* a program that is called again right behind the choice: Android's word came 36 and 49 ms later (seen) */

template <class S, class P>
int az_instead_of_last(const S *s, int n, int v, int used_state, double now, int grace_ms, int fg_adj, P is_protected, bool keeper, int min_adj, double rest_ms,
                       int *early = nullptr) {
    if (v < 0 || az_near(az_whose(s, n, v, used_state, fg_adj)) == 0) return -1;
    const double own = s[v].adj_known && s[v].oom_adj >= 900 ? now - s[v].t_adj : rest_ms, least = own > AZ_JUST_MS ? own : AZ_JUST_MS;
    int best = -1;
    for (int look = 0; look < 2 && best < 0; look++) {
        if (look == 1 && least >= rest_ms) break;
        bool best_young = false;
        if (early) *early = 0;
        for (int i = 0; i < n; i++) {
            if (i == v || s[i].state != used_state || !s[i].adj_known || s[i].oom_adj < 900 || s[i].oom_adj < min_adj || is_protected(s[i].nice)) continue;
            if constexpr (requires { s[i].marked; }) {
                if (s[i].marked) continue;
            }
            if (az_page_program(s[i].nice) || az_has_pages(s, n, i, used_state) || az_child_in_front(s, n, i, used_state, fg_adj)) continue;
            const bool young = now - s[i].t_used < grace_ms;
            if (!az_settled(s[i], now, look == 0 ? rest_ms : least) || (keeper && young)) {
                if (early) ++*early;
                continue;
            }
            if (best >= 0) {
                const S &b = s[best];
                if (young != best_young ? young : s[i].oom_adj != b.oom_adj ? s[i].oom_adj < b.oom_adj : s[i].t_adj != b.t_adj ? s[i].t_adj > b.t_adj : s[i].seq > b.seq) continue;
            }
            best = i;
            best_young = young;
        }
    }
    return best;
}

/* ro.rh.zb.young_goes_ms: the pool has chosen v, behind every other step, and v is a page or graphics program of a browser that runs or stands under 900 (also: Android
 * has said nothing about it). Then the grace of the others counts only for young_ms: who goes instead? The oldest of those that got their place at least young_ms and less than the grace
 * ago and that Android itself has called cached (900 or more) and has said nothing else about for rest_ms (pages_last_ms; 0: nobody). Never by its age alone, none protected
 * by name, no page or graphics program of any browser or of WebView, no main program of a browser with such ones, no helper of the app in front. -1: nobody, v goes as before.
 * It is about the order: seen on an emulator, the keeper ended a page program that had been cached for 1.3 s (not the page in sight, and no tab reported a loss), while a program
 * without a window, cached for 0.8 s, was passed over because it was 1.8 s old; that one went 0.2 s later.
 * *could: how many could have gone; *early: how many could not only because they were too young or not at rest for long enough. */
template <class S, class P>
int az_young_instead(const S *s, int n, int v, int used_state, double now, int grace_ms, int fg_adj, P is_protected, int min_adj, double young_ms, double rest_ms,
                     int *could, int *early) {
    if (v < 0 || young_ms <= 0 || rest_ms <= 0) return -1;
    if (s[v].adj_known && s[v].oom_adj >= 900 && az_near(az_whose(s, n, v, used_state, fg_adj)) == 0) return -1;
    int best = -1;
    *could = *early = 0;
    for (int i = 0; i < n; i++) {
        if (i == v || s[i].state != used_state || !s[i].adj_known || s[i].oom_adj < 900 || s[i].oom_adj < min_adj || is_protected(s[i].nice)) continue;
        if constexpr (requires { s[i].marked; }) {
            if (s[i].marked) continue;
        }
        const double age = now - s[i].t_used;
        if (age >= grace_ms || az_page_program(s[i].nice) || az_has_pages(s, n, i, used_state) || az_child_in_front(s, n, i, used_state, fg_adj)) continue;
        if (age < young_ms || !az_settled(s[i], now, rest_ms)) {
            ++*early;
            continue;
        }
        ++*could;
        if (best < 0 || s[i].t_used < s[best].t_used || (s[i].t_used == s[best].t_used && s[i].seq < s[best].seq)) best = i;
    }
    return best;
}

/* ro.rh.zb.spare_ready_s: is slot i one of the at most three helpers (graphics, page) of a browser that was made ready before
 * anybody opened it? A helper is ready with its main process when it got its slot less than 15 s after it, and only for
 * ready_ms after the main process got its own; one that is older than the main process is none of them. Seen on the tablet: a keeper that wants free slots ended the graphics helper
 * and a page helper 7 to 8 s after Android had begun to make the browser ready, because at rest they have the highest value;
 * the first page then waits for new ones. The caller asks only for a browser whose main process is protected by name. */
template <class S>
bool az_ready_helper(const S *s, int n, int i, int used_state, double now, double ready_ms) {
    const char *c = strchr(s[i].nice, ':');
    if (s[i].state != used_state || !c || c == s[i].nice) return false;
    if (strncmp(c, ":sandboxed_process", 18) != 0 && strncmp(c, ":privileged_process", 19) != 0) return false;
    const size_t len = static_cast<size_t>(c - s[i].nice);
    double t = 0;  /* when the main process got its slot */
    for (int j = 0; j < n; j++) {
        if (s[j].state == used_state && strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == '\0') t = s[j].t_used;
    }
    if (t <= 0 || now - t >= ready_ms || s[i].t_used < t || s[i].t_used - t >= 15000) return false;
    int older = 0;
    for (int j = 0; j < n; j++) {
        if (j != i && s[j].state == used_state && s[j].seq < s[i].seq && s[j].t_used - t < 15000 &&
            strncmp(s[j].nice, s[i].nice, len) == 0 &&
            (strncmp(s[j].nice + len, ":sandboxed_process", 18) == 0 || strncmp(s[j].nice + len, ":privileged_process", 19) == 0))
            older++;
    }
    return older < 3;
}

/* ro.rh.zb.let_go: may this slot be ended although its name is one of those that are never ended? They are protected by the name alone,
 * for a reason that ends: the setup programs matter while somebody goes through the setup, the home screen of user 0 while user 0 is in
 * front. setup_user is the user whose finished setup the guest has read from Android (-1: not read). While it is not that user who is in
 * front, for instance when a new one begins the setup, nobody is let go. Only at rest, and not in the first least_ms of the program. */
template <class S>
bool az_let_go(const S &s, int used_state, int setup_user, int front_user, double now, double least_ms) {
    if (setup_user <= 0 || front_user != setup_user || s.state != used_state || s.pid <= 0) return false;
    if (!s.adj_known || s.oom_adj < 900 || now - s.t_used < least_ms) return false;
    const int user = s.uid / 100000;
    if (strcmp(s.nice, "com.google.android.apps.nexuslauncher") == 0) return user == 0;
    return (user == 0 || user == setup_user) &&
           (strcmp(s.nice, "com.google.android.setupwizard") == 0 || strcmp(s.nice, "com.google.android.desktop.setupwizard") == 0);
}

/* ro.rh.sched_fg_family: the pids of the front app's children - a used (or deferred-claimed) slot "pkg:x"
 * whose main process "pkg" is at oom_adj <= fg_adj - ascending, into pids[0..cap). The broker writes them to the
 * guest's /data/rh/fg-family; the guest's task-profile shim (rhshim_cg.c) keeps those processes off the little
 * cores and in the host's top-app group although the guest classes them background (a new renderer's waived
 * binding). A main counts only once the guest's lmkd reported its oom_adj for this occupancy (adj_known): a fresh
 * slot starts at 0 and would make every just-started background app look front. Returns the count. */
template <class S>
int az_fg_family(const S *s, int n, int used_state, int fg_adj, int *pids, int cap) {
    int k = 0;
    for (int i = 0; i < n && k < cap; i++) {
        if ((s[i].state != used_state && !s[i].claim) || s[i].pid <= 0) continue;
        const char *c = strchr(s[i].nice, ':');
        if (!c || c == s[i].nice) continue;
        size_t len = static_cast<size_t>(c - s[i].nice);
        for (int j = 0; j < n; j++) {
            if (j == i || s[j].state != used_state) continue;
            if (strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == '\0' && s[j].adj_known &&
                s[j].oom_adj <= fg_adj) {
                int v = s[i].pid, at = k++;
                while (at > 0 && pids[at - 1] > v) { pids[at] = pids[at - 1]; at--; }
                pids[at] = v;
                break;
            }
        }
    }
    return k;
}

/* ro.rh.zb.front_child: is `nice`, a process about to start, a GPU or page process of a browser in front? In front = its
 * main process holds a slot at 0 <= oom_adj <= fg_adj, reported by the guest's lmkd (< 0: persistent, not opened by the
 * user). Only Chromium's own process names: Play's main is at <= 100 too during a Chrome launch, and its ":background"
 * must not take the slots Chrome needs.
 * top_follow only knows children that start within its window after a top-app start: not those of an app whose main
 * process was already there when the user tapped it, and not a tab opened later. */
template <class S>
bool az_front_child(const S *s, int n, int used_state, int fg_adj, const char *nice) {
    const char *c = strchr(nice, ':');
    if (!c || c == nice) return false;
    if (strncmp(c, ":sandboxed_process", 18) != 0 && strncmp(c, ":privileged_process", 19) != 0) return false;
    size_t len = static_cast<size_t>(c - nice);
    for (int j = 0; j < n; j++) {
        if (s[j].state == used_state && s[j].adj_known && s[j].oom_adj >= 0 && s[j].oom_adj <= fg_adj &&
            strncmp(s[j].nice, nice, len) == 0 && s[j].nice[len] == '\0')
            return true;
    }
    return false;
}

/* ro.rh.zb.top_reserve_booting: may a background start take over a slot that still boots (and gets its own number at once),
 * or does the front app's reserve need it? warm / booting: free slots without a claim. In the replayed tablet starts the
 * reserve was short at the tap in 12 of 15 slow ones: only warm slots counted, so background starts took every refill
 * while it booted. waited_ms: a start that waits holds the guest's one start thread, so it may take any after max_ms. */
inline bool az_may_claim(int warm, int booting, int top_reserve, double waited_ms, double max_ms) {
    return warm + booting > top_reserve || waited_ms >= max_ms;
}

/* ro.rh.zb.boot_reserve: how many warm slots a background start leaves alone. Until the guest reports boot_completed the
 * pool holds only four (boot_target), so top_reserve=5 kept all of them from every background start of the boot: the
 * system UI then waited for a new slot beside four idle ones. boot_reserve < 0: the same reserve all the time. */
inline int az_reserve_now(int top_reserve, int boot_reserve, bool boot_completed) {
    return !boot_completed && boot_reserve >= 0 && boot_reserve < top_reserve ? boot_reserve : top_reserve;
}

/* A touch less than quiet_ms ago. The stored time outlives a restart of the device, the clock does not: a time well ahead
 * of now is an old one. A little ahead is a touch that came after now was read. */
inline bool az_touched_lately(double now_ms, double touch_ms, double quiet_ms) {
    const double age = now_ms - touch_ms;
    return touch_ms > 0 && age > -1000 && age < quiet_ms;
}

/* ro.rh.fg_nice_clamp: every process of the front package - front_pkg (the package of the latest top-app
 * start) while its main "pkg" is at 0 <= oom_adj <= fg_adj (reported by lmkd), the main and its children "pkg:x" (used
 * or deferred-claimed slots) - ascending, into pids[0..cap). Other packages at a low adj (Play's main sits at <= 100
 * during a Chrome launch on the Tab) are not listed. The broker writes them to the guest's /data/rh/fg-front; the
 * guest shim (rhshim_cg.c) keeps their threads at nice <= 0. Returns the count. */
template <class S>
int az_fg_front(const S *s, int n, int used_state, int fg_adj, const char *front_pkg, int *pids, int cap) {
    int k = 0;
    size_t plen = front_pkg ? strlen(front_pkg) : 0;
    if (plen == 0) return 0;
    for (int i = 0; i < n && k < cap; i++) {
        if ((s[i].state != used_state && !s[i].claim) || s[i].pid <= 0) continue;
        const char *c = strchr(s[i].nice, ':');
        size_t len = c ? static_cast<size_t>(c - s[i].nice) : strlen(s[i].nice);
        if (len != plen || strncmp(s[i].nice, front_pkg, plen) != 0) continue;
        bool front = false;
        for (int j = 0; j < n && !front; j++) {
            if (s[j].state != used_state) continue;
            front = strncmp(s[j].nice, s[i].nice, len) == 0 && s[j].nice[len] == '\0' && s[j].adj_known &&
                    s[j].oom_adj >= 0 && s[j].oom_adj <= fg_adj;  // < 0: persistent / system, not the front app
        }
        if (!front) continue;
        int v = s[i].pid, at = k++;
        while (at > 0 && pids[at - 1] > v) { pids[at] = pids[at - 1]; at--; }
        pids[at] = v;
    }
    return k;
}
