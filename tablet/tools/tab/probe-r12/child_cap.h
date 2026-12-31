/* ro.rh.child_cap=N (13; default unset: nothing here runs): page processes are ended before Android's limit of 32 children is near.
 *
 * With Chrome's javaless page processes every page is a child of one of our processes, and Android ends children beyond 32 without a rule we could
 * rely on. On a small phone lmkd ends the page with the highest priority number first. Here lmkd is a stand-in (slot_jni.cpp) that is told the same
 * numbers; this gives it the same job back, by the number of page processes in the place of free memory.
 *
 * The list. A page process is one that Android names with a user id of the range it gives to children of an app's own page starter. Its start time
 * and parent are written down at the first word about it. Out of the list goes what Android calls gone, what is dead or has another start time, and
 * everything when Android says so (LMK_PROCPURGE) or the connection closes from which the words came. Whose page it is /proc does not show: the command
 * line begins with /system/bin/zygote_next for all of them. An app other than the browser that starts pages this way is treated the same. The browser's short helpers come from the
 * same starter and most live some 20 ms, so a new one counts only 250 ms after the first word about it. One that lives longer counts like a page.
 *
 * When more than N count, those that are behind (900 or more, for 250 ms) are ended until N are left; when a new one counts and there are N or more,
 * all children are counted, and above 28 the same goes on until 28, with all children counted again directly before each such end. One at a time, the
 * next only when the last is dead; one that is still there after 5 s is said once and looked at once a second. First the highest number, then the
 * one that was in front longest ago. While the browser is in front it keeps every page behind below 900 except the one it can spare, so its own order
 * decides. A page that comes back to the front is loaded anew, as on a small phone.
 *
 *   ro.rh.child_look=1    writes down what it sees (tag R12Slot, "child-cap"): every number at the first word about it, and the list when it changed.
 *                         It has no clock of its own. Without child_cap it ends nothing
 *   ro.rh.child_wrong=1   test only: the start time is misread before every signal, so no signal may go out */
#pragma once
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

namespace child_cap {

constexpr int kBehind = 900, kFront = 200, kSettleMs = 250, kLeaveMs = 20, kLateMs = 5000, kLateLookMs = 1000, kChildren = 28, kPages = 256, kNamed = 4096;

struct Stat { char state; int parent; uint64_t start; };
struct Page {
    int pid, uid, adj, parent, from;    // from: the connection the words come from
    uint64_t start;
    int64_t behind, front;              // behind: at 900 or more since then, else 0. front: when it was last in front, or first named
    int64_t named;                      // the first word about it
    bool counts = false;                // 250 ms later
    const char *no = nullptr;           // why it may not be ended, when it was last asked
    bool asked = false, said = false;   // asked: at least once. said: the reason is in the log
};
struct State {
    int cap = 0; bool look = false, wrong = false;
    int n = 0; Page page[kPages];
    int counted = 0;                    // those of them that count, at the last step
    bool fresh = false;                 // a new one counts since the last look at all of /proc
    bool news = false;                  // any word about one
    int children = -1; unsigned looks = 0;      // of the last look at all of /proc
    int leaving = 0; uint64_t leaving_start = 0; int64_t leaving_since = 0;
    bool late = false, late_said = false; char late_state = 0;  // it is still there after 5 s, and in which state
    int named = 0; struct { int pid, uid; } name[kNamed];       // with look: the numbers Android has named so far
    int64_t next = -1;                  // the time of the next step without a word, -1 none
};

/* Process.FIRST_APP_ZYGOTE_ISOLATED_UID to LAST_: children of an app's own starter, of any user. */
inline bool of_a_starter(int uid) { int app = uid % 100000; return uid > 0 && app >= 90000 && app <= 98999; }

inline Page *find(State &s, int pid) { for (int i = 0; i < s.n; i++) if (s.page[i].pid == pid) return &s.page[i]; return nullptr; }
inline void drop(State &s, Page *p) { *p = s.page[--s.n]; s.news = true; }

inline int slurp(const char *root, int pid, const char *what, char *b, int cap) {
    char path[256]; snprintf(path, sizeof path, "%s/%d/%s", root, pid, what);
    int fd = open(path, O_RDONLY | O_CLOEXEC); if (fd < 0) return -1;
    int n = 0, r; while (n < cap - 1 && (r = (int)read(fd, b + n, (size_t)(cap - 1 - n))) > 0) n += r;
    close(fd); b[n] = 0; return n;
}
/* Fields 3, 4 and 22 of /proc/PID/stat; the name before them may hold anything. */
inline bool read_stat(const char *root, int pid, Stat *t) {
    char b[1024]; if (pid <= 1 || slurp(root, pid, "stat", b, sizeof b) <= 0) return false;
    const char *c = strrchr(b, ')'); unsigned long long start;
    if (!c || sscanf(c + 1, " %c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", &t->state, &t->parent, &start) != 3) return false;
    t->start = start; return true;
}
inline bool alive(const Stat &t) { return t.state != 'Z' && t.state != 'X'; }
inline bool same(const char *root, const Page &p) { Stat t; return read_stat(root, p.pid, &t) && alive(t) && t.start == p.start; }

/* A child as Android counts it: in a control group of our own user id that is named after another process. */
inline bool is_child(const char *root, int pid, int uid) {
    char b[1024], want[48]; if (slurp(root, pid, "cgroup", b, sizeof b) <= 0) return false;
    snprintf(want, sizeof want, "/uid_%d/pid_", uid);
    const char *c = strstr(b, want); return c && atoi(c + strlen(want)) != pid;
}
inline bool page_line(const char *root, int pid) { char b[64]; return slurp(root, pid, "cmdline", b, sizeof b) > 0 && strcmp(b, "/system/bin/zygote_next") == 0; }

/* With look: has Android not named this number with this uid before? */
inline bool first_word(State &s, int pid, int uid) {
    if (!s.look || s.named == kNamed) return false;
    for (int i = 0; i < s.named; i++) if (s.name[i].pid == pid && s.name[i].uid == uid) return false;
    s.name[s.named++] = {pid, uid}; return true;
}
/* Android's word about a process: its number, */
inline void word(State &s, const char *root, int pid, int uid, int adj, int from, int64_t now) {
    Page *p = find(s, pid);
    if (p && (p->uid != uid || !same(root, *p))) { drop(s, p); p = nullptr; }       // another process under a used number
    if (!of_a_starter(uid)) return;
    if (!p) {
        Stat t; if (s.n == kPages || !read_stat(root, pid, &t) || !alive(t)) return;
        p = &s.page[s.n++]; *p = Page{pid, uid, adj, t.parent, from, t.start, 0, now, now};
    }
    if (adj < kFront || p->adj < kFront) p->front = now;
    if (adj < kBehind) p->behind = 0; else if (!p->behind) p->behind = now;
    p->adj = adj; p->from = from; s.news = true;
}
/* that it is gone, that everything said so far is void, and the end of the connection it came from. */
inline void gone(State &s, int pid) { if (Page *p = find(s, pid)) drop(s, p); }
inline void purge(State &s) { if (s.n) s.news = true; s.n = 0; }
inline void closed(State &s, int from) { for (int i = s.n - 1; i >= 0; i--) if (s.page[i].from == from) drop(s, &s.page[i]); }

inline int count(const char *root, int uid) {
    DIR *d = opendir(root); if (!d) return -1;
    int n = 0; struct dirent *e;
    while ((e = readdir(d))) {
        int pid = isdigit((unsigned char)e->d_name[0]) ? atoi(e->d_name) : 0; struct stat st; Stat t;
        if (!pid || fstatat(dirfd(d), e->d_name, &st, 0) != 0 || (int)st.st_uid != uid) continue;
        n += read_stat(root, pid, &t) && alive(t) && is_child(root, pid, uid);
    }
    closedir(d); return n;
}
/* The starter never is in the list; besides, a process that has a child is no page. */
inline bool has_child(const State &s, int pid) { for (int i = 0; i < s.n; i++) if (s.page[i].parent == pid) return true; return false; }
/* Why this one may not be ended, or nullptr. */
inline const char *refusal(const State &s, const char *root, int uid, const Page &p) {
    char path[256]; struct stat st; Stat t; snprintf(path, sizeof path, "%s/%d", root, p.pid);
    if (p.adj < kBehind) return "it is not behind";
    if (stat(path, &st) != 0 || (int)st.st_uid != uid) return "it is not of our user id";
    if (has_child(s, p.pid)) return "it has a page process as a child";
    if (!is_child(root, p.pid, uid)) return "Android does not count it as a child";
    if (!read_stat(root, p.pid, &t) || !alive(t)) return "it is dead";
    if (t.parent != p.parent) return "it has another parent than at first";
    if (!page_line(root, p.pid)) return "it is not called like a page process";
    if (!page_line(root, p.parent)) return "its parent is not called like a page starter";
    return nullptr;
}
inline bool may_end(const State &s, const char *root, int uid, Page &p) {
    const char *no = refusal(s, root, uid, p);
    if (no != p.no) { p.no = no; p.said = false; }
    p.asked = true; return !no;
}
/* a goes before b */
inline bool sooner(const Page &a, const Page &b) { return a.adj != b.adj ? a.adj > b.adj : a.front < b.front; }

/* Is there something to do now? Without a word: only while a new one does not count yet, one is not behind for long enough, or an end is waited for. */
inline bool due(const State &s, int64_t now) { return (s.cap > 0 || s.look) && (s.news || (s.next >= 0 && s.next <= now)); }
inline int timeout(const State &s, int64_t now) {
    if (s.cap <= 0 && !s.look) return -1;
    if (s.news) return 0;
    return s.next < 0 ? -1 : s.next <= now ? 0 : (int)(s.next - now);
}

/* One step: the page process to end now, or none. The caller says so to last_look() directly before the signal and calls ended() after it. */
inline Page *step(State &s, const char *root, int uid, int64_t now) {
    s.next = -1; s.counted = 0;
    auto again_in = [&](int64_t ms) { if (s.next < 0 || now + ms < s.next) s.next = now + ms; };
    for (int i = s.n - 1; i >= 0; i--) {
        Page *p = &s.page[i];
        if (!same(root, *p)) { drop(s, p); continue; }
        if (int64_t left = p->named + kSettleMs - now; left > 0) { again_in(left); continue; }
        s.counted++; if (!p->counts) p->counts = s.fresh = true;
    }
    s.news = false;
    if (s.look) for (int i = 0; i < s.n; i++) if (s.page[i].behind && !s.page[i].asked) may_end(s, root, uid, s.page[i]);
    bool waits = false; Stat t{};
    if (s.leaving) {
        waits = read_stat(root, s.leaving, &t) && alive(t) && t.start == s.leaving_start;
        if (!waits) { s.leaving = 0; if (s.children > 0) s.children--; }
    }
    int cap = s.cap > 0 ? s.cap : 13;
    if (s.fresh) { s.fresh = false; s.children = -1; if (s.counted >= cap) { s.children = count(root, uid); s.looks++; } }
    if (s.cap <= 0) return nullptr;
    if (waits) { s.late_state = t.state; s.late = now - s.leaving_since >= kLateMs; again_in(s.late ? kLateLookMs : kLeaveMs); return nullptr; }
    if (s.counted <= cap && s.children <= kChildren) return nullptr;
    Page *best = nullptr;
    for (int i = 0; i < s.n; i++) {
        Page *p = &s.page[i]; if (!p->behind) continue;
        if (int64_t left = p->behind + kSettleMs - now; left > 0) { again_in(left); continue; }
        if ((!best || sooner(*p, *best)) && may_end(s, root, uid, *p)) best = p;
    }
    // Only the total asks for it, and that number may be old: short programs have gone meanwhile.
    if (best && s.counted <= cap) { s.children = count(root, uid); s.looks++; if (s.children <= kChildren) best = nullptr; }
    return best;
}
/* The last thing before the signal: is it still the process Android spoke of? */
inline bool last_look(const State &s, const char *root, const Page &p) {
    Stat t; return read_stat(root, p.pid, &t) && t.start + (s.wrong ? 1 : 0) == p.start;
}
/* The signal went out (or, sent false, it was another process): out of the list; the next step waits until it has left. */
inline void ended(State &s, Page *p, bool sent, int64_t now) {
    if (sent) { s.leaving = p->pid; s.leaving_start = p->start; s.leaving_since = now; s.late = s.late_said = false; }
    drop(s, p); s.news = false; s.next = now;
}

}  // namespace child_cap
