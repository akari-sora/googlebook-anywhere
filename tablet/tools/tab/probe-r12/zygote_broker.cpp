#include <climits>
#include <arpa/inet.h>
#include <android/log.h>
#include <errno.h>
#include <functional>
#include <fcntl.h>
#include <fnmatch.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <dirent.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include "rhslot_proto.h"
#include "az_guard.h"
#include "ram_level.h"

#define ZTAG "RhZygoteBroker"
#define ZLOGI(...) __android_log_print(ANDROID_LOG_INFO, ZTAG, __VA_ARGS__)
#define ZLOGE(...) __android_log_print(ANDROID_LOG_ERROR, ZTAG, __VA_ARGS__)
#define ZLOGS(line) __android_log_write(ANDROID_LOG_INFO, ZTAG, line)  /* up to 4000 letters; ZLOGI ends after 1023 */

/* Provided by slot_jni.cpp */
int lmkd_pending();  /* 1: a value of Android's is here and not taken in yet; 0: none; -1: nobody to ask */
extern char g_pkg_name[128];
int binder_register_all(const char *prefix, int pid, uint32_t uid, const char *ctx);

namespace {

constexpr int kNumSlots = 60;
constexpr int kMaxPrewarmWorkers = 6;
constexpr int kParkWorkers = 24;  /* ro.rh.zb.bg_park: launch workers (a parked slot keeps its worker until PONG) */
/* ZHANDOFF: warm, but already promised to a deferred spawn (async mode); never handed to anyone else. */
enum { ZFREE = 0, ZWARMING = 1, ZWARM = 2, ZUSED = 3, ZEVICTING = 4, ZHANDOFF = 5 };
constexpr int kCachedAppMinAdj = 900;

struct zslot {
    int state;
    int pid;
    int oom_adj;
    uint32_t seq;
    char nice[96];
    bool res_warmed;
    /* a deferred spawn owns this slot while it is still warming (claim != 0). */
    uint32_t claim;
    double t_warm0;
    uint32_t wgen;  /* changes every time a worker starts warming the slot */
    double t_used;  /* appzygote: when a guest process got this slot (acquire, then handoff) */
    uint32_t az_logged_seq;  /* the occupancy (seq) for which an "az-guard: spared" line was logged */
    uint32_t pf_logged_seq;  /* the same for "pages_free: keeper leaves" */
    int pw_nice;  /* ro.rh.zb.refill_nice: the nice this slot was prewarmed at (0: a waited-on prewarm, or off) */
    bool adj_known;          /* the guest's lmkd reported oom_adj for this occupancy (fg-family / fg-front) */
    double t_adj;            /* when that report came */
    int uid;                 /* keeper_bounce: the guest uid of this occupancy (set at the spawn) */
    uint32_t kb_logged_seq;  /* keeper_bounce: the occupancy (seq) for which a "keeper_bounce: kept" line was logged */
    uint32_t ready_logged_seq;  /* spare_ready_s: the occupancy (seq) for which a "ready: passed over" line was logged */
    bool parked;     /* ro.rh.zb.bg_park: the warming slot process is SIGSTOPped (pid published, warm held) */
    double t_parked;
    bool claim_top;  /* the deferred claim on this slot is never parked (top / top-follow / protected spawn) */
    bool parkable;   /* the park decision ran at its pid publish (after boot_completed, no top waiter) */
    double t_pid;     /* bg_park: when this warm's pid was published */
    double parked_ms; /* bg_park: time this warm has spent parked (finished parks) */
    double t_ask;     /* confirm_ms: since when somebody asks about the program here, and its seq */
    uint32_t ask_seq;
    double t_left;    /* when the last question about it stopped */
    bool marked;      /* ro.rh.zb.confirm_ms: a start at a full pool asks about it; no other one picks it meanwhile */
    uint32_t adj_n;   /* values Android sent for this place */
    int asking;       /* questions that run about the program here at this moment */
    double t_mark;    /* the "end:" and "confirm:" lines only: since when somebody has asked about it without a break */
    int m_adj, m_low; /* the "end:" line: value at the mark, the lowest since; meaningful if m_known */
    bool m_known;
    uint64_t m_words; /* values for any program, and adj_n, at the mark */
    uint32_t m_adj_n;
    double t_end;     /* ro.rh.zb.wait_under_way: when the pool began to empty this place (ZEVICTING) */
};

/* Pool switches. Defaults keep the old behaviour; values come from <files>/tune.prop
 * (ro.rh.zb.<key>=<int>), the same file `tab_s9_run.py tune` writes for the guest. */
struct zcfg {
    int keeper = 0;          /* keep >= N slots not in use (free/warming/warm) by evicting cached guest procs */
    int keeper_adj = kCachedAppMinAdj;  /* only procs at or above this oom_adj are evicted by the keeper */
    int async = 0;           /* reply the pid before the slot is warm when no warm slot may be taken */
    int top_reserve = 0;     /* with async: background spawns leave the last N warm slots to top-app spawns */
    int boot_reserve = -1;   /* top_reserve before boot_completed (az_reserve_now; -1: the same) */
    int top_follow = 0;      /* for N s after a top-app spawn, its package's other processes (Chrome's GPU and
                                renderer services) count as top-app too */
    int top_follow_n = 0;    /* Files: within the top_follow window, the first N spawns of OTHER
                                packages count as top-app too. A just-opened app pulls in content providers on its
                                critical path (DocumentsUI queries media, externalstorage, docs and the Terminal's
                                provider one after another); with top_reserve they could not take the reserved warm
                                slot and each waited for a fresh one (t26 PK1: 1.06/1.32/1.63 s in a serial chain,
                                Files Displayed 6.8 s). 0 = off. */
    int files_follow = 0;    /* Files asks its four document providers one after the other and shows nothing before the
                                last one has answered. With top_reserve=5 none of them got one of the 3 to 5 warm slots
                                that lay free (tablet, 20 of 20 rounds). For this many seconds after Files' start, and
                                only while it is the last app started in front, each of the four (same Android user) may
                                take a reserved slot, once. Unlike top_follow_n it names them: behind Chrome's start and
                                in the boot wave nothing changes. 0 = off. */
    int burst_conc = 0;      /* with async: while spawns wait for a slot to claim, allow this many prewarms at once */
    int boot_conc = 1;       /* concurrent prewarms before boot_completed */
    int post_conc = 2;       /* concurrent prewarms after boot_completed */
    int boot_target = -1;    /* warm target before boot_completed (-1: the launcher's flags, default 4) */
    /* round 2 (t7: P cost login 6.7 -> 13.6 s and pacing 99.5 -> 56 fps; host load1 max 44-62 vs
     * 20-27; 16-21 prewarms in the login window vs 5-11; keeper evictions inside the scroll) */
    int prewarm_low = 0;     /* the slot's guest thread prewarms on the slowest cluster at nice prewarm_nice; a
                                top-app claim boosts it, the handoff restores it (fast cores for top-app spawns) */
    int prewarm_nice = 11;
    int refill_conc = 0;     /* > 0: at most this many prewarms nobody waits for (pool refill) at once */
    int quiet = 0;           /* no pool refill, resource upgrade or keeper eviction while the user is busy (input
                                within quiet_ms, guest frames >= busy_fps, or a top-app spawn within
                                quiet_after_top_ms); background spawns that wait get busy_bg_conc prewarms */
    /* keeper_busy: does the keeper free places while quiet says that the user is busy? 0 (default) = no, it waits. 1 = yes. 2 = yes, but
     * not within quiet_ms of a touch. The refill keeps to quiet either way. Seen in rounds on an emulator: starts in the back come in a
     * row just then, 15 to 27 within one such wait, and each one behind the last free place ended a program itself (z_keeper_waits_locked). */
    int keeper_busy = 0;
    /* keeper_busy_after_s=N > 0: until N s behind the last start of the home screen in front the keeper keeps to quiet as without
     * keeper_busy, so the login stays as it is today. Before the first such start too, but not longer than 60 s behind Android's word that
     * it has started: at the end of a new guest's setup the home screen is not started in front (z_after_home_locked). */
    int keeper_busy_after_s = 0;
    int quiet_ms = 1500;
    int busy_fps = 30;
    int quiet_after_top_ms = 6000;
    int busy_bg_conc = 1;
    /* front_child=1: a GPU or page process of the browser in front counts as top-app whenever it starts, not only within
     * top_follow seconds of a top-app start (az_front_child) */
    int front_child = 0;
    /* top_reserve_booting=1: top_reserve also keeps slots that still boot (az_may_claim), for at most 1 s a start. Not
     * before boot_completed and not within quiet_after_top_ms of a top-app start: the login and the paint come first. */
    int top_reserve_booting = 0;
    /* reserve_yield=<n>: a background start takes a slot of the top reserve before it ends a process with oom_adj < n.
     * 900: nothing that is not cached ends while the reserve has a slot. 1: as 500, what the user can notice. */
    int reserve_yield = 0;
    /* spare_noticed=1: "pool full" passes over the programs whose end a person notices (z_pool_spared) as long as any
     * other can go, and over every program under az_fg_adj (in front, or just begun at 0), so that a helper in front is not
     * taken in a listed one's place. Nobody waits and no start fails: with nothing else left, the highest adj goes. */
    int spare_noticed = 0;
    /* ro.rh.zb.spare_gms=1 (with spare_noticed): Google Play services' lasting process is on that list too */
    int spare_gms = 0;
    /* spare_ready_s=<s>: the at most three helpers of Chrome when Android has made it ready (az_ready_helper) are passed
     * over for this long after its main process got its slot: by the keeper always, by "pool full" while any other program
     * at rest can go. With none at rest left the three go before every program in use. 0 = off. */
    int spare_ready_s = 0;
    /* let_go=1 (with keeper): while the memory watcher says "short" the keeper ends the setup programs of a finished setup and user 0's
     * home screen (az_let_go), each once, and their places stay empty until a start waits for one. One place stays warm. 0 = off. */
    int let_go = 0;
    /* stuck_ms=<ms>: a place that warms without a process for longer than this does not count as coming. Seen twice in
     * 2,173 endings: Android was still creating the slot's service when its process ended, took that for a crash and held
     * the restart back past the 6 s a start waits, while "pool full" ended nothing because that place was "warming". 0 = off. */
    int stuck_ms = 0;
    /* confirm_ms=<ms>: the keeper and "pool full" do not end a program they picked at once: they mark it, wait, and end it
     * only if Android has not raised it meanwhile (its value under the one at the pick and under 900: it stays). The value
     * it was picked with can be out of date, or Android is just about to need it. 0 = off: ended at once.
     * confirm_starts=0: only the keeper asks. Nobody waits for the keeper; a start at a full pool stands there with a person
     * in front of it, so it ends what it picked at once. 1: such a start asks too. */
    int confirm_ms = 0;
    int confirm_starts = 0;
    /* wait_under_way=<ms> (with async=1): a start at a full pool ends nobody while places are being emptied already, at least one for each
     * start that waits: it waits for the one that is coming. At most this long, a start for the app in front at most kUnderWayTopMs, and only
     * once; an end that is older than this does not count. Then it ends a program as without the switch. 0 (default) = off. */
    int wait_under_way = 0;
    /* spare_young_ms=<ms>: "pool full" passes over a program that got its slot less than this ago and is under 900 while
     * another can go. Android's list gives such a one the number of a program at rest (200) while it is still loading.
     * A cached one goes as before. 0 = off. */
    int spare_young_ms = 0;
    /* spare_front_ms=<ms> (with ro.rh.appzygote): before "pool full" ends a page or graphics program of the app in front, it ends
     * a program younger than az_grace_ms that Android has called cached for this long, never a page or graphics program of any
     * browser (az_pick_victim). 0 (default) = off. */
    int spare_front_ms = 0;
    /* spare_visible=1 (with ro.rh.appzygote): the pool does not end a page or graphics program of the browser in front, or of one that is
     * visible behind the front window, while another program can go that Android has called cached (az_instead_of_page). "pool full"
     * takes it after all when there is no other, so every start gets its place. The keeper then ends nobody and looks again, as long as two
     * places are not in use; with fewer it takes it as well. 0 (default) = off.
     * spare_visible=2: the same for a page or graphics program of every browser whose main program runs, also of one that was left or that
     * was made ready and has no window yet (az_instead_of_any_page): every program at rest that is no page goes before it. The keeper takes such
     * a page only when no place is free: with 1 a start took one of the two and the page went 0.1 s later (seen on an emulator). */
    int spare_visible = 0;
    /* pages_last_ms=<ms> (with ro.rh.appzygote): the keeper and "pool full" end a page or graphics program of a browser that runs only when no
     * other program has been at rest for this long, or, when there is none, for as long as it and 150 ms (az_instead_of_last). Is there none, it goes as before: nobody waits and nothing is held
     * back. Seen in rounds on an emulator: such a program stands at 906 and the others at rest at 905, so it was the first of every choice, and
     * the browser was still bound to it. 0 (default) = off. */
    int pages_last_ms = 0;
    /* pages_free=<n> (with pages_last_ms): when only page or graphics programs of browsers that run are left to go, the keeper ends one only while
     * fewer than n places are not in use; else it ends nobody and looks again. A start that finds no place takes one, as before.
     * With n = 1 the last free place is the only one that such a program pays for; the other places of the keeper's
     * reserve are made by programs at rest that are no pages, or not at all. 0 (default) = off: it ends one for each place of the reserve. */
    int pages_free = 0;
    /* young_goes_ms=<ms> (with pages_last_ms): when the keeper or "pool full" would end a page or graphics program of a browser that runs or a program under 900,
     * az_grace_ms counts only for this long: the oldest young program that has had its place for so many ms and has been at rest for pages_last_ms goes instead
     * (az_young_instead). Is there none, it goes as before. At az_grace_ms and above it changes nothing. 0 (default) = off. */
    int young_goes_ms = 0;
    /* start_over=<0|1|2> (with async and keeper): a start at a full pool takes a place ABOVE the <places> of the pool and ends nobody, at most
     * kOverMost of them at once and never more than the app has. 1 = only when no other program is at rest than page or graphics programs of
     * browsers that run; 2 = always, at once and without a question. The next place that comes back takes the one above away again, and the
     * keeper sees to it: its reserve counts as not whole until then. It ends for this whom it ends for any other place, never by force: with
     * pages_free a page program at rest only while fewer places than that are free, or when the pool has been above for kOverSoftMs without a break.
     * When both are taken the start goes as without the switch. The price is up to two processes more until somebody can go. 0 (default) = off. */
    int start_over = 0;
    /* spare_young_below=<n>: only a young program with a number under this is passed over (900: all but cached ones).
     * Passing over one makes an older one pay; a low limit keeps that to the programs that would be missed. */
    int spare_young_below = 900;
    /* places=<n>: how many of the pool's places are used, 48..kNumSlots; the ones above stay free for ever */
    int places = kNumSlots;
    int keeper_rate_ms = 0;  /* minimum time between two keeper evictions */
    /* > 0 (with async=1): a prewarm nobody waits for (pool refill) runs at this nice on all cores (no cluster pin;
     * the slot's guest thread sets it from RH_REFILL_NICE, every thread it creates inherits it). Threads still at it
     * go back to nice 0 when a spawn claims the slot (again on every 100 ms wake of the deferred handoff and right
     * before the handoff's OK), or after kRefillLateMs of waiting for PONG, so the old PONG deadline holds.
     * Waited-on prewarms (spawns waiting to claim: burst, top claim, starved) and a refill that restores the top-app
     * reserve (fewer than max(1, top_reserve) unclaimed warm/warming slots) stay at nice 0. */
    int refill_nice = 0;
    /* slot_nice0=1: a slot is born at normal priority. The guest thread otherwise inherits nice -10 from this app's own
     * thread, which the host raises while the app is in front, and every slot keeps it: calendar or a media scan then
     * weighs as much as the app the user opened. With it a slot starts at kSlotNiceMark, and the spawn that takes it moves
     * those threads: to -10, as ActivityManager gives a top app, for whoever the user waits for (z_nice_exempt; also while
     * the slot still boots), to 0 for a background start. A slot that refill_nice slows keeps the rules above. */
    int slot_nice0 = 0;
    /* 0: a booting slot does not load the system fonts. ActivityThread.handleBindApplication calls Typeface.setSystemFontMap in
     * every app: with system_server's shared map, or with null, which loads the preinstalled fonts again. Either way the slot's
     * own map is replaced before the app's first line runs. */
    int slot_fonts = 1;
    /* 1 (with refill_nice): background work runs at refill_nice too. A prewarm started while only background spawns
     * wait to claim (no top-app or top-follow waiter) starts at the nice, and a background claim (deferred or warm
     * pick; not top-app, not top-follow) does not boost its slot: it stays at the nice for up to refill_nice_bg_ms
     * after the claim. The hold ends early while any spawn waits for a slot (held slots keep prewarm workers busy,
     * and a waiting spawn blocks the guest's zygote queue, top-app starts included), at the 4 s late boost, and at the
     * handoff's OK, so the app itself starts at nice 0. Top and top-follow claims, the top-app reserve, SystemUI,
     * the launcher and the other protected processes, the IME, and everything before boot_completed are never
     * niced (z_nice_exempt). t18/t25: the QS window holds the post-login start wave (5-9 deferred background first starts, each
     * warming 2.5-6 s at nice 0 next to SystemUI). */
    int refill_nice_bg = 0;
    /* 1 (with async=1): pid now, warm later. A waiting spawn always gets a slot and pid answered at once (launches
     * are not held by the conc limits or quiet while spawns wait, up to kParkWorkers), so the guest's serial start
     * queue never blocks behind a background start; t27 BB: Chrome's START -> Start proc 2.1-6.5 s behind 1-5
     * background starts. The CPU is capped instead: a warming slot whose pid is published while bg_park_conc other
     * warms run (and no top / top-follow spawn waits) is parked with SIGSTOP; parked slots resume as running warms
     * finish (claimed ones first, by claim time, then by park time). A top / top-follow claim on a parked slot
     * resumes it at once (so does a claim by SystemUI, the launcher, the setup wizard or the IME); a claimed parked
     * slot resumes at claim + bg_park_max_ms at the latest (inside AMS's attach timeout, see kParkAttachBudgetMs); the
     * PONG deadline only counts unparked time. Before the guest's boot_completed nothing changes (boot gate): no
     * parking, no extra launches. */
    int bg_park = 0;
    int bg_park_conc = 2;
    int bg_park_max_ms = 4000;
    /* ro.rh.zb.bg_park_user_gate=1: the bg_park gate also stays closed until the incoming user's first top-app start
     * (uid >= 100000: the desktop user's launcher after the login). The post-login wave before it (the user-0
     * launcher, managedprovisioning, android.process.media / acore, vending, shell: 5-29 s after
     * boot_completed in all 24 rounds) then runs as without bg_park. Never seen: bg_park stays inert. */
    int bg_park_user_gate = 0;
    /* ro.rh.zb.sync_pkgs=<name,glob,...> (with async): spawns of these process names (exact, or fnmatch globs such as
     * *.providers.*) are never answered early nor parked: they take a warm slot, or claim a warming one and wait
     * for it in the request like a warm spawn without async (C), and the pid goes back after the handoff. Each one
     * holds the guest's serial start queue for its wait. Empty (default): no change. */
    std::vector<std::string> sync_pkgs;
    int refill_nice_bg_ms = 2500;
    /* host-pressure RAM bridge: the broker samples host memory every 2 s and writes a pressure level into the guest
     * (/data/rh/ram-level); gb-diet.sh maps it to the guest's memory factor and cached-process cap, so the guest
     * trims its own cached apps (oldest first, with onTrimMemory) before the host has to */
    int ram_bridge = 0;
    int ram_low_mb = 1000;   /* level 1 below this MemAvailable (or psi some avg10 >= ram_low_psi) */
    int ram_crit_mb = 600;   /* level 2 below this (or psi >= ram_crit_psi) */
    int ram_low_psi = 10;
    int ram_crit_psi = 30;
    int ram_low_swap_mb = 0;   /* level 1 also below this SwapFree (ram_level.h); 0: the free swap is not looked at */
    int ram_crit_swap_mb = 0;  /* level 2 also below this SwapFree; 0: not looked at */
    int ram_hold_s = 10;     /* a lower level must hold this long before the bridge relaxes */
    int ram_sample = 0;      /* log the host memory sample every 10 s (implied by ram_bridge) */
    int post_target = -1;    /* warm target after boot_completed (-1: max(8, flags)) */
    /* ro.rh.appzygote=1 (az_guard.h): the keeper and "pool full" do not evict a slot younger than
     * az_grace_ms, nor a child ("pkg:x") of a package whose main process is at oom_adj <= az_fg_adj, while another
     * victim exists */
    int appzygote = 0;
    int az_grace_ms = 2000;
    int az_fg_adj = 100;
    int az_floor_adj = 800;  /* the guard only diverts to a victim at oom_adj >= this (SERVICE_B and cached) */
    /* ro.rh.sched_fg_family=1: publish the front app's child pids (az_fg_family, threshold az_fg_adj) to
     * the guest's /data/rh/fg-family for the task-profile shim (rhshim_cg.c, same guest property) */
    int sched_fg_family = 0;
    /* ro.rh.fg_nice_clamp=1: publish every process of the front package (latest top-app start, az_fg_front) to the guest's
     * /data/rh/fg-front; the guest shim keeps their threads at nice <= 0 (same guest property) */
    int fg_nice_clamp = 0;
    /* ro.rh.zb.keeper_bounce=1 (with keeper): a process name the keeper evicted that the guest starts again within
     * keeper_bounce_ms turns sticky, and the keeper skips it for the rest of the session (pool full still may evict
     * it); the foreground user's IME (Gboard, or dev.iml1s.rehost.ime with ro.rh.ime=rh) is never a keeper victim.
     * 110 of 286 keeper evictions (38%) were started again within 120 s (gms.unstable 13/13,
     * android.process.media 12/12, gms 8/8). The sticky set starts empty at every boot and each name is evicted about
     * once per session there, so learning alone rarely fires in time: ro.rh.zb.keeper_sticky=<name,glob,...> makes
     * names sticky from the start (same rules). */
    int keeper_bounce = 0;
    int keeper_bounce_ms = 60000;
    std::vector<std::string> keeper_sticky;
    int ime_rh = 0;  /* ro.rh.ime=rh: the guest's IME is dev.iml1s.rehost.ime (guest_slot_r12.sh) */
    /* ro.rh.zb.bg_claim_newest=1 (with async): a background deferred claim takes the NEWEST unclaimed
     * warming slot, a top-app / top-follow claim the oldest (first ready). Without it every claim takes the oldest,
     * so a background start storm keeps the most advanced warming slots and a top start that finds no warm slot gets
     * the youngest (seen: Chrome claimed a slot 1.9 s into its prewarm, ready 6.8 s later, am 10.4 s). */
    int bg_claim_newest = 0;
    /* ro.rh.zb.follow_earmark=1 (with async and top_follow): on a top-app start, keep the most advanced
     * unclaimed warm-or-warming slot for that package's ":x" children (Chrome's GPU process) for top_follow s.
     * Background spawns skip it (warm pick and deferred claim); an unused earmark is released at the window's end.
     * Unlike top_reserve it covers a warming slot, lasts only the follow window and serves one package. With no
     * free slot at the start, the next prewarm the pool starts is earmarked (and warms at full speed). */
    int follow_earmark = 0;
    int bootimg = 0;         /* ro.rh.bootimg=1: one moved copy of ART's boot image for all app slots, see z_bi below */
    int slot_exit = 0;       /* ro.rh.slot_exit, read here for bootimg only: 1 = a start ends what is left of the last one */
};
zcfg g_cfg;
void z_fgfam_publish_locked();
void z_comp_open(const std::string &front);  /* fg_companions (defined after the publisher) */

pthread_mutex_t g_zmu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_zcond = PTHREAD_COND_INITIALIZER;
zslot g_slots[kNumSlots];
uint32_t g_zseq = 1;
uint32_t g_zclaim = 1;
uint32_t g_zwgen = 1;
int g_target_warm = 4;
int g_target_warm_boot = 4;
int g_target_warm_postboot = 8;
int g_boot_completed = 0;
/* keeper_bounce state (g_zmu): the keeper's recent evictions (name, time), names learned sticky, the user of the latest
 * top-app spawn, bounces seen, keeper picks diverted from a sticky / IME slot */
std::vector<std::pair<std::string, double>> g_kb_evicted;
std::vector<std::string> g_kb_sticky;
int g_fg_user = 0;
unsigned long g_n_kb_bounce = 0, g_n_kb_kept = 0;
/* let_go. Written by the memory watcher: until when memory counts as short, and the user whose finished setup the guest has read */
std::atomic<double> g_short_until{0};
std::atomic<int> g_setup_user{-1};
struct zgone { std::string nice; int uid; double at; bool back; };
std::vector<zgone> g_let_gone;  /* g_zmu: the programs let go in this run, never one twice */
constexpr double kShortHoldMs = 60000, kLetGoLeastMs = 60000;
constexpr size_t kKbMax = 64;
int g_user_top_seen = 0;  /* bg_park_user_gate: a top-app spawn with uid >= 100000 was seen */
/* bg_park's gate: after the guest's boot_completed, and with bg_park_user_gate after the incoming user's first
 * top-app start (g_zmu) */
bool z_park_open_locked() { return g_boot_completed && (!g_cfg.bg_park_user_gate || g_user_top_seen); }
/* sync_pkgs: this process name is listed */
bool z_sync_nice(const char *nice) {
    for (const auto &p : g_cfg.sync_pkgs) {
        if (fnmatch(p.c_str(), nice, 0) == 0) return true;
    }
    return false;
}
int g_classpath_loaded = 0;
int g_rr = 0;
char g_zbf[128];
char g_zrootfs[512];
char g_zshim[512];
std::vector<std::string> g_zenvs;
int g_zbroker_started = 0;
int g_claim_waiters = 0;  /* async spawns blocked in acquire_slot because no warming slot could be claimed */
int g_claim_waiters_top = 0;  /* ... of them top-app (or top-follow) spawns */
int g_claim_waiters_exempt = 0;  /* ... of them exempt from refill_nice_bg (top, protected, IME, before boot) */
/* round-2 counters, logged as "zb stats" every 10 s when a round-2 switch is on */
unsigned long g_n_pw_refill = 0, g_n_pw_waiter = 0, g_n_pw_busy = 0, g_n_keeper_skip_busy = 0, g_n_boost = 0,
              g_n_restore = 0, g_n_threads_restored = 0, g_n_refill_skip_busy = 0;
unsigned long g_n_bg_newest = 0;  /* bg_claim_newest: background claims that took a newer slot than the oldest */
/* follow_earmark state (g_zmu): the slot (-1 none), or pending (the next prewarm), for g_em_pkg's children until
 * g_em_until (znow_ms) */
int g_em_slot = -1;
bool g_em_pending = false;
std::string g_em_pkg;
bool z_em_is(int i);  /* the bg_park decision below must never park the follow_earmark slot */
double g_em_until = 0;
unsigned long g_n_em_set = 0, g_n_em_pending = 0, g_n_em_used = 0, g_n_em_expired = 0;
/* ro.rh.zb.follow_earmark_pkgs=<pkg,pkg|*>: the top-app packages that get an earmark (t27/t28: the login app and the
 * launcher start as top apps 27-54 s before the Chrome tap and never start a ":x" child, so an earmark for them would
 * only hold a slot back from the post-login storm for top_follow s) */
std::string g_em_pkgs = "com.android.chrome";
/* Is pkg in the comma list csv ("*" = any)? Elements are trimmed of spaces and tabs, as sync_pkgs' are. */
bool z_csv_has(const std::string &csv, const std::string &pkg) {
    if (pkg.empty()) return false;
    size_t a = 0;
    for (;;) {
        size_t c = csv.find(',', a);
        size_t b = c == std::string::npos ? csv.size() : c, x = a;
        while (x < b && (csv[x] == ' ' || csv[x] == '\t')) x++;
        while (b > x && (csv[b - 1] == ' ' || csv[b - 1] == '\t' || csv[b - 1] == '\r' || csv[b - 1] == '\n')) b--;
        if (b - x == 1 && csv[x] == '*') return true;
        if (b > x && csv.compare(x, b - x, pkg) == 0) return true;
        if (c == std::string::npos) return false;
        a = c + 1;
    }
}
bool z_em_pkg_ok(const std::string &pkg) { return z_csv_has(g_em_pkgs, pkg); }
/* ro.rh.fg_companions=<pkg,..> (with ro.rh.fg_companion_fronts=<pkg,..>, default com.android.chrome):
 * for top_follow s (10 s when top_follow is 0) after a top-app start of a front package, the companions' processes
 * (main and ":x") are listed in fg-family (with ro.rh.sched_fg_family=1 the guest shim keeps them out of background
 * groups and little cores) and their threads above nice 0 are set to 0, restored when the window ends. t28 KD1/RHS1:
 * Chrome's navigation waited ~2 s for the Safe Browsing verdict from GMS (C1, quiet: <= 0.4 s). */
std::string g_comp_pkgs;  /* "" = off */
std::string g_comp_fronts = "com.android.chrome";
double g_comp_until = 0;
uint32_t g_comp_gen = 0;
struct z_comp_rec { int pid, tid, nice; };  /* a thread set to nice 0, the nice it had */
std::vector<z_comp_rec> g_comp_reniced;     /* g_comp_mu */
/* g_comp_mu serializes a window's open (gen bump, renice, record) against an end (take the records, restore): the
 * end of window N and the open of window N+1 can not interleave, so N's restore never lands after N+1's renice.
 * Order: g_comp_mu, then g_zmu (briefly). */
pthread_mutex_t g_comp_mu = PTHREAD_MUTEX_INITIALIZER;
unsigned long g_n_comp_windows = 0, g_n_comp_threads = 0, g_n_comp_restored = 0;
/* ro.rh.zb.refill_nice: prewarms started at the nice (of them for background-only waiters), refills kept at 0 for the top-app reserve; boost passes that
 * moved threads (claim / deferred-handoff rescan / before OK / late PONG / end of a background hold); threads moved
 * back to 0; setpriority failures */
/* ro.rh.zb.bg_park: parks; resumes by reason; most running (unparked) parkable warms (launched after boot_completed
 * with no top waiter, not claimed by a top / protected spawn) seen after a park decision or a resume pass; longest
 * park; claims that landed on a parked slot (top or protected / background) */
unsigned long g_n_park = 0, g_n_res_fifo = 0, g_n_res_deadline = 0, g_n_res_top = 0, g_n_res_evict = 0,
              g_n_park_claim_top = 0, g_n_park_claim_bg = 0;
int g_park_max_running_bg = 0;
double g_park_max_ms = 0;
unsigned long g_n_rn_low = 0, g_n_rn_bg = 0, g_n_rn_reserve = 0, g_n_rn_claim = 0, g_n_rn_rescan = 0, g_n_rn_ok = 0,
              g_n_rn_late = 0, g_n_rn_bghold = 0, g_n_rn_threads = 0, g_n_rn_fail = 0;
double g_pw_cpu_ms = 0, g_pw_cpu_ms_busy = 0, g_busy_ms = 0, g_last_keeper_evict_ms = 0;
std::string g_last_top_pkg;
std::string g_front_pkg;  /* fg_nice_clamp: package of the latest top-app start (own copy: no quiet/top_follow side effects) */
double g_last_top_ms = 0;
double g_home_ms = 0;  /* the last start of the home screen in front; the one of user 0 behind a login is not in front */
double g_boot_done_ms = 0;  /* when Android said that it has started */
int g_top_follow_used = 0;   /* top_follow_n: other-package spawns promoted since the last top-app spawn */
int g_last_top_user = -1;    /* files_follow: Android user of the last top-app spawn */
unsigned g_files_used = 0;   /* files_follow: which of the providers were served since that spawn (bits) */
/* counters for the evidence line */
unsigned long g_n_spawn_sync = 0;  /* sync_pkgs: claims that waited in the request (also failures: deferred_fail) */
unsigned long g_n_spawn_warm = 0, g_n_spawn_deferred = 0, g_n_spawn_waited = 0, g_n_keeper_evict = 0,
              g_n_deferred_fail = 0, g_n_az_spared = 0, g_n_az_fallback = 0;

double znow_ms() {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

/* CPU masks by cluster from cpufreq: the slowest cluster, the rest, all (same scan as launch_fast). */
struct zcpus { cpu_set_t little, fast, all; bool ok; };
zcpus z_cpu_masks() {
    zcpus m;
    CPU_ZERO(&m.little);
    CPU_ZERO(&m.fast);
    CPU_ZERO(&m.all);
    m.ok = false;
    unsigned long masks[16] = {0}, maxf[16] = {0}, lo = static_cast<unsigned long>(-1);
    int n = 0;
    for (int pol = 0; pol < 64 && n < 16; pol++) {
        char path[128], b[128];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/cpuinfo_max_freq", pol);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        ssize_t r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r <= 0) continue;
        b[r] = 0;
        maxf[n] = strtoul(b, nullptr, 10);
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpufreq/policy%d/related_cpus", pol);
        fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r <= 0) continue;
        b[r] = 0;
        for (char *q = b; *q;) {
            char *e;
            long c = strtol(q, &e, 10);
            if (e == q) { q++; continue; }
            if (c >= 0 && c < 64) masks[n] |= 1UL << c;
            q = e;
        }
        n++;
    }
    for (int i = 0; i < n; i++) if (maxf[i] < lo) lo = maxf[i];
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < 64; c++) {
            if (!(masks[i] >> c & 1)) continue;
            CPU_SET(c, &m.all);
            if (maxf[i] == lo) CPU_SET(c, &m.little); else CPU_SET(c, &m.fast);
        }
    }
    m.ok = n > 1 && CPU_COUNT(&m.fast) > 0;
    return m;
}

/* Undo the prewarm placement of a slot (ro.rh.zb.prewarm_low, set by the slot's guest thread in slot_jni.cpp):
 * threads still at prewarm_nice go back to nice 0, every thread gets the fast cores (top-app) or all CPUs. Threads
 * the guest gave their own nice keep it. Returns the number of threads that were still at prewarm_nice (proof that
 * the slot-side placement happened); every thread gets the affinity either way. */
int z_restore_slot(int pid, bool top) {
    if (!g_cfg.prewarm_low || pid <= 0) return 0;
    static zcpus cpus = z_cpu_masks();
    char dpath[64];
    snprintf(dpath, sizeof dpath, "/proc/%d/task", pid);
    DIR *d = opendir(dpath);
    if (!d) return 0;
    int moved = 0;
    while (struct dirent *e = readdir(d)) {
        int tid = atoi(e->d_name);
        if (tid <= 0) continue;
        errno = 0;
        int nice = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
        if (errno == 0 && nice == g_cfg.prewarm_nice) {
            (void)setpriority(PRIO_PROCESS, static_cast<id_t>(tid), 0);
            moved++;
        }
        if (cpus.ok) (void)sched_setaffinity(tid, sizeof(cpu_set_t), top ? &cpus.fast : &cpus.all);
    }
    closedir(d);
    return moved;
}

/* The cpu cgroup line of pid's /proc/<pid>/cgroup ("-" if none): nice only orders threads inside one cpu cgroup, so
 * a refill slot in another group than the foreground app's would not yield to it. Logged for refill prewarms. */
void z_cpu_cgroup(int pid, char *out, size_t n) {
    snprintf(out, n, "-");
    char path[64], b[1024];
    snprintf(path, sizeof path, "/proc/%d/cgroup", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return;
    b[r] = 0;
    char *save = nullptr;
    for (char *ln = strtok_r(b, "\n", &save); ln; ln = strtok_r(nullptr, "\n", &save)) {
        char *c1 = strchr(ln, ':');
        char *c2 = c1 ? strchr(c1 + 1, ':') : nullptr;
        if (!c2) continue;
        *c2 = 0;
        bool cpu = false;  /* v1: a controller list with "cpu" in it; v2 ("0::") only as the fallback */
        for (const char *t = c1 + 1; *t;) {
            size_t len = strcspn(t, ",");
            if (len == 3 && !strncmp(t, "cpu", 3)) cpu = true;
            t += len + (t[len] == ',');
        }
        if (cpu || (c1[1] == 0 && out[0] == '-')) snprintf(out, n, "%s:%s", c1 + 1, c2 + 1);
        if (cpu) return;
    }
}

constexpr double kRefillLateMs = 4000;  /* PONG wait after which a refill prewarm is boosted (the deadline is ~10 s) */
/* ro.rh.zb.refill_nice boost: threads of slot pid still at nice n go back to 0. Affinity is not touched (launch_fast
 * and the guest's own placement stay); threads the guest gave another nice keep it. Called without g_zmu. *pass
 * counts the passes that moved a thread. Returns the threads moved. */
int z_refill_boost(int pid, int n, unsigned long *pass, const char *why, int idx) {
    if (n <= 0 || pid <= 0) return 0;
    char dpath[64];
    snprintf(dpath, sizeof dpath, "/proc/%d/task", pid);
    DIR *d = opendir(dpath);
    if (!d) return 0;
    int moved = 0, failed = 0, err = 0;
    while (struct dirent *e = readdir(d)) {
        int tid = atoi(e->d_name);
        if (tid <= 0) continue;
        errno = 0;
        int nv = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
        if (errno != 0 || nv != n) continue;
        if (setpriority(PRIO_PROCESS, static_cast<id_t>(tid), 0) == 0) {
            moved++;
        } else {
            failed++;
            err = errno;
        }
    }
    closedir(d);
    if (moved || failed) {
        pthread_mutex_lock(&g_zmu);
        if (moved && pass) (*pass)++;
        g_n_rn_threads += static_cast<unsigned long>(moved);
        g_n_rn_fail += static_cast<unsigned long>(failed);
        pthread_mutex_unlock(&g_zmu);
        ZLOGI("refill_nice: %s slot%02d pid=%d %d threads nice %d -> 0%s%s", why, idx, pid, moved, n,
              failed ? ", setpriority failed: " : "", failed ? strerror(err) : "");
    }
    return moved;
}

/* ro.rh.zb.slot_nice0: the nice a slot is born at. Nothing else in a booting slot uses 1, so it marks the threads that are to
 * move at the claim; threads the runtime gave a priority of their own keep it. */
constexpr int kSlotNiceMark = 1;
constexpr int kSlotNiceTop = -10;

/* ro.rh.zb.slot_nice0, without g_zmu: the marked threads of slot pid go to the claimer's nice. */
void z_slot_nice(int pid, bool exempt, const char *nice_name) {
    if (!g_cfg.slot_nice0 || pid <= 0) return;
    char dpath[64];
    snprintf(dpath, sizeof dpath, "/proc/%d/task", pid);
    DIR *d = opendir(dpath);
    if (!d) return;
    int moved = 0, err = 0;
    while (struct dirent *e = readdir(d)) {
        int tid = atoi(e->d_name);
        if (tid <= 0) continue;
        errno = 0;
        if (getpriority(PRIO_PROCESS, static_cast<id_t>(tid)) != kSlotNiceMark || errno != 0) continue;
        if (setpriority(PRIO_PROCESS, static_cast<id_t>(tid), exempt ? kSlotNiceTop : 0) == 0) moved++;
        else err = errno;
    }
    closedir(d);
    if (moved || err) ZLOGI("slot_nice0: %s pid=%d %d threads to nice %d%s%s", nice_name, pid, moved,
                            exempt ? kSlotNiceTop : 0, err ? ", failed: " : "", err ? strerror(err) : "");
}

/* ro.rh.zb.bg_park helpers, all under g_zmu. Running = warming slots with a pid that are not parked. */
int z_running_warms_locked(int except, bool bg_only = false) {
    int n = 0;
    for (int i = 0; i < kNumSlots; i++) {
        if (i == except) continue;
        if (bg_only && (!g_slots[i].parkable || (g_slots[i].claim && g_slots[i].claim_top))) continue;
        if (g_slots[i].state == ZWARMING && g_slots[i].pid > 0 && !g_slots[i].parked) n++;
    }
    return n;
}
/* bg_park attach budget. The guest AMS gives a started process 120 s from the pid reply to attach (PROC_START_TIMEOUT,
 * 10 s x ro.hw_timeout_multiplier=12 in override.prop); this budget keeps to the plain 10 s, which is only stricter. A
 * slot is parked at its pid publish, before any of its warm ran: a claimed parked slot attaches at its resume plus
 * a whole warm. So the deadline resume comes at claim + min(bg_park_max_ms, kParkAttachBudgetMs - warm_est), where
 * warm_est is the longest running time (pid publish -> PONG, parked time excluded) of the last kWarmRing full
 * (post-boot) prewarms, kWarmEstDefaultMs until there is one. 2 s of the 10 are left for the handoff, the attach and
 * a warm slower than the recent ones. */
constexpr double kParkAttachBudgetMs = 8000;
constexpr double kWarmEstDefaultMs = 6000;
constexpr int kWarmRing = 8;
double g_warm_ring[kWarmRing] = {};
int g_warm_ring_n = 0, g_warm_ring_i = 0;
void z_warm_note_locked(double run_ms) {
    g_warm_ring[g_warm_ring_i] = run_ms;
    g_warm_ring_i = (g_warm_ring_i + 1) % kWarmRing;
    if (g_warm_ring_n < kWarmRing) g_warm_ring_n++;
}
double z_warm_est_locked() {
    if (g_warm_ring_n == 0) return kWarmEstDefaultMs;
    double m = 0;
    for (int i = 0; i < g_warm_ring_n; i++) {
        if (g_warm_ring[i] > m) m = g_warm_ring[i];
    }
    return m;
}
double z_park_deadline_ms_locked() {
    double d = kParkAttachBudgetMs - z_warm_est_locked();
    if (d > g_cfg.bg_park_max_ms) d = g_cfg.bg_park_max_ms;
    return d < 0 ? 0 : d;
}
void z_unpark_locked(int idx, unsigned long *why) {
    if (!g_slots[idx].parked) return;
    if (g_slots[idx].pid > 0) (void)kill(g_slots[idx].pid, SIGCONT);
    double held = znow_ms() - g_slots[idx].t_parked;
    if (held > g_park_max_ms) g_park_max_ms = held;
    g_slots[idx].parked_ms += held;
    g_slots[idx].parked = false;
    if (why) (*why)++;
}
/* Deadline (claimed + z_park_deadline_ms_locked: bg_park_max_ms, shorter when warms are long) over the cap, then FIFO
 * while under the cap: claimed slots first (by claim time), then unclaimed ones (by park time). */
void z_park_resume_locked() {
    if (!g_cfg.bg_park) return;
    double now = znow_ms();
    bool changed = false;
    const double deadline_ms = z_park_deadline_ms_locked();
    for (int i = 0; i < kNumSlots; i++) {
        if (g_slots[i].parked && g_slots[i].claim && now - g_slots[i].t_used >= deadline_ms) {
            z_unpark_locked(i, &g_n_res_deadline);
            changed = true;
        }
    }
    int running = z_running_warms_locked(-1);
    while (running < g_cfg.bg_park_conc) {
        int best = -1;
        for (int i = 0; i < kNumSlots; i++) {
            if (!g_slots[i].parked) continue;
            if (best < 0) { best = i; continue; }
            bool ci = g_slots[i].claim != 0, cb = g_slots[best].claim != 0;
            if (ci != cb) { if (ci) best = i; continue; }
            double ti = ci ? g_slots[i].t_used : g_slots[i].t_parked;
            double tb = cb ? g_slots[best].t_used : g_slots[best].t_parked;
            if (ti < tb) best = i;
        }
        if (best < 0) break;
        z_unpark_locked(best, &g_n_res_fifo);
        running++;
        changed = true;
    }
    int running_bg = z_running_warms_locked(-1, true);  /* evidence: background warms (top-claimed excluded) */
    if (g_boot_completed && running_bg > g_park_max_running_bg) g_park_max_running_bg = running_bg;
    /* only on a change: acquire_slot counts its wake-ups (120 rounds), and the PONG loops call this often */
    if (changed) pthread_cond_broadcast(&g_zcond);
}

/* The presenter's activity page (rhpresent.cpp activityMap: <files>/rh-activity): last host input sent to the guest,
 * last guest frame commit, frame count. Read under g_zmu. */
struct zactivity {
    uint32_t magic, version;
    int64_t last_input_ns, last_frame_ns;
    uint64_t frames;
};
const zactivity *g_act = nullptr;
double g_act_try_ms = 0, g_busy_since_ms = 0, g_fps_t0 = 0;
uint64_t g_fps_f0 = 0;
double g_fps = 0;
bool g_busy = false;
bool g_busy_start = false, g_busy_finger = false, g_busy_draws = false;  /* why, by the last look */

/* files_follow (pure; test: test_zb_files.cpp): how long the refill waits after an app start. Files' providers have just taken
 * the reserve and Files has its picture after about 2 s: the next app shall find slots again, so not the full 6 s. */
int files_quiet_ms(int quiet_after_top_ms, unsigned files_used) {
    return files_used && quiet_after_top_ms > 2500 ? 2500 : quiet_after_top_ms;
}

bool z_busy_locked(double now) {
    if (!g_cfg.quiet) return false;
    if (!g_act && now - g_act_try_ms > 2000) {
        g_act_try_ms = now;
        std::string path(g_zrootfs);
        size_t sl = path.rfind('/');
        if (sl != std::string::npos) {
            path = path.substr(0, sl) + "/rh-activity";
            int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                void *p = mmap(nullptr, 4096, PROT_READ, MAP_SHARED, fd, 0);
                close(fd);
                if (p != MAP_FAILED) g_act = static_cast<const zactivity *>(p);
            }
        }
    }
    bool busy = g_last_top_ms > 0 && now - g_last_top_ms < files_quiet_ms(g_cfg.quiet_after_top_ms, g_files_used);
    g_busy_start = busy;
    g_busy_finger = g_busy_draws = false;
    if (g_act && __atomic_load_n(&g_act->magic, __ATOMIC_ACQUIRE) == 0x43414852u) {
        double in_ms = __atomic_load_n(&g_act->last_input_ns, __ATOMIC_RELAXED) / 1e6;
        double fr_ms = __atomic_load_n(&g_act->last_frame_ns, __ATOMIC_RELAXED) / 1e6;
        uint64_t frames = __atomic_load_n(&g_act->frames, __ATOMIC_RELAXED);
        if (g_fps_t0 == 0 || frames < g_fps_f0) {
            g_fps_t0 = now;
            g_fps_f0 = frames;
        } else if (now - g_fps_t0 >= 250) {
            g_fps = (frames - g_fps_f0) * 1000.0 / (now - g_fps_t0);
            g_fps_t0 = now;
            g_fps_f0 = frames;
        }
        if (az_touched_lately(now, in_ms, g_cfg.quiet_ms)) busy = g_busy_finger = true;
        if (g_fps >= g_cfg.busy_fps && now - fr_ms < 300) busy = g_busy_draws = true;
    }
    if (busy != g_busy) {
        if (busy) g_busy_since_ms = now;
        else g_busy_ms += now - g_busy_since_ms;
        g_busy = busy;
    }
    return busy;
}

/* CPU time of a whole process (all threads) in ms, from /proc/<pid>/stat utime + stime. */
double z_proc_cpu_ms(int pid) {
    char path[64], b[1024];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return 0;
    b[r] = 0;
    const char *q = strrchr(b, ')');
    if (!q) return 0;
    unsigned long ut = 0, stt = 0;
    /* after ")": state(3) ppid pgrp session tty tpgid flags minflt cminflt majflt cmajflt utime(14) stime(15) */
    if (sscanf(q + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &ut, &stt) != 2) return 0;
    long hz = sysconf(_SC_CLK_TCK);
    return hz > 0 ? (ut + stt) * 1000.0 / hz : 0;
}

uid_t peer_uid(int fd) {
    struct ucred cred = {};
    socklen_t cl = sizeof cred;
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 ? static_cast<uid_t>(-1) : cred.uid;
}

int z_connect_abs(const char *name) {
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    size_t l = strlen(name);
    if (l + 1 >= sizeof a.sun_path) return -1;
    memcpy(a.sun_path + 1, name, l);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, reinterpret_cast<struct sockaddr *>(&a),
                static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + l)) == 0) {
        return fd;
    }
    close(fd);
    return -1;
}

int z_read_exact(int fd, void *buf, size_t n);
int z_write_exact(int fd, const void *buf, size_t n);
// Identity of a host PID from the userspace binder broker (RHB_PIDCON): status 0, virtual uid and guest context.
struct z_ident { int32_t status, vuid; char ctx[96]; };
int z_broker_ident(int pid, struct z_ident *out) {
    memset(out, 0, sizeof *out); out->status = -1;
    if (!g_zbf[0]) return -1;
    char nm[192];
    snprintf(nm, sizeof nm, "%s-binder", g_zbf);
    int fd = z_connect_abs(nm);
    if (fd < 0) return -1;
    struct { uint32_t type, len; int32_t pid; } req = {107 /* RHB_PIDCON */, 4, pid};
    struct { uint32_t type, len; struct z_ident id; } rep = {};
    int ok = z_write_exact(fd, &req, sizeof req) == 0 &&
             z_read_exact(fd, &rep, 8) == 0 && rep.len == sizeof rep.id &&
             z_read_exact(fd, &rep.id, sizeof rep.id) == 0;
    close(fd);
    if (!ok) return -1;
    *out = rep.id;
    return 0;
}
// Caller allowlist for zygote requests: only system_server (uid 1000, u:r:system_server:s0) may start programs or
// send control commands. Host uid is shared by every guest process, so the broker's PID-bound identity decides.
bool zygote_peer_allowed(int fd) {
    struct ucred cred = {};
    socklen_t cl = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &cl) != 0 || cred.pid <= 0) return false;
    if (cred.pid == getpid()) return true;   // the pool simulation drives the broker in one process
    struct z_ident id;
    if (z_broker_ident(cred.pid, &id) != 0 || id.status != 0) return false;
    return id.vuid == 1000 && !strcmp(id.ctx, "u:r:system_server:s0");
}

int z_read_exact(int fd, void *buf, size_t n) {
    uint8_t *p = static_cast<uint8_t *>(buf);
    while (n > 0) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= static_cast<size_t>(r);
    }
    return 0;
}

int z_write_exact(int fd, const void *buf, size_t n) {
    const uint8_t *p = static_cast<const uint8_t *>(buf);
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w;
        n -= static_cast<size_t>(w);
    }
    return 0;
}

bool z_read_line(int fd, std::string *out) {
    out->clear();
    char ch;
    while (out->size() < 4096) {
        ssize_t r = read(fd, &ch, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return !out->empty();
        if (ch == '\n') return true;
        if (ch != '\r') out->push_back(ch);
    }
    return true;
}

int z_send_req(int sk, const struct r12_slot_req *req, const void *pl, const int *fds, int nfds) {
    struct iovec io[2] = {
        {const_cast<struct r12_slot_req *>(req), sizeof *req},
        {const_cast<void *>(pl), req->payload_bytes},
    };
    char cb[CMSG_SPACE(sizeof(int) * R12_MAX_FDS)] = {};
    struct msghdr m = {};
    m.msg_iov = io;
    m.msg_iovlen = req->payload_bytes ? 2 : 1;
    if (nfds > 0) {
        m.msg_control = cb;
        m.msg_controllen = CMSG_SPACE(sizeof(int) * nfds);
        struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int) * nfds);
        memcpy(CMSG_DATA(cm), fds, sizeof(int) * static_cast<size_t>(nfds));
    }
    ssize_t want = static_cast<ssize_t>(sizeof *req + req->payload_bytes);
    ssize_t w;
    do { w = sendmsg(sk, &m, MSG_NOSIGNAL); } while (w < 0 && errno == EINTR);
    return w == want ? 0 : -1;
}

bool z_mgr_cmd2(const char *cmd, const char *arg1, const char *arg2) {
    char mname[192];
    snprintf(mname, sizeof mname, "%s.slotmgr", g_pkg_name);
    int mgr = z_connect_abs(mname);
    if (mgr < 0) return false;
    char line[128];
    int n = arg2
        ? snprintf(line, sizeof line, "%s %s %s\n", cmd, arg1, arg2)
        : snprintf(line, sizeof line, "%s %s\n", cmd, arg1);
    (void)z_write_exact(mgr, line, static_cast<size_t>(n));
    char rep[32] = {};
    (void)read(mgr, rep, sizeof rep - 1);
    close(mgr);
    return strncmp(rep, "OK", 2) == 0;
}

bool z_mgr_cmd(const char *cmd, const char *slot_name) {
    return z_mgr_cmd2(cmd, slot_name, nullptr);
}

bool z_stuck_locked(int i, double now);

/* Only for the log, no decision reads it: the programs the pool ended lately, so that a value Android sends for one of
 * them after it was picked is seen (its place is ZEVICTING or gone by then, and the value is dropped). g_zmu held. */
struct zpicked { int pid; int adj; double t; unsigned late; int last; double last_ms; int low; double low_ms; };
zpicked g_picked[32];
unsigned g_picked_next;
void z_note_picked_locked(int idx) {
    g_picked[g_picked_next++ % 32] = zpicked{g_slots[idx].pid, g_slots[idx].oom_adj, znow_ms(), 0, 0, -1, 0, -1};
}

/* end line */
/* The log's proof for every program the pool or the keeper ends: what was known BEFORE the end. No decision reads any of
 * it. proof=confirmed: the pool waited at least confirm_ms, the value was 900 or more all that time, nothing of Android's
 * lay unread, and Android did send values for other programs meanwhile (none at all says nothing: "silent"). The "gone:"
 * line that follows says what still came for the program after the decision, and how it went: "unbind" = it was gone when
 * its service was let go, "asked" = it left when asked to, "killed" = by us, "there" = still there. All under g_zmu. */
constexpr unsigned kValsKept = 1024;
struct zval { double t; int pid; };
zval g_vals[kValsKept];
uint64_t g_words;  /* values Android sent, any program */
void z_value_in_locked(int pid) {
    g_vals[g_words++ % kValsKept] = zval{znow_ms(), pid};
}
/* k: the program's entry in g_picked. asked: questions of this start (-1: the keeper, which asks once if the switch is on). noq: why none was asked. */
void z_end_line_locked(int v, const char *by, bool questioned, int asked, const char *noq) {
    const zslot &z = g_slots[v];
    const double now = znow_ms();
    const bool on = g_cfg.confirm_ms > 0, q = on && questioned;
    const int m_adj = q ? z.m_adj : z.oom_adj;
    const bool m_known = q ? z.m_known : z.adj_known;
    const int low = q ? std::min(z.m_low, z.oom_adj) : z.oom_adj;
    const double watched = q ? now - z.t_mark : 0;
    const uint64_t words = q ? g_words - z.m_words : 0;
    const uint32_t mine = q ? z.adj_n - z.m_adj_n : 0;
    const double last = words ? now - g_vals[(g_words - 1) % kValsKept].t : -1;
    int w150 = 0, w150_this = 0;
    unsigned seen = 0;
    for (; seen < kValsKept && seen < g_words; seen++) {
        const zval &x = g_vals[(g_words - 1 - seen) % kValsKept];
        if (now - x.t > 150) break;
        w150++;
        w150_this += x.pid == z.pid;
    }
    const int pending = lmkd_pending();
    char a[16] = "?", b[16] = "?", c[16] = "?", why[32];
    if (m_known) snprintf(a, sizeof a, "%d", m_adj);
    if (m_known && z.adj_known) snprintf(b, sizeof b, "%d", low);
    if (z.adj_known) snprintf(c, sizeof c, "%d", z.oom_adj);
    if (!on) snprintf(why, sizeof why, "off");
    else if (!q) snprintf(why, sizeof why, "no-question:%s", noq);
    else snprintf(why, sizeof why, "%s", !m_known || !z.adj_known || low < kCachedAppMinAdj ? "low"
                                         : watched < g_cfg.confirm_ms ? "short" : pending ? "pending"
                                         : words == mine ? "silent" : "confirmed");
    ZLOGI("end: by=%s slot=%02d pid=%d asked=%d adj_mark=%s adj_low=%s adj_end=%s watched_ms=%.0f words=%llu words_this=%u "
          "last_word_ms=%.0f pending=%d w150=%d%s w150_this=%d confirm_ms=%d proof=%s adj_age_ms=%.0f nice=%s",
          by, v, z.pid, asked < 0 ? static_cast<int>(on) : asked, a, b, c, watched, static_cast<unsigned long long>(words), mine, last, pending, w150,
          seen == kValsKept ? "+" : "", w150_this, g_cfg.confirm_ms, why, z.adj_known ? now - z.t_adj : -1.0, z.nice);
}
const char *g_how = "?";  /* how the last end went, set by z_evict_slot before it gives g_zmu back to its caller */
/* After z_evict_slot, before g_zmu is let go again: the place is empty by then, so the caller hands in what it was.
 * late_this: values that came for it behind the pick. None of them is kept, because its place is being ended. late: the
 * last one @ its ms behind the pick, late_low: the lowest one, so that a raise is seen when a later value is high again; "none"
 * when none came. */
void z_gone_line_locked(int v, int pid, unsigned k, double t) {
    const zpicked &p = g_picked[k % 32];
    const bool mine = p.pid == pid;
    char last[32] = "?", low[32] = "?";
    if (mine && !p.late) {
        snprintf(last, sizeof last, "none");
        snprintf(low, sizeof low, "none");
    } else if (mine) {
        snprintf(last, sizeof last, "%d@%.0f", p.last, p.last_ms);
        snprintf(low, sizeof low, "%d@%.0f", p.low, p.low_ms);
    }
    ZLOGI("gone: slot=%02d pid=%d gone_ms=%.0f late_this=%d late=%s late_low=%s how=%s", v, pid, znow_ms() - t,
          mine ? static_cast<int>(p.late) : -1, last, low, g_how);
    g_how = "?";
}
/* end line ends */

void z_evict_slot(int idx) {
    g_how = "?";
    if (g_slots[idx].state == ZFREE || g_slots[idx].state == ZEVICTING) return;
    z_unpark_locked(idx, &g_n_res_evict);  /* a stopped process can not unbind or exit */
    int old_pid = g_slots[idx].pid;
    const char *how = old_pid > 0 ? "unbind" : "?";  /* for the "gone:" line only */
    g_slots[idx].state = ZEVICTING;
    g_slots[idx].t_end = znow_ms();
    pthread_mutex_unlock(&g_zmu);

    char sname[32];
    snprintf(sname, sizeof sname, "slot%02d", idx);
    /* Unbind BEFORE killing/exiting so host AMS finishes onUnbind+onDestroy cleanly. */
    z_mgr_cmd("UNBIND", sname);
    for (int i = 0; i < 34 && old_pid > 0; i++) {
        if (kill(old_pid, 0) != 0 && errno == ESRCH) {
            old_pid = 0;
            break;
        }
        usleep(15000);
    }
    if (old_pid > 0 && kill(old_pid, 0) == 0) {
        how = "asked";
        char abs[192];
        snprintf(abs, sizeof abs, "%s.slot.%s", g_pkg_name, sname);
        int sk = z_connect_abs(abs);
        if (sk >= 0) {
            struct r12_slot_req req = {};
            req.magic = R12_SLOT_MAGIC;
            req.op = R12_OP_EXIT_SLOT;
            (void)z_send_req(sk, &req, nullptr, nullptr, 0);
            close(sk);
        }
        for (int i = 0; i < 12; i++) {
            if (kill(old_pid, 0) != 0 && errno == ESRCH) {
                old_pid = 0;
                break;
            }
            usleep(15000);
        }
        if (old_pid > 0 && kill(old_pid, 0) == 0) {
            (void)kill(old_pid, SIGKILL);
            how = "there";
            for (int i = 0; i < 15; i++) {
                if (kill(old_pid, 0) != 0 && errno == ESRCH) {
                    how = "killed";
                    break;
                }
                usleep(15000);
            }
        }
    }

    pthread_mutex_lock(&g_zmu);
    g_how = how;
    g_slots[idx] = zslot{};
    z_park_resume_locked();  /* capacity freed */
    pthread_cond_broadcast(&g_zcond);
}

/* ro.rh.bootimg=1: ART's boot image, unpacked and moved once for all app slots (the slot's side is
 * app/jni/rhshim_bootimg.c). Memory files, [0] = the list, then one per image. The first prewarm of a guest start gets
 * them empty; its own ART unpacks and moves the image as always and the shim writes the result into them. As soon as
 * the list is there they are sealed: nobody, also not a process of the same uid that still holds one, can change them
 * again. That happens only while no app has been let into any slot (g_bi_handoffs), so no app code ever had a writable
 * one. Slots get the descriptors with their launch request; there is no path to replace. They end with this process,
 * so every guest start gets a new set at a new address. A slot that starts before they are ready does without.
 * Needs ro.rh.slot_exit=1 (z_bi_start). Three slots in a row that got the set and did not start: no more slots get it. */
constexpr int kBiFds = 1 + 20;
constexpr int kBiMaxBad = 3;
constexpr int kBiSeals = F_SEAL_SEAL | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE;
struct z_bi {
    enum { NONE, MAKING, READY, OFF } state = NONE;
    int fd[kBiFds];
    int n = 0;      /* fds in use */
    int tries = 0;
    int bad = 0;    /* prewarms with the set that failed, since the last good one */
};
z_bi g_bi;
pthread_mutex_t g_bi_mu = PTHREAD_MUTEX_INITIALIZER;
int g_bi_handoffs;  /* slots given to an app since this broker started (z_handoff) */

/* The fds for the next launch; *maker: this slot is to fill them. 0 = none. */
int z_bi_take(int *out, bool *maker) {
    *maker = false;
    if (!g_cfg.bootimg) return 0;
    int n = 0;
    pthread_mutex_lock(&g_bi_mu);
    if (g_bi.state == z_bi::NONE) {
        g_bi.n = 0;
        while (g_bi.n < kBiFds) {
            int fd = memfd_create("rh-bootimg", MFD_CLOEXEC | MFD_ALLOW_SEALING);
            if (fd < 0) break;
            g_bi.fd[g_bi.n++] = fd;
        }
        if (g_bi.n == kBiFds) {
            g_bi.state = z_bi::MAKING;
            g_bi.tries++;
            *maker = true;
        } else {
            for (int i = 0; i < g_bi.n; i++) close(g_bi.fd[i]);
            g_bi.state = z_bi::OFF;
        }
    }
    if (*maker || g_bi.state == z_bi::READY) {
        n = g_bi.n;
        memcpy(out, g_bi.fd, sizeof(int) * static_cast<size_t>(n));
    }
    pthread_mutex_unlock(&g_bi_mu);
    return n;
}
bool z_bi_sealed(int fd) {
    int s = fcntl(fd, F_GET_SEALS);
    return s >= 0 && (s & kBiSeals) == kBiSeals;
}
/* The maker's slot: 1 = the set is sealed and in use, 0 = not written yet, -1 = given up. last: do not wait longer. */
int z_bi_seal(bool last) {
    char list[4096];
    pthread_mutex_lock(&g_bi_mu);
    ssize_t len = pread(g_bi.fd[0], list, sizeof list - 1, 0);
    if (len <= 0 && !last) {
        pthread_mutex_unlock(&g_bi_mu);
        return 0;
    }
    const char *why = "not written";
    unsigned long base = 0;
    int files = 0, at = 0;
    bool ok = len > 0;
    for (int i = 0; ok && i < g_bi.n; i++) {
        ok = fcntl(g_bi.fd[i], F_ADD_SEALS, kBiSeals) == 0 && z_bi_sealed(g_bi.fd[i]);
        if (!ok) why = "can not be sealed";
    }
    if (ok && __atomic_load_n(&g_bi_handoffs, __ATOMIC_SEQ_CST) != 0) {
        ok = false;
        why = "an app has started already";
    }
    if (ok) {  /* nothing changes any more: read the list again and compare it with the files */
        why = "bad list";
        len = pread(g_bi.fd[0], list, sizeof list - 1, 0);
        list[len > 0 ? len : 0] = 0;
        ok = sscanf(list, "rhbootimg3 %lx %d\n%n", &base, &files, &at) == 2 && at > 0 && files > 0 && files < g_bi.n;
        for (int i = 1; ok && i <= files; i++) {
            char name[80];
            unsigned long size = 0;
            int used = 0;
            struct stat st;
            ok = sscanf(list + at, "%79s %lu\n%n", name, &size, &used) == 2 && used > 0 &&
                 fstat(g_bi.fd[i], &st) == 0 && static_cast<unsigned long>(st.st_size) == size;
            at += used;
        }
    }
    int keep = ok ? files + 1 : 0;
    for (int i = keep; i < g_bi.n; i++) close(g_bi.fd[i]);
    g_bi.n = keep;
    g_bi.state = ok ? z_bi::READY : g_bi.tries < 3 && g_bi_handoffs == 0 ? z_bi::NONE : z_bi::OFF;
    if (ok) ZLOGI("bootimg: sealed, base=%#lx files=%d", base, files);
    else ZLOGI("bootimg: no shared copy (%s), try %d", why, g_bi.tries);
    pthread_mutex_unlock(&g_bi_mu);
    return ok ? 1 : -1;
}
/* How a prewarm that got the set ended. A set that no slot can start with must not take the pool down with it. The files
 * stay open when it is given up: another worker may be about to send them. */
void z_bi_used(bool good) {
    pthread_mutex_lock(&g_bi_mu);
    if (good) {
        g_bi.bad = 0;
    } else if (++g_bi.bad >= kBiMaxBad && g_bi.state == z_bi::READY) {
        g_bi.state = z_bi::OFF;
        ZLOGI("bootimg: no shared copy from here on, %d slots in a row did not start with it", g_bi.bad);
    }
    pthread_mutex_unlock(&g_bi_mu);
}
struct z_bi_job {  /* whatever way the prewarm ends: the maker's set is sealed or thrown away, a user's result counts */
    bool make = false, use = false, good = false;
    void poll() { if (make && z_bi_seal(false) != 0) make = false; }
    ~z_bi_job() {
        if (make) (void)z_bi_seal(true);
        if (use) z_bi_used(good);
    }
};
/* Is somebody listening on this abstract name? Only "refused" means no; a full queue is an answer too, so never wait. */
bool z_name_taken(const char *name) {
    struct sockaddr_un a = {};
    a.sun_family = AF_UNIX;
    size_t l = strlen(name);
    if (l + 1 >= sizeof a.sun_path) return true;
    memcpy(a.sun_path + 1, name, l);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return true;
    int r = connect(fd, reinterpret_cast<struct sockaddr *>(&a),
                    static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + l));
    int e = errno;
    close(fd);
    return r == 0 || e != ECONNREFUSED;
}
/* Processes that still have the command line of an app slot; -1 = can not be read. */
int z_bi_old_procs(const char *proc) {
    char want[160];
    int old = 0;
    size_t wl = static_cast<size_t>(snprintf(want, sizeof want, "%s:slot", g_pkg_name));
    DIR *d = opendir(proc);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
        char path[400], cmd[160] = {};
        snprintf(path, sizeof path, "%s/%s/cmdline", proc, e->d_name);
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd < 0) continue;
        if (read(fd, cmd, sizeof cmd - 1) > 0 && strncmp(cmd, want, wl) == 0) old++;
        close(fd);
    }
    if (d) closedir(d);
    return d ? old : -1;
}
/* Before the first prewarm. Programs of an earlier guest run with this uid: one that still lives could reach the files in
 * the moment before the seal, or stand in for a slot and be sent them. ro.rh.slot_exit=1 ends those before a guest starts.
 * Without it, or if anything of them is left, there is no copy in this start. A program can change its command line, but
 * not hide a name it listens on, so both are looked at. */
void z_bi_start() {
    if (!g_cfg.bootimg) return;
    int procs = 0, names = 0;
    if (g_cfg.slot_exit == 1) {
        procs = z_bi_old_procs("/proc");
        for (int i = 0; i < kNumSlots; i++) {
            char name[192];
            snprintf(name, sizeof name, "%s.slot.slot%02d", g_pkg_name, i);
            if (z_name_taken(name)) names++;
        }
        if (procs == 0 && names == 0) return;
    }
    g_bi.state = z_bi::OFF;
    if (g_cfg.slot_exit != 1) ZLOGI("bootimg: no shared copy, it needs ro.rh.slot_exit=1");
    else ZLOGI("bootimg: no shared copy, left of an earlier start: %d slot processes, %d slot names", procs, names);
}

int z_warm_slot_sync(int idx, uint32_t wgen, const std::vector<std::string> &envs_arg, bool full_prewarm,
                     bool *res_warmed_out, int pw_nice) {
    char sname[32];
    snprintf(sname, sizeof sname, "slot%02d", idx);
    if (!z_mgr_cmd("BIND", sname)) {
        ZLOGE("BIND %s failed", sname);
        return -1;
    }
    char abs[192], zsock[192];
    snprintf(abs, sizeof abs, "%s.slot.%s", g_pkg_name, sname);
    snprintf(zsock, sizeof zsock, "%s.zslot.%s", g_pkg_name, sname);
    int sk = -1;
    for (int i = 0; i < 300 && sk < 0; i++) {
        sk = z_connect_abs(abs);
        if (sk < 0) usleep(5000);
    }
    if (sk < 0) return -1;
    if (g_cfg.bootimg && peer_uid(sk) != getuid()) {  /* the name is abstract: it could be another app that listens */
        ZLOGE("%s: the listener is not ours", sname);
        close(sk);
        return -1;
    }

    std::vector<std::string> argv = {
        "/system/bin/app_process64", "-Xgc:CMC",
        "-cp", "/vendor/framework/rhapexd.jar",
        "/system/bin", "dev.iml1s.rehost.SlotLauncher", zsock
    };
    std::vector<std::string> envs = envs_arg;
    envs.push_back(std::string("LD_PRELOAD=") + g_zshim);
    envs.push_back(std::string("RH_BINDER=") + g_zbf);
    envs.push_back("RH_TAWCROOT=1");
    envs.push_back("RH_ART_GC=CMC");
    envs.push_back("RH_VUID=0");
    envs.push_back("RH_VGID=0");
    envs.push_back("RH_VCTX=u:r:zygote:s0");
    envs.push_back(std::string("RH_SVC=") + sname);
    envs.push_back(full_prewarm ? "RH_PREWARM_FULL=1" : "RH_PREWARM_FULL=0");
    if (!g_cfg.slot_fonts) envs.push_back("RH_PREWARM_FONTS=0");
    int born = pw_nice > 0 ? pw_nice : g_cfg.slot_nice0 ? kSlotNiceMark : 0;
    if (born > 0) envs.push_back("RH_REFILL_NICE=" + std::to_string(born));  /* slot_jni.cpp refill_nice() */

    int fds[3 + kBiFds];
    z_bi_job bi;
    int nbi = z_bi_take(fds + 3, &bi.make);
    bi.use = nbi > 0 && !bi.make;
    if (nbi > 0) envs.push_back(bi.make ? "RH_BI=make" : "RH_BI=use");
    fds[0] = open("/dev/null", O_RDONLY);
    char logp[640];
    snprintf(logp, sizeof logp, "%s/data/rh/log/zslot-%02d.log", g_zrootfs, idx);
    int lf = open(logp, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (lf < 0) lf = open("/dev/null", O_WRONLY);
    fds[1] = lf;
    fds[2] = lf;

    std::vector<uint8_t> pb;
    auto push_s = [&](const std::string &s) {
        pb.insert(pb.end(), s.begin(), s.end());
        pb.push_back(0);
    };
    push_s("");
    push_s("");
    push_s(argv[0]);
    push_s(g_zbf);
    push_s("u:r:zygote:s0");
    for (const auto &a : argv) push_s(a);
    for (const auto &e : envs) push_s(e);
    for (int i = 0; i < nbi; i++) push_s("RH_BI" + std::to_string(i));  /* the names of the extra fds */

    struct r12_slot_req req = {};
    req.magic = R12_SLOT_MAGIC;
    req.op = R12_OP_LAUNCH;
    req.flags = R12_F_ALL_CAPS | R12_F_CGROUP | R12_F_OWNERS;
    req.argc = static_cast<uint32_t>(argv.size());
    req.envc = static_cast<uint32_t>(envs.size());
    req.ngroups = 1;
    req.n_extra_fds = static_cast<uint32_t>(nbi);
    req.payload_bytes = static_cast<uint32_t>(pb.size());

    int sres = z_send_req(sk, &req, pb.data(), fds, 3 + nbi);
    close(fds[0]);
    close(lf);
    struct r12_slot_rep rep = {-EIO, -1, 0};
    if (sres == 0 && z_read_exact(sk, &rep, sizeof rep) == 0 && rep.msg_bytes > 0 && rep.msg_bytes < 4096) {
        std::vector<char> dummy(rep.msg_bytes);
        (void)z_read_exact(sk, dummy.data(), rep.msg_bytes);
    }
    close(sk);
    if (rep.status != 0 || rep.pid <= 0) {
        ZLOGE("launch SlotLauncher in %s failed status=%d", sname, rep.status);
        return -1;
    }
    char pid_str[24];
    snprintf(pid_str, sizeof pid_str, "%d", rep.pid);
    (void)z_mgr_cmd2("REGPID", sname, pid_str);
    /* Publish the pid while the guest runtime is still starting: a deferred spawn can be answered with it now. */
    pthread_mutex_lock(&g_zmu);
    if (g_slots[idx].state == ZWARMING && g_slots[idx].wgen == wgen) {
        g_slots[idx].pid = rep.pid;
        g_slots[idx].t_pid = znow_ms();
        g_slots[idx].parked_ms = 0;
        /* bg_park: the pid is out (a spawn can claim it now); the warm waits while the background cap is full */
        g_slots[idx].parkable = g_cfg.bg_park && z_park_open_locked() && g_claim_waiters_top == 0 && !z_em_is(idx);
        if (g_slots[idx].parkable && z_running_warms_locked(idx) >= g_cfg.bg_park_conc &&
            kill(rep.pid, SIGSTOP) == 0) {
            g_slots[idx].parked = true;
            g_slots[idx].t_parked = znow_ms();
            g_n_park++;
            int running_bg = z_running_warms_locked(-1, true);
            if (running_bg > g_park_max_running_bg) g_park_max_running_bg = running_bg;
        }
        pthread_cond_broadcast(&g_zcond);
    }
    pthread_mutex_unlock(&g_zmu);

    /* Wait until SlotLauncher responds PING->PONG on zsock */
    double t_ping0 = znow_ms();
    double t_held0 = 0;  /* bg_park: start of the park in progress (0: running); parked time moves t_ping0 on */
    for (int i = 0; i < 2000; i++) {
        bi.poll();
        if (g_cfg.bg_park) {
            pthread_mutex_lock(&g_zmu);
            bool mine = g_slots[idx].state == ZWARMING && g_slots[idx].wgen == wgen;
            bool parked = mine && g_slots[idx].parked;
            if ((i % 20) == 0 || parked) z_park_resume_locked();
            parked = mine && g_slots[idx].parked;
            pthread_mutex_unlock(&g_zmu);
            if (parked) {  /* held: neither the PONG deadline nor the refill_nice late boost runs */
                if (t_held0 == 0) t_held0 = znow_ms();
                if (kill(rep.pid, 0) != 0 && errno == ESRCH) {
                    ZLOGE("slot%02d pid=%d died while parked", idx, rep.pid);
                    return -1;
                }
                i--;
                usleep(20000);
                continue;
            }
            if (t_held0 > 0) {
                t_ping0 += znow_ms() - t_held0;
                t_held0 = 0;
            }
        }
        if (pw_nice > 0 && znow_ms() - t_ping0 >= kRefillLateMs) {  /* still warming: full speed, keep the deadline */
            (void)z_refill_boost(rep.pid, pw_nice, &g_n_rn_late, "late", idx);
            pw_nice = 0;
        }
        if (kill(rep.pid, 0) != 0 && errno == ESRCH) {
            ZLOGE("slot%02d pid=%d died while warming", idx, rep.pid);
            return -1;
        }
        int zk = z_connect_abs(zsock);
        if (zk >= 0) {
            (void)z_write_exact(zk, "PING\n", 5);
            std::string pong;
            bool ok = z_read_line(zk, &pong) && pong.rfind("PONG", 0) == 0;
            close(zk);
            if (ok) {
                if (res_warmed_out) *res_warmed_out = (pong == "PONG 1");
                bi.good = true;
                return rep.pid;
            }
        }
        usleep(5000);
    }
    ZLOGE("timeout waiting PONG from %s pid=%d", zsock, rep.pid);
    return -1;
}

bool z_warm_slot_res(int idx) {
    char zsock[192];
    snprintf(zsock, sizeof zsock, "%s.zslot.slot%02d", g_pkg_name, idx);
    int zk = z_connect_abs(zsock);
    if (zk < 0) return false;
    bool ok = false;
    if (z_write_exact(zk, "WARMRES\n", 8) == 0) {
        std::string rep;
        ok = z_read_line(zk, &rep) && rep == "OK";
    }
    close(zk);
    return ok;
}

void *classpath_loader_main(void *) {
    char cp_path[640];
    snprintf(cp_path, sizeof cp_path, "%s/data/system/environ/classpath", g_zrootfs);
    bool classpath_loaded = false;
    while (!classpath_loaded) {
        FILE *cf = fopen(cp_path, "r");
        if (cf) {
            std::vector<std::string> extra;
            char line[16384];
            bool has_bcp = false;
            while (fgets(line, sizeof line, cf)) {
                size_t len = strlen(line);
                while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
                char *sp1 = strchr(line, ' ');
                if (!sp1) continue;
                *sp1 = 0;
                if (strcmp(line, "export") != 0) continue;
                char *key = sp1 + 1;
                while (*key == ' ') key++;
                char *sp2 = strchr(key, ' ');
                if (!sp2) continue;
                *sp2 = 0;
                char *val = sp2 + 1;
                while (*val == ' ') val++;
                if (*key && *val) {
                    if (strcmp(key, "BOOTCLASSPATH") == 0) has_bcp = true;
                    extra.push_back(std::string(key) + "=" + val);
                }
            }
            fclose(cf);
            if (has_bcp && !extra.empty()) {
                pthread_mutex_lock(&g_zmu);
                for (const auto &kv : extra) g_zenvs.push_back(kv);
                size_t total = g_zenvs.size();
                g_classpath_loaded = 1;
                pthread_cond_broadcast(&g_zcond);
                pthread_mutex_unlock(&g_zmu);
                ZLOGI("loaded classpath exports from %s (envs=%zu)", cp_path, total);
                classpath_loaded = true;
                break;
            }
        }
        usleep(100000);
    }
    return nullptr;
}

/* follow_earmark (g_zmu held): drop an earmark whose window ended or whose slot is no longer warm/warming and
 * unclaimed; true while one is set or pending. */
bool z_em_live_locked(double now) {
    if (!g_cfg.follow_earmark || (g_em_slot < 0 && !g_em_pending)) return false;
    if (now > g_em_until) {
        if (g_em_slot >= 0) ZLOGI("follow_earmark: slot%02d for %s:* unused, released", g_em_slot, g_em_pkg.c_str());
        else ZLOGI("follow_earmark: pending earmark for %s:* expired", g_em_pkg.c_str());
        g_em_slot = -1;
        g_em_pending = false;
        g_n_em_expired++;
        pthread_cond_broadcast(&g_zcond);
        return false;
    }
    if (g_em_slot >= 0 && (g_slots[g_em_slot].claim ||
                           (g_slots[g_em_slot].state != ZWARM && g_slots[g_em_slot].state != ZWARMING))) {
        g_em_slot = -1;  /* taken (by its child, or by a top start) or gone */
        return g_em_pending;
    }
    return true;
}
bool z_em_is(int i) { return g_cfg.follow_earmark && i >= 0 && i == g_em_slot; }
bool z_em_child(const char *nice) {
    size_t n = g_em_pkg.size();
    return n > 0 && strncmp(nice, g_em_pkg.c_str(), n) == 0 && nice[n] == ':';
}
/* The most advanced unclaimed slot: warm with resources warmed, warm, else the warming one that started first - a
 * running one before a bg_park-parked one (a parked prewarm made no progress while it was stopped). */
int z_em_pick_locked() {
    int best = -1, rank = 9;
    for (int i = 0; i < kNumSlots; i++) {
        if (g_slots[i].claim || g_slots[i].pid <= 0) continue;
        int r = g_slots[i].state == ZWARM ? (g_slots[i].res_warmed ? 0 : 1)
              : g_slots[i].state == ZWARMING ? (g_slots[i].parked ? 3 : 2) : 9;
        if (r == 9) continue;
        if (r < rank || (r == rank && r >= 2 && g_slots[i].t_warm0 < g_slots[best].t_warm0)) { best = i; rank = r; }
    }
    return best;
}
/* Set the earmark for pkg's children after its top-app start took its own slot. Returns the slot to boost out of
 * refill_nice (warming at a nice), else -1. */
int z_em_set_locked(const std::string &pkg, double now) {
    if (g_em_slot >= 0 || g_em_pending)
        ZLOGI("follow_earmark: %s earmark for %s:* replaced by %s", g_em_slot >= 0 ? "unused" : "pending",
              g_em_pkg.c_str(), pkg.c_str());
    g_em_pkg = pkg;
    g_em_until = now + g_cfg.top_follow * 1000.0;
    g_em_slot = z_em_pick_locked();
    g_em_pending = g_em_slot < 0;
    if (g_em_pending) {
        g_n_em_pending++;
        ZLOGI("follow_earmark: no free slot, the next prewarm is kept for %s:* (%d s)", pkg.c_str(), g_cfg.top_follow);
        pthread_cond_broadcast(&g_zcond);
        return -1;
    }
    g_n_em_set++;
    if (g_slots[g_em_slot].parked) {  /* an earmark never stays parked */
        ZLOGI("follow_earmark: slot%02d was parked, resumed", g_em_slot);
        z_unpark_locked(g_em_slot, &g_n_res_top);
    }
    g_slots[g_em_slot].parkable = false;
    const zslot &z = g_slots[g_em_slot];
    ZLOGI("follow_earmark: slot%02d (%s%s, pid=%d) kept for %s:* (%d s)", g_em_slot,
          z.state == ZWARM ? "warm" : "warming", z.state == ZWARMING ? (" " + std::to_string(static_cast<int>(now -
          z.t_warm0)) + " ms in").c_str() : "", z.pid, pkg.c_str(), g_cfg.top_follow);
    return (z.state == ZWARMING && z.pw_nice > 0) ? g_em_slot : -1;
}

/* Count of slots the pool could hand out without evicting: warm or warming and not promised to a deferred spawn
 * (nor kept by follow_earmark: background spawns can not have it, so it must not hold back their prewarms). */
int z_unclaimed_warm_locked(int *warming_out) {
    int warm_cnt = 0, warming_cnt = 0;
    for (int i = 0; i < kNumSlots; i++) {
        if (g_slots[i].claim || z_em_is(i)) continue;
        if (g_slots[i].state == ZWARM) {
            warm_cnt++;
        } else if (g_slots[i].state == ZWARMING) {
            warm_cnt++;
            warming_cnt++;
        }
    }
    if (warming_out) *warming_out = warming_cnt;
    return warm_cnt;
}

/* start_over: places above the ones of the pool */
constexpr int kOverMost = 2;
constexpr double kOverSoftMs = 60000;
/* granted: starts that may have one and for which no place has begun yet; waiting: starts that wait with such a word; since: when each place above that is taken began; begun: since when
 * one or more of them have been taken without a break */
struct { int granted = 0, waiting = 0, n = 0; double since[kOverMost] = {}, begun = 0; bool told = false, soft_told = false; } g_over;
bool z_over_on() { return g_cfg.start_over > 0 && g_cfg.async && g_cfg.keeper > 0; }  /* without async nobody is counted as waiting, without the keeper no place would come back */
int z_over_bound() { return z_over_on() ? std::min(g_cfg.places + kOverMost, kNumSlots) : g_cfg.places; }  /* no place from this one on is ever used */
int z_held_locked() {  /* places with a process, also one that comes or goes */
    int n = 0;
    for (int i = 0; i < kNumSlots; i++) n += g_slots[i].state != ZFREE;
    return n;
}
int z_above_locked() { return z_over_on() ? std::max(0, z_held_locked() - g_cfg.places) : 0; }  /* how many places above are taken: by the number of processes, whichever place each of them has */
int z_open_above_locked() { return z_over_on() ? z_over_bound() - std::max(z_held_locked(), g_cfg.places) - g_over.granted : 0; }  /* how many more a start could have now */
/* may a place come now: for the pool one of its own or one that a start has the word for, for a start that has none only one of the pool's own */
bool z_place_free_locked(bool granted) {
    if (z_over_on()) return z_held_locked() < g_cfg.places || (granted && g_over.granted > 0);
    for (int i = 0; i < g_cfg.places; i++)
        if (g_slots[i].state == ZFREE) return true;
    return false;
}
bool z_may_warm_locked(int i) { return g_slots[i].state == ZFREE && i < z_over_bound() && (!z_over_on() || z_place_free_locked(true)); }
/* one line for each place above that has been given back: how long it was taken */
void z_over_note_locked(double now) {
    const int above = z_above_locked();
    for (; g_over.n > above; g_over.n--) {
        ZLOGI("start_over: a place above %d is given back after %.0f ms, still taken: %d, processes=%d", g_cfg.places, now - g_over.since[0], g_over.n - 1, z_held_locked());
        for (int i = 1; i < g_over.n; i++) g_over.since[i - 1] = g_over.since[i];
        g_over.told = false;
    }
    if (!g_over.n && above) {
        g_over.begun = now;
        g_over.soft_told = false;
    }
    for (; g_over.n < above && g_over.n < kOverMost; g_over.n++) g_over.since[g_over.n] = now;
}
/* above for so long that a page program at rest may go for it too */
bool z_over_soft_locked(double now) { return z_above_locked() > 0 && g_over.n > 0 && now - g_over.begun >= kOverSoftMs; }
/* a place has just begun to warm: it serves a start that has the word for one above, also when it is one of the pool's own */
void z_over_begun_locked(double now) {
    if (g_over.granted > 0) {
        g_over.granted--;
        if (z_above_locked() <= g_over.n) ZLOGI("start_over: a place above %d is not needed, one below has come", g_cfg.places);
    }
    z_over_note_locked(now);
}
/* a start that had the word goes: with its place, or after its time */
void z_over_leave_locked(bool *waits) {
    if (!*waits) return;
    *waits = false;
    g_over.waiting--;
    for (; g_over.granted > g_over.waiting; g_over.granted--) ZLOGI("start_over: a place above %d is not needed, its start has one", g_cfg.places);
}
/* nobody is ended by force: one line when a place above has been taken for 10 s, one when page programs at rest may go too */
void z_over_long_locked(double now, bool held, int victim) {
    if (z_over_soft_locked(now) && !g_over.soft_told) {
        g_over.soft_told = true;
        ZLOGI("start_over: above %d for %.0f ms without a break, still taken: %d, now page programs at rest may go too, %s", g_cfg.places, now - g_over.begun, g_over.n,
              held ? "the keeper waits for the user" : victim < 0 ? "nobody is at rest, nobody is ended" : "the keeper has somebody");
    }
    if (g_over.n <= 0 || g_over.told || now - g_over.since[0] < 10000) return;
    g_over.told = true;
    ZLOGI("start_over: a place above %d is taken for %.0f ms, still taken: %d, %s", g_cfg.places, now - g_over.since[0], g_over.n,
          held ? "the keeper waits for the user" : victim < 0 ? "nobody comes to rest" : "the keeper has somebody");
}
/* the keeper's number of places that are not in use: a program in a place above stands against it, and while one above is taken the reserve is not whole */
int z_less_above_locked(int not_used) {
    if (!z_over_on()) return not_used;
    for (int i = g_cfg.places; i < kNumSlots; i++) {
        const int st = g_slots[i].state;
        not_used -= !(st == ZFREE || st == ZWARMING || st == ZWARM || st == ZEVICTING) || g_slots[i].claim;
    }
    return std::max(0, z_above_locked() > 0 ? std::min(not_used, g_cfg.keeper - 1) : not_used);
}
/* start_over ends */

/* A warmed slot becomes ZWARM, or ZHANDOFF when a deferred spawn already owns it. */
void z_mark_ready_locked(int idx) {
    if (g_slots[idx].claim) {
        g_slots[idx].state = ZHANDOFF;
    } else {
        g_slots[idx].state = ZWARM;
    }
}

bool z_let_refill_locked(double now);

void *prewarm_worker_main(void *vp) {
    int wid = static_cast<int>(reinterpret_cast<intptr_t>(vp));
    pthread_mutex_lock(&g_zmu);
    while (!g_classpath_loaded) {
        pthread_cond_wait(&g_zcond, &g_zmu);
    }
    pthread_mutex_unlock(&g_zmu);
    ZLOGI("prewarm worker %d started", wid);

    for (;;) {
        int cand = -1;
        int warmres_idx = -1;
        uint32_t my_wgen = 0;
        bool full_prewarm = false;
        int pw_nice = 0;
        std::vector<std::string> envs_copy;

        pthread_mutex_lock(&g_zmu);
        for (int i = 0; i < kNumSlots; i++) {
            if (g_slots[i].state == ZUSED && g_slots[i].pid > 0 &&
                kill(g_slots[i].pid, 0) != 0 && errno == ESRCH) {
                ZLOGI("reaping exited slot%02d pid=%d oom_adj=%s adj_age_ms=%.0f nice=%s", i, g_slots[i].pid,
                      (g_slots[i].adj_known ? std::to_string(g_slots[i].oom_adj) : std::string("?")).c_str(),
                      g_slots[i].adj_known ? znow_ms() - g_slots[i].t_adj : -1.0, g_slots[i].nice);
                z_evict_slot(i);
            }
        }
        double now = znow_ms();
        bool busy = z_busy_locked(now);
        if (g_boot_completed && !busy) {
            for (int i = 0; i < kNumSlots; i++) {
                if (g_slots[i].state == ZWARM && !g_slots[i].res_warmed && !g_slots[i].claim) {
                    warmres_idx = i;
                    g_slots[i].state = ZWARMING;
                    my_wgen = g_slots[i].wgen;
                    break;
                }
            }
        }
        if (warmres_idx < 0) {
            int target = g_boot_completed ? g_target_warm_postboot : g_target_warm_boot;
            int max_conc = g_boot_completed ? g_cfg.post_conc : g_cfg.boot_conc;
            bool waiters = g_claim_waiters > 0;
            if (waiters && g_cfg.burst_conc > max_conc) max_conc = g_cfg.burst_conc;
            /* busy user: waiting background spawns get busy_bg_conc prewarms, the pool refill none */
            if (busy && waiters && g_claim_waiters_top == 0 && max_conc > g_cfg.busy_bg_conc)
                max_conc = g_cfg.busy_bg_conc;
            /* bg_park: while spawns wait, keep up to kParkWorkers unclaimed slots in flight (launched, pid published,
             * parked past bg_park_conc) so each waiting spawn claims a pid at once; bg_park_conc caps the running
             * warms instead of the launch count */
            if (g_cfg.bg_park && waiters && z_park_open_locked()) {  /* gate closed: as without bg_park */
                max_conc = kParkWorkers;
                if (target < kParkWorkers) target = kParkWorkers;
            }
            int warming_cnt = 0;
            int warm_cnt = z_unclaimed_warm_locked(&warming_cnt);
            int all_warming = 0;  /* claimed ones still use a worker */
            for (int i = 0; i < kNumSlots; i++) {
                int idx = (g_rr + i) % kNumSlots;
                if (g_slots[idx].state == ZWARMING) all_warming += !z_stuck_locked(idx, znow_ms());
                else if (cand < 0 && z_may_warm_locked(idx)) cand = idx;
            }
            /* a spawn that may neither take a warm slot (top_reserve) nor claim a warming one must not wait for a
             * top-app start to lower the warm count: start one more */
            int stuck = 0;
            for (int i = 0; i < kNumSlots; i++) stuck += z_stuck_locked(i, znow_ms()) && !g_slots[i].claim;
            bool starved = g_claim_waiters > 0 && warming_cnt - stuck <= 0;
            /* follow_earmark pending: the top app's child needs the next slot, whatever the refill rules say */
            bool em_need = z_em_live_locked(znow_ms()) && g_em_pending;
            bool refill_ok = waiters || em_need ||
                             ((!busy) && (g_cfg.refill_conc == 0 || warming_cnt < g_cfg.refill_conc) && z_let_refill_locked(znow_ms()));
            if (!refill_ok && warm_cnt < target && cand >= 0 && busy) g_n_refill_skip_busy++;
            if ((warm_cnt < target || starved || em_need) && refill_ok &&
                all_warming < max_conc + (em_need ? 1 : 0) && cand >= 0) {
                if (waiters) g_n_pw_waiter++; else g_n_pw_refill++;
                if (busy) g_n_pw_busy++;
                z_over_note_locked(znow_ms());
                g_slots[cand].state = ZWARMING;
                g_slots[cand].res_warmed = false;
                g_slots[cand].claim = 0;
                g_slots[cand].t_warm0 = znow_ms();
                z_over_begun_locked(g_slots[cand].t_warm0);
                /* nobody waits for this one: the pool refill runs at refill_nice, except while it restores the
                 * top-app reserve (fewer than max(1, top_reserve) unclaimed warm/warming slots). A top app's next
                 * process takes that slot seconds after its main start (Chrome's GPU process
                 * waited 2.6-6.6 s for the re-warmed reserve), so it warms at full speed. */
                int reserve = g_cfg.top_reserve > 0 ? g_cfg.top_reserve : 1;
                /* refill_nice_bg: a prewarm only background spawns wait for is background work too */
                bool bg_wait = waiters && g_claim_waiters_top == 0 && g_claim_waiters_exempt == 0 &&
                               g_boot_completed && g_cfg.refill_nice_bg;
                bool rn = (!waiters || bg_wait) && g_cfg.refill_nice > 0;
                pw_nice = (rn && warm_cnt >= reserve) ? g_cfg.refill_nice : 0;
                if (em_need) {  /* this prewarm is the earmark: full speed */
                    g_em_slot = cand;
                    g_em_pending = false;
                    g_n_em_set++;
                    pw_nice = 0;
                    ZLOGI("follow_earmark: new prewarm slot%02d kept for %s:*", cand, g_em_pkg.c_str());
                }
                g_slots[cand].pw_nice = pw_nice;
                if (pw_nice) {
                    g_n_rn_low++;
                    if (waiters) g_n_rn_bg++;
                } else if (rn) {
                    g_n_rn_reserve++;
                }
                g_slots[cand].wgen = g_zwgen++;
                my_wgen = g_slots[cand].wgen;
                g_rr = (cand + 1) % kNumSlots;
                full_prewarm = (g_boot_completed != 0);
                envs_copy = g_zenvs;
            } else {
                cand = -1;
                struct timespec ts;
                clock_gettime(CLOCK_REALTIME, &ts);
                ts.tv_sec += 1;
                pthread_cond_timedwait(&g_zcond, &g_zmu, &ts);
            }
        }
        pthread_mutex_unlock(&g_zmu);

        if (warmres_idx >= 0) {
            double wt0 = znow_ms();
            bool ok = z_warm_slot_res(warmres_idx);
            double wms = znow_ms() - wt0;
            pthread_mutex_lock(&g_zmu);
            bool mine_res = g_slots[warmres_idx].state == ZWARMING && g_slots[warmres_idx].wgen == my_wgen;
            if (ok && mine_res) {
                g_slots[warmres_idx].res_warmed = true;
                z_mark_ready_locked(warmres_idx);
                ZLOGI("upgraded resources slot%02d worker=%d ms=%.1f", warmres_idx, wid, wms);
            } else if (mine_res) {
                z_evict_slot(warmres_idx);
            }
            pthread_cond_broadcast(&g_zcond);
            pthread_mutex_unlock(&g_zmu);
            continue;
        }

        if (cand >= 0) {
            double wt0 = znow_ms();
            bool res_warmed = false;
            int pid = z_warm_slot_sync(cand, my_wgen, envs_copy, full_prewarm, &res_warmed, pw_nice);
            double wms = znow_ms() - wt0;
            bool failed = (pid <= 0);
            double cpu_ms = pid > 0 ? z_proc_cpu_ms(pid) : 0;
            char cg[160] = "";
            if (pw_nice && pid > 0) {
                memcpy(cg, " cg=", 4);
                z_cpu_cgroup(pid, cg + 4, sizeof cg - 4);
            }
            pthread_mutex_lock(&g_zmu);
            if (g_cfg.bg_park && g_slots[cand].wgen == my_wgen) z_unpark_locked(cand, nullptr);  /* PONG or failed */
            g_pw_cpu_ms += cpu_ms;
            if (g_busy) g_pw_cpu_ms_busy += cpu_ms;
            bool mine = g_slots[cand].state == ZWARMING && g_slots[cand].wgen == my_wgen;
            if (!failed && mine && g_slots[cand].pid == pid) {
                if (full_prewarm && g_slots[cand].t_pid > 0)  /* bg_park attach budget: running time after the pid */
                    z_warm_note_locked(wt0 + wms - g_slots[cand].t_pid - g_slots[cand].parked_ms);
                if (!g_slots[cand].claim) g_slots[cand].oom_adj = 0;
                g_slots[cand].res_warmed = res_warmed;
                bool claimed = g_slots[cand].claim != 0;
                z_mark_ready_locked(cand);
                ZLOGI("prewarmed slot%02d pid=%d worker=%d res_warmed=%d prewarm_ms=%.1f cpu_ms=%.0f%s%s%s",
                      cand, pid, wid, res_warmed ? 1 : 0, wms, cpu_ms, claimed ? " claimed=1" : "",
                      pw_nice ? " refill_nice=1" : "", cg);
            } else if (mine) {
                failed = true;
                z_evict_slot(cand);
            } else {
                /* evicted while warming (lmkd remove of a deferred pid, or a kill): nothing to publish */
                failed = true;
            }
            z_park_resume_locked();  /* a running warm finished: the next parked one goes */
            pthread_cond_broadcast(&g_zcond);
            pthread_mutex_unlock(&g_zmu);
            if (failed) usleep(500000);
        }
    }
    return nullptr;
}

/* Host memory: MemAvailable / SwapTotal / SwapFree (MiB) from /proc/meminfo, psi "some avg10" from
 * /proc/pressure/memory (-1 when the app may not read it). */
struct zmem { long avail_mb = -1, swap_total_mb = -1, swap_free_mb = -1; double psi10 = -1; };
zmem z_mem_sample() {
    zmem m;
    char b[4096];
    int fd = open("/proc/meminfo", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r > 0) {
            b[r] = 0;
            const char *q;
            if ((q = strstr(b, "MemAvailable:"))) m.avail_mb = strtol(q + 13, nullptr, 10) / 1024;
            if ((q = strstr(b, "SwapTotal:"))) m.swap_total_mb = strtol(q + 10, nullptr, 10) / 1024;
            if ((q = strstr(b, "SwapFree:"))) m.swap_free_mb = strtol(q + 9, nullptr, 10) / 1024;
        }
    }
    fd = open("/proc/pressure/memory", O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        ssize_t r = read(fd, b, sizeof b - 1);
        close(fd);
        if (r > 0) {
            b[r] = 0;
            const char *q = strstr(b, "some avg10=");
            if (q) m.psi10 = strtod(q + 11, nullptr);
        }
    }
    return m;
}

/* let_go: the user whose finished setup gb-diet.sh (desktop) has read from Android in this start, -1: none yet. The guest writes the file:
 * a link, a pipe or a folder in its place is no answer, and nobody waits for one. */
int z_read_setup_user(const char *root) {
    char b[16] = "";
    const int fd = open((std::string(root) + "/data/rh/setup-done").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    struct stat st;
    const ssize_t n = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? read(fd, b, sizeof b - 1) : -1;
    close(fd);
    if (n <= 0) return -1;
    char *end = nullptr;
    const long u = strtol(b, &end, 10);
    /* no line end: not written to its end */
    return *end == '\n' && u > 0 && u < 10000 ? static_cast<int>(u) : -1;
}
/* let_go: the answer of the start before goes first. Android can give the number of a removed user to a new one, whose setup still runs. */
void z_forget_setup_user(const char *root) { unlink((std::string(root) + "/data/rh/setup-done").c_str()); }

void *ram_main(void *) {
    if (g_cfg.let_go) z_forget_setup_user(g_zrootfs);
    int level = 0;
    double below_since = 0, level_since = znow_ms(), t_log = 0;
    double in_level_ms[3] = {0, 0, 0};
    unsigned long changes = 0;
    bool written = false;
    std::string path = std::string(g_zrootfs) + "/data/rh/ram-level";
    const ram_limits limits = {g_cfg.ram_low_mb, g_cfg.ram_crit_mb, g_cfg.ram_low_psi, g_cfg.ram_crit_psi,
                               g_cfg.ram_low_swap_mb, g_cfg.ram_crit_swap_mb};
    for (;;) {
        zmem m = z_mem_sample();
        double now = znow_ms();
        int by = 0;
        const int want = ram_want(m.avail_mb, m.psi10, m.swap_free_mb, m.swap_total_mb, limits, &by);
        const int next = ram_next(level, want, now, g_cfg.ram_hold_s * 1000.0, &below_since);
        if (next != level) {
            in_level_ms[level] += now - level_since;
            level_since = now;
            changes++;
            level = next;
        }
        if (g_cfg.let_go) {
            if (level > 0) g_short_until = now + kShortHoldMs;
            if (g_setup_user < 0 && (g_setup_user = z_read_setup_user(g_zrootfs)) > 0)
                ZLOGI("let go: the setup of user %d is finished", g_setup_user.load());
        }
        if (g_cfg.ram_bridge && (!written || level_since == now)) {
            written = true;
            char line[160];
            int n = snprintf(line, sizeof line, "%d avail_mb=%ld swap_free_mb=%ld psi10=%.1f\n", level, m.avail_mb,
                             m.swap_free_mb, m.psi10);
            std::string tmp = path + ".tmp";
            int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0) {
                (void)z_write_exact(fd, line, static_cast<size_t>(n));
                close(fd);
                (void)rename(tmp.c_str(), path.c_str());
            }
            ZLOGI("ram level %d avail_mb=%ld swap_free_mb=%ld/%ld psi10=%.1f by=%s", level, m.avail_mb, m.swap_free_mb,
                  m.swap_total_mb, m.psi10, ram_by_text(by));
        }
        if (now - t_log >= 10000) {
            t_log = now;
            ZLOGI("ram sample avail_mb=%ld swap_free_mb=%ld/%ld psi10=%.1f level=%d changes=%lu s_at_level=%.0f/%.0f/%.0f",
                  m.avail_mb, m.swap_free_mb, m.swap_total_mb, m.psi10, level, changes,
                  (in_level_ms[0] + (level == 0 ? now - level_since : 0)) / 1000,
                  (in_level_ms[1] + (level == 1 ? now - level_since : 0)) / 1000,
                  (in_level_ms[2] + (level == 2 ? now - level_since : 0)) / 1000);
        }
        usleep(2000000);
    }
    return nullptr;
}

/* "zb stats" every 10 s while a round-2 switch is on: what the pool spent and when (cumulative counters). */
void *stats_main(void *) {
    for (;;) {
        sleep(10);
        pthread_mutex_lock(&g_zmu);
        double now = znow_ms();
        bool busy = z_busy_locked(now);
        double busy_ms = g_busy_ms + (busy ? now - g_busy_since_ms : 0);
        int warm = 0, warming = 0, used = 0, handoff = 0, parked_now = 0;
        for (int i = 0; i < kNumSlots; i++) {
            if (g_slots[i].parked) parked_now++;
            if (g_slots[i].state == ZWARM) warm++;
            else if (g_slots[i].state == ZWARMING) warming++;
            else if (g_slots[i].state == ZUSED) used++;
            else if (g_slots[i].state == ZHANDOFF) handoff++;
        }
        ZLOGI("zb stats prewarms refill=%lu waiter=%lu started_busy=%lu refill_held_checks=%lu cpu_s=%.1f "
              "cpu_s_busy=%.1f keeper_evict=%lu keeper_held_checks=%lu boosts=%lu restores=%lu threads_restored=%lu "
              "busy_s=%.1f busy=%d fps=%.0f spawns warm=%lu waited=%lu deferred=%lu deferred_fail=%lu "
              "slots warm=%d warming=%d handoff=%d used=%d az_spared=%lu az_fallback=%lu "
              "refill_nice low=%lu bg=%lu reserve=%lu claim=%lu rescan=%lu before_ok=%lu late=%lu bg_hold=%lu "
              "threads=%lu fail=%lu park n=%lu resume fifo=%lu deadline=%lu top=%lu evict=%lu claimed_parked "
              "top=%lu bg=%lu max_running_bg=%d max_park_ms=%.0f parked_now=%d "
              "bg_newest=%lu earmark set=%lu pending=%lu used=%lu expired=%lu sync=%lu park_gate=%d warm_est_ms=%.0f "
              "park_deadline_ms=%.0f keeper_bounce=%lu sticky=%zu seed=%zu kb_kept=%lu",
              g_n_pw_refill, g_n_pw_waiter, g_n_pw_busy, g_n_refill_skip_busy, g_pw_cpu_ms / 1000,
              g_pw_cpu_ms_busy / 1000, g_n_keeper_evict, g_n_keeper_skip_busy, g_n_boost, g_n_restore,
              g_n_threads_restored, busy_ms / 1000, busy ? 1 : 0, g_fps, g_n_spawn_warm, g_n_spawn_waited,
              g_n_spawn_deferred, g_n_deferred_fail, warm, warming, handoff, used, g_n_az_spared,
              g_n_az_fallback, g_n_rn_low, g_n_rn_bg, g_n_rn_reserve, g_n_rn_claim, g_n_rn_rescan, g_n_rn_ok,
              g_n_rn_late, g_n_rn_bghold, g_n_rn_threads, g_n_rn_fail, g_n_park, g_n_res_fifo, g_n_res_deadline,
              g_n_res_top, g_n_res_evict, g_n_park_claim_top, g_n_park_claim_bg, g_park_max_running_bg, g_park_max_ms,
              parked_now, g_n_bg_newest, g_n_em_set, g_n_em_pending, g_n_em_used, g_n_em_expired, g_n_spawn_sync,
              z_park_open_locked() ? 1 : 0, z_warm_est_locked(), z_park_deadline_ms_locked(), g_n_kb_bounce,
              g_kb_sticky.size(), g_cfg.keeper_sticky.size(), g_n_kb_kept);
        pthread_mutex_unlock(&g_zmu);
    }
    return nullptr;
}

/* let_go: a program to let go now, or -1 */
int z_let_go_pick_locked(double now) {
    if (!g_cfg.let_go || !g_boot_completed || now >= g_short_until) return -1;
    for (int i = 0; i < kNumSlots; i++) {
        const zslot &s = g_slots[i];
        if (!az_let_go(s, ZUSED, g_setup_user, g_fg_user, now, kLetGoLeastMs)) continue;
        bool before = false;
        for (const auto &g : g_let_gone) before |= g.uid == s.uid && g.nice == s.nice;
        if (!before) return i;
    }
    return -1;
}
/* let_go: how many places stay empty: one for each program that was let go and is still away, while memory is short. Without async no
 * start is counted as waiting, and one that waits for an empty place would wait in vain: then none. */
int z_let_empty_locked(double now) {
    if (!g_cfg.let_go || !g_cfg.async || now >= g_short_until) return 0;
    int n = 0;
    for (const auto &g : g_let_gone) n += !g.back;
    return n;
}
/* let_go: may the pool warm a free place that nobody waits for? One is always warm or getting warm: at a full pool with nobody at rest the
 * empty ones would be all there are, and every start would wait. */
bool z_let_refill_locked(double now) {
    const int empty = z_let_empty_locked(now);
    if (!empty) return true;
    int n = 0, warm = 0;
    for (int i = 0; i < g_cfg.places; i++) {
        n += g_slots[i].state == ZFREE;
        warm += g_slots[i].state == ZWARM || g_slots[i].state == ZWARMING;
    }
    return n > empty || !warm;
}
/* let_go: one that comes back is wanted by somebody: it stays, and its place is no longer kept empty */
void z_let_note_spawn_locked(const std::string &nice, int uid, double now) {
    for (auto &g : g_let_gone) {
        if (g.back || g.uid != uid || g.nice != nice) continue;
        g.back = true;
        ZLOGI("let go: %s uid=%d came back after %.0f ms and stays", nice.c_str(), uid, now - g.at);
    }
}

/* Headroom keeper (ro.rh.zb.keeper=N): off the spawn path, keep at least N slots not in use by evicting the most
 * cached guest process (highest oom_adj >= keeper_adj, then the oldest). The guest sees an LMK-style death of a
 * cached process; the freed slot is warmed by the prewarm workers before the next spawn needs it. */
bool is_protected_nice(const char *nice);

bool z_kb_sticky_locked(const char *nice) {
    for (const auto &p : g_cfg.keeper_sticky) {
        if (fnmatch(p.c_str(), nice, 0) == 0) return true;
    }
    for (const auto &n : g_kb_sticky) {
        if (n == nice) return true;
    }
    return false;
}
bool z_kb_ime(const char *nice) {
    return g_cfg.ime_rh ? strcmp(nice, "dev.iml1s.rehost.ime") == 0
                        : strncmp(nice, "com.google.android.inputmethod", 30) == 0;
}
/* the keeper's protected test (pool full keeps is_protected_nice): with keeper_bounce also sticky names and the
 * foreground user's IME. az_pick_victim passes the slot's own name buffer, so the slot (and its uid) is found by it. */
bool z_keeper_protected(const char *nice) {
    if (is_protected_nice(nice)) return true;
    if (!g_cfg.keeper_bounce) return false;
    if (z_kb_sticky_locked(nice)) return true;
    if (z_kb_ime(nice)) {
        for (int i = 0; i < kNumSlots; i++) {
            if (g_slots[i].nice == nice) return g_slots[i].uid / 100000 == g_fg_user;
        }
        return true;
    }
    return false;
}
/* keeper_bounce: a spawn of a name the keeper evicted <= keeper_bounce_ms ago makes it sticky. Returns true when a
 * name turned sticky. */
bool z_kb_note_spawn_locked(const std::string &nice, int uid, double now) {
    for (size_t i = 0; i < g_kb_evicted.size(); i++) {
        if (g_kb_evicted[i].first != nice) continue;
        double dt = now - g_kb_evicted[i].second;
        g_kb_evicted.erase(g_kb_evicted.begin() + static_cast<long>(i));
        if (dt > g_cfg.keeper_bounce_ms || z_kb_sticky_locked(nice.c_str())) return false;
        g_n_kb_bounce++;
        if (g_kb_sticky.size() < kKbMax) g_kb_sticky.push_back(nice);
        ZLOGI("keeper_bounce: %s uid=%d started again %.0f ms after its keeper eviction: sticky (%zu learned)",
              nice.c_str(), uid, dt, g_kb_sticky.size());
        return true;
    }
    return false;
}

/* spare_noticed: passed over on top of is_protected_nice, and only while not cached (az_pick_victim, under 900). A cached
 * one goes as before, else a program in use would pay for its place. */
bool z_pool_spared(const char *nice) {
    static const char *const kNames[] = {
        "com.google.android.permissioncontroller",       /* a question on the screen closes */
        "com.google.android.desktop.identity.login",     /* the sign-in screen */
        "com.google.android.gms.ui",                     /* pages of setup and sign-in */
        "com.google.android.avatarpicker",               /* a page of setup */
        "com.google.android.tts",                        /* the voice that reads the setup aloud */
        "com.android.virtualization.terminal",           /* an open Terminal; Files asks it for its files */
        "com.qti.diagservices",                          /* persistent: Android starts it again at once, into another's place */
    };
    if (z_kb_ime(nice)) return true;                     /* the keyboard goes from under the person's fingers */
    /* spare_gms: Android binds it from half the system and starts it again within a second, into another's place. Seen in
     * two starts of two with 48 places, when Files started nine helpers at once and nothing over 100 was left. */
    if (g_cfg.spare_gms && strcmp(nice, "com.google.android.gms.persistent") == 0) return true;
    for (const char *n : kNames) {
        const size_t len = strlen(n);
        if (strncmp(nice, n, len) == 0 && (nice[len] == '\0' || nice[len] == ':')) return true;
    }
    return false;
}

/* spare_ready_s: only Chrome's helpers, because only Chrome's main process is protected by name: of another browser the main
 * process would pay for its own helpers. The choice passes the slot's own name buffer, so the slot is found by it */
bool z_ready_helper(const char *nice) {
    if (strncmp(nice, "com.android.chrome:", 19) != 0) return false;
    for (int i = 0; i < kNumSlots; i++) {
        if (g_slots[i].nice == nice) return az_ready_helper(g_slots, kNumSlots, i, ZUSED, znow_ms(), g_cfg.spare_ready_s * 1000.0);
    }
    return false;
}
bool z_keeper_or_ready(const char *nice) { return z_keeper_protected(nice) || z_ready_helper(nice); }
bool z_pool_or_ready(const char *nice) { return is_protected_nice(nice) || z_ready_helper(nice); }

/* A full pool: what Android says of the main program of every browser that has page programs, once for each new value. g_zmu held. */
void z_say_browsers_locked() {
    static struct { uint32_t seq; int adj; } said[kNumSlots];
    for (int j = 0; j < kNumSlots; j++) {
        const zslot &m = g_slots[j];
        if (m.state != ZUSED || !m.adj_known || strchr(m.nice, ':') || (said[j].seq == m.seq && said[j].adj == m.oom_adj)) continue;
        const size_t len = strlen(m.nice);
        for (const zslot &p : g_slots) {
            if (p.state != ZUSED || strncmp(p.nice, m.nice, len) != 0 || p.nice[len] != ':' || !az_page_program(p.nice) || p.uid / 100000 != m.uid / 100000) continue;
            said[j] = {m.seq, m.oom_adj};
            ZLOGI("browser at a full pool: slot%02d (pid=%d oom_adj=%d nice=%s)", j, m.pid, m.oom_adj, m.nice);
            break;
        }
    }
}

/* Every program that has a place, so that a choice can be asked again from the log: number / Android's value / ms since it got its place / ms
 * since that value came / user / name, a page or graphics program's only up to its kind; - = Android has said no value yet. In as many lines as
 * it takes ("table 1/2:"), each under 1000 letters: Android's log prints no more than 1023. g_zmu held. */
void z_say_table_locked(double now) {
    std::vector<std::string> part(1);
    for (const zslot &s : g_slots) {
        if (s.state != ZUSED) continue;
        const char *kind = az_page_program(s.nice) ? strchr(s.nice, ':') : nullptr, *end = kind ? strchr(kind + 1, ':') : nullptr;
        char said[40] = "-", stood[40] = "-", b[260];
        if (s.adj_known) {
            snprintf(said, sizeof said, "%d", s.oom_adj);
            snprintf(stood, sizeof stood, "%.0f", now - s.t_adj);
        }
        snprintf(b, sizeof b, " %d/%s/%.0f/%s/%d/%.*s", s.pid, said, now - s.t_used, stood, s.uid / 100000, static_cast<int>(end ? end - s.nice : 95), s.nice);
        if (part.back().size() + strlen(b) > 980) part.emplace_back();
        part.back() += b;
    }
    for (size_t i = 0; i < part.size(); i++) ZLOGS(("table " + std::to_string(i + 1) + "/" + std::to_string(part.size()) + ":" + part[i]).c_str());
}

int z_not_used_locked() {  /* as keeper_main counts them */
    int n = 0;
    for (int i = 0; i < g_cfg.places; i++) {
        const int st = g_slots[i].state;
        n += (st == ZFREE || st == ZWARMING || st == ZWARM || st == ZEVICTING) && !g_slots[i].claim;
    }
    return z_less_above_locked(n);
}

/* ro.rh.zb.keeper_busy_after_s: does the keeper still keep to quiet as without keeper_busy? One line for each start of the home screen, at the
 * first question behind these seconds. g_zmu held. */
double g_after_told_ms = 0;
bool z_after_home_locked(double now) {
    constexpr double kNoHomeMs = 60000;
    if (g_cfg.keeper_busy_after_s <= 0 || g_cfg.keeper_busy == 0) return false;
    const bool home = g_home_ms > 0;
    if (!home && g_boot_done_ms <= 0) return true;
    const double from = home ? g_home_ms + g_cfg.keeper_busy_after_s * 1000.0 : g_boot_done_ms + kNoHomeMs;
    if (now < from) return true;
    if (g_after_told_ms != from) {
        g_after_told_ms = from;
        ZLOGI("keeper_busy counts from here on: %.1f s behind %s", (now - (home ? g_home_ms : g_boot_done_ms)) / 1000,
              home ? "the home screen's start" : "Android's start, no home screen in front yet");
    }
    return false;
}

/* ro.rh.zb.keeper_busy, keeper_busy_after_s: must the keeper wait now, because the user is busy? z_busy_locked is asked each time, also for its own counts. g_zmu held. */
bool z_keeper_waits_locked(double now) {
    const bool busy = z_busy_locked(now), after = z_after_home_locked(now);
    if (!busy) return false;
    if (after) return true;
    if (g_cfg.keeper_busy == 1) return false;
    if (g_cfg.keeper_busy != 2) return true;
    if (!g_act || __atomic_load_n(&g_act->magic, __ATOMIC_ACQUIRE) != 0x43414852u) return true;  /* nobody can say whether a finger is down */
    return g_busy_finger;
}

/* spare_visible: the keeper holds back (nobody but a page of a browser in sight could go). One line when it begins (z_spare_visible_locked) and
 * one when it is over: how long, why, the fewest places not in use meanwhile, how many starts came. g_zmu held. */
struct { double since = 0; bool held = false; int low = 0; uint32_t seq = 0; bool pages = false; /* by pages_free */ } g_left;
void z_keeper_left_locked(int not_used, int target, int victim, double now) {
    if (g_left.since <= 0) return;
    g_left.low = std::min(g_left.low, not_used);
    if (g_left.held && not_used < target) return;
    const uint32_t starts = g_zseq - g_left.seq;  /* every start that got a place, also one that has ended since */
    const bool any = g_left.pages || g_cfg.spare_visible == 2;
    const int whose = victim < 0 ? AZ_NO_PAGE : any ? az_whose(g_slots, kNumSlots, victim, ZUSED, g_cfg.az_fg_adj) : az_sight(g_slots, kNumSlots, victim, ZUSED, g_cfg.az_fg_adj);
    const char *why = not_used >= target ? "places enough" : victim < 0 ? "nobody to choose any more" : any && az_near(whose) > 0 ? (g_left.pages && g_cfg.pages_free > 1 ? "fewer than pages_free" : starts ? "no place left, a start took one" : "no place left") : whose == AZ_VISIBLE || whose == AZ_FRONT ? (starts ? "places 1 or 0, a start took one" : "places 1 or 0")
                      : whose == AZ_NO_PAGE ? "another one came" : any ? "the browser has ended" : "the browser left the sight";
    ZLOGI("%s: keeper held back for %.0f ms, until: %s; fewest not_used=%d, starts meanwhile %u, now goes %d, not_used=%d", g_left.pages ? "pages_free" : "spare_visible", now - g_left.since, why,
          g_left.low, starts, victim < 0 ? 0 : g_slots[victim].pid, not_used);
    g_left.since = 0;
    z_say_table_locked(now);
}

/* ro.rh.zb.pages_free: v is a page or graphics program of a browser that runs, and so many places are free that the keeper does not end it. A place above that a start could still have (start_over) is none of them:
 * it has no process yet, and the last free place is the ready one for the app that a person opens next. */
bool z_page_waits_locked(int v, int not_used) {
    if (z_over_soft_locked(znow_ms())) return false;
    return g_cfg.appzygote && g_cfg.pages_last_ms > 0 && g_cfg.pages_free > 0 && not_used >= g_cfg.pages_free && v >= 0 && az_near(az_whose(g_slots, kNumSlots, v, ZUSED, g_cfg.az_fg_adj)) > 0;
}

/* ro.rh.zb.young_goes_ms: who goes instead of v, the pool's choice, or -1 (az_young_instead). say: for whom ("keeper", "pool-full"), then one line names both. g_zmu held. */
int z_young_goes_locked(int v, int min_adj, bool (*prot)(const char *), double now, const char *say) {
    if (!g_cfg.appzygote || g_cfg.young_goes_ms <= 0) return -1;
    int could = 0, early = 0;
    const int o = az_young_instead(g_slots, kNumSlots, v, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj, prot, min_adj, g_cfg.young_goes_ms, g_cfg.pages_last_ms, &could, &early);
    if (o >= 0 && say)
        ZLOGI("young_goes: %s takes slot%02d (pid=%d oom_adj=%d user=%d age_ms=%.0f adj_age_ms=%.0f nice=%s) for slot%02d (pid=%d oom_adj=%d user=%d age_ms=%.0f adj_age_ms=%.0f nice=%s), could=%d early=%d", say,
              o, g_slots[o].pid, g_slots[o].oom_adj, g_slots[o].uid / 100000, now - g_slots[o].t_used, now - g_slots[o].t_adj, g_slots[o].nice,
              v, g_slots[v].pid, g_slots[v].oom_adj, g_slots[v].uid / 100000, now - g_slots[v].t_used, g_slots[v].adj_known ? now - g_slots[v].t_adj : -1.0, g_slots[v].nice, could, early);
    return o;
}

/* ro.rh.zb.pages_last_ms: v, or who goes instead of it, or nobody (-1): only pages are left and ro.rh.zb.pages_free lets the keeper wait. say: a line
 * each time the choice was a page or graphics program of a browser that runs; one line for each such program that the keeper leaves, and one when it has
 * stopped to hold back. Would the page go, ro.rh.zb.young_goes_ms has the last word, with a line of its own instead. */
int z_pages_last_locked(int v, bool keeper, int not_used, int min_adj, bool (*prot)(const char *), double now, bool say) {
    if (g_cfg.pages_last_ms <= 0 || v < 0 || az_near(az_whose(g_slots, kNumSlots, v, ZUSED, g_cfg.az_fg_adj)) == 0) return v;
    int early = 0;
    const int o = az_instead_of_last(g_slots, kNumSlots, v, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj, prot, keeper, min_adj, g_cfg.pages_last_ms, &early);
    const bool leave = o < 0 && keeper && z_page_waits_locked(v, not_used);
    const int y = o < 0 && !leave ? z_young_goes_locked(v, min_adj, prot, now, !say ? nullptr : keeper ? "keeper" : "pool-full") : -1;
    if (y >= 0) return y;
    if (!say) return o >= 0 ? o : leave ? -1 : v;
    if (leave) {
        g_left.held = true;
        if (g_left.since <= 0) { g_left.since = now; g_left.low = not_used; g_left.seq = g_zseq; }
        g_left.pages = true;
        if (g_slots[v].pf_logged_seq == g_slots[v].seq) return -1;  /* it has been said of this program */
        g_slots[v].pf_logged_seq = g_slots[v].seq;
    }
    const auto one = [&](int i) {
        char b[220];
        snprintf(b, sizeof b, "slot%02d (pid=%d oom_adj=%d age_ms=%.0f adj_age_ms=%.0f nice=%s)", i, g_slots[i].pid, g_slots[i].oom_adj, now - g_slots[i].t_used,
                 g_slots[i].adj_known ? now - g_slots[i].t_adj : -1.0, g_slots[i].nice);
        return std::string(b);
    };
    if (o >= 0) ZLOGI("pages_last: %s passed over %s, goes %s, early=%d", keeper ? "keeper" : "pool-full", one(v).c_str(), one(o).c_str(), early);
    else if (leave) {
        ZLOGI("pages_free: keeper leaves %s, only pages left, not_used=%d, early=%d", one(v).c_str(), not_used, early);
        z_say_table_locked(now);  /* who stands in the places while nobody but pages is at rest */
    }
    else ZLOGI("pages_last: %s only pages left, goes %s, early=%d", keeper ? "keeper" : "pool-full", one(v).c_str(), early);
    return o >= 0 ? o : leave ? -1 : v;
}

/* The end of a page or graphics program, chosen by the pool: whose it is, by its browser's own value, and who else could have gone. One line
 * each time, with the switch and without it. With ro.rh.zb.spare_visible=1 the other one goes. When there is none, "pool full" takes the
 * page, for a start waits. The keeper makes room before anybody asks: with two places or more that are not in use it takes only one that is at
 * rest and got its place longer ago than the grace, or nobody (-1), and asks again 250 ms later. With one or none it takes the page when there
 * is no such program, so the next app that somebody opens still finds a place. For a browser in sight the line says, with the switch and without
 * it, what the rule would do (would= and other=: an older one, a young one, a helper of the app in front, a page of another window; "page": there
 * is nobody else; "nobody": the keeper holds back; not-known: Android has said no value of the browser) and who goes in truth, and the table of the moment
 * follows. With 2 all this holds for every browser that runs, the keeper holds back down to the last place not in use (the next app a person opens takes it at once),
 * and the line has two words more: "kept" (200 to 899: its window was put away and can
 * come back) and "unsaid" (it runs, Android has said no value). Called with g_zmu held. */
int z_spare_visible_locked(int v, bool keeper, int not_used, int min_adj, bool (*prot)(const char *), double now) {
    static const char *const kWhose[] = {"none", "unknown", "at-rest", "visible", "front", "kept", "unsaid"}, *const kKind[] = {"older", "young", "helper", "other-page"};
    int main_adj = 0, kind = 0;
    if (!keeper) z_say_browsers_locked();
    const bool any = g_cfg.spare_visible == 2;  /* every browser that runs, not only one in sight */
    const int whose = v < 0 ? AZ_NO_PAGE : any ? az_whose(g_slots, kNumSlots, v, ZUSED, g_cfg.az_fg_adj, &main_adj) : az_sight(g_slots, kNumSlots, v, ZUSED, g_cfg.az_fg_adj, &main_adj);
    if (whose == AZ_NO_PAGE) return v;
    const int o = any ? az_instead_of_any_page(g_slots, kNumSlots, v, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj, prot, keeper, min_adj, !keeper || not_used < 1, &kind)
                      : az_instead_of_page(g_slots, kNumSlots, v, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj, prot, keeper, min_adj, &kind);
    const bool take = o >= 0 && g_cfg.spare_visible;
    const bool in_sight = any ? az_near(whose) > 0 : whose == AZ_VISIBLE || whose == AZ_FRONT, nobody = o < 0 && keeper && not_used >= (any ? 1 : 2) && in_sight, leave = nobody && g_cfg.spare_visible;
    if (leave) {
        g_left.held = true;
        if (g_left.since > 0) return -1;  /* it has been said */
        g_left.since = now;
        g_left.pages = false;
        g_left.low = not_used;
        g_left.seq = g_zseq;
    }
    /* the order behind this step may send another one instead of the page: then no line here says that the page goes, z_pages_last_locked has its own */
    const int last = z_pages_last_locked(take ? o : leave ? -1 : v, keeper, not_used, min_adj, prot, now, false), young = z_young_goes_locked(last, min_adj, prot, now, nullptr), goes = young >= 0 ? young : last;
    if (!leave && goes < 0 && g_left.since > 0) return take ? o : v;  /* pages_free leaves it, and that has been said */
    char main_is[16] = "none", other[200] = "none", rule[80] = "";
    const bool tell = in_sight || whose == AZ_UNKNOWN;
    if (tell) snprintf(rule, sizeof rule, " would=%s goes=%d not_used=%d", !in_sight ? "not-known" : o >= 0 ? kKind[kind] : nobody ? "nobody" : "page", goes < 0 ? 0 : g_slots[goes].pid, keeper ? not_used : z_not_used_locked());
    if (whose != AZ_UNKNOWN && whose != AZ_UNSAID) snprintf(main_is, sizeof main_is, "%d", main_adj);
    if (o >= 0)
        snprintf(other, sizeof other, "slot%02d (pid=%d oom_adj=%d age_ms=%.0f adj_age_ms=%.0f nice=%s)", o, g_slots[o].pid, g_slots[o].oom_adj,
                 now - g_slots[o].t_used, now - g_slots[o].t_adj, g_slots[o].nice);
    if (take || leave || goes == v)
        ZLOGI("%s: %s %s slot%02d (pid=%d oom_adj=%d age_ms=%.0f adj_age_ms=%.0f nice=%s) browser=%s main_oom_adj=%s other=%s%s", take || leave ? "spare_visible" : "page program",
              keeper ? "keeper" : "pool-full", take ? "passed over" : leave ? "leaves" : "takes", v, g_slots[v].pid, g_slots[v].oom_adj, now - g_slots[v].t_used,
              g_slots[v].adj_known ? now - g_slots[v].t_adj : -1.0, g_slots[v].nice, kWhose[whose], main_is, other, rule);
    if (tell) z_say_table_locked(now);
    return take ? o : leave ? -1 : v;
}

/* Victim choice for the keeper (keeper=true: oom_adj >= keeper_adj, protected names never) and "pool full". With
 * ro.rh.appzygote=1 the guard applies (az_guard.h); when it changed the outcome, one line names the spared slot
 * (once per occupancy) so the round evidence can count it. Called with g_zmu held. */
int z_pick_victim_locked(int min_adj, bool keeper, int not_used = 0) {
    double now = znow_ms();
    bool az = g_cfg.appzygote != 0;
    const int front = !keeper && g_cfg.spare_noticed ? g_cfg.az_fg_adj : INT_MIN;
    bool (*prot)(const char *) = keeper ? z_keeper_protected : is_protected_nice;
    bool (*spared)(const char *) = !keeper && g_cfg.spare_noticed ? z_pool_spared : nullptr;
    const int young = !keeper ? g_cfg.spare_young_ms : 0;
    const int sf = !keeper ? g_cfg.spare_front_ms : 0;
    if (g_cfg.spare_ready_s) {
        const auto with = [&](bool (*p)(const char *)) {
            return az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, az, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj,
                                  g_cfg.az_floor_adj, p, front, spared, young, g_cfg.spare_young_below, sf);
        };
        const int plain = with(prot), other = with(keeper ? z_keeper_or_ready : z_pool_or_ready);
        /* "pool full": only another program at rest pays for them, never one in use, one protected by name (the last look of
         * az_pick_victim takes those too) or a helper of the app in front */
        if (keeper || (other >= 0 && g_slots[other].oom_adj >= kCachedAppMinAdj && !z_ready_helper(g_slots[other].nice) &&
                       !is_protected_nice(g_slots[other].nice) &&
                       !(az && az_guarded(g_slots, kNumSlots, other, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj)))) {
            prot = keeper ? z_keeper_or_ready : z_pool_or_ready;
            if (plain >= 0 && plain != other && g_slots[plain].ready_logged_seq != g_slots[plain].seq) {
                g_slots[plain].ready_logged_seq = g_slots[plain].seq;
                ZLOGI("ready: %s passed over slot%02d (pid=%d oom_adj=%d age_ms=%.0f nice=%s) victim=slot%02d", keeper ? "keeper" : "pool-full",
                      plain, g_slots[plain].pid, g_slots[plain].oom_adj, now - g_slots[plain].t_used, g_slots[plain].nice, other);
            }
        }
    }
    int v = az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, az, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj,
                           g_cfg.az_floor_adj, prot, front, spared, young, g_cfg.spare_young_below, sf);
    if (sf && az) {  /* what "pool full" would have taken without spare_front_ms */
        int plain = az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, az, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj,
                                   g_cfg.az_floor_adj, prot, front, spared, young, g_cfg.spare_young_below);
        if (plain >= 0 && v >= 0 && plain != v)
            ZLOGI("spare_front: passed over slot%02d (pid=%d oom_adj=%d nice=%s) victim=slot%02d (pid=%d oom_adj=%d age_ms=%.0f adj_age_ms=%.0f nice=%s)",
                  plain, g_slots[plain].pid, g_slots[plain].oom_adj, g_slots[plain].nice, v, g_slots[v].pid, g_slots[v].oom_adj,
                  now - g_slots[v].t_used, now - g_slots[v].t_adj, g_slots[v].nice);
    }
    if (young) {  /* what "pool full" would have taken without spare_young_ms */
        int plain = az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, az, now, g_cfg.az_grace_ms,
                                   g_cfg.az_fg_adj, g_cfg.az_floor_adj, prot, front, spared, 0, 900, sf);
        if (plain >= 0 && plain != v)
            ZLOGI("young: passed over slot%02d (pid=%d oom_adj=%d age_ms=%.0f nice=%s) victim=slot%02d", plain,
                  g_slots[plain].pid, g_slots[plain].oom_adj, now - g_slots[plain].t_used, g_slots[plain].nice, v);
    }
    if (keeper && g_cfg.keeper_bounce) {  /* what the keeper would have taken without keeper_bounce */
        int plain = az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, az, now, g_cfg.az_grace_ms,
                                   g_cfg.az_fg_adj, g_cfg.az_floor_adj, is_protected_nice);
        if (plain >= 0 && plain != v && g_slots[plain].kb_logged_seq != g_slots[plain].seq) {
            g_slots[plain].kb_logged_seq = g_slots[plain].seq;
            g_n_kb_kept++;
            char vname[48];
            if (v >= 0) snprintf(vname, sizeof vname, "slot%02d(oom_adj=%d)", v, g_slots[v].oom_adj);
            else snprintf(vname, sizeof vname, "none");
            ZLOGI("keeper_bounce: kept slot%02d (pid=%d oom_adj=%d uid=%d nice=%s %s) victim=%s", plain,
                  g_slots[plain].pid, g_slots[plain].oom_adj, g_slots[plain].uid, g_slots[plain].nice,
                  z_kb_sticky_locked(g_slots[plain].nice) ? "sticky" : "ime", vname);
        }
    }
    const int guarded = v;  /* the choice before spare_visible, which has a line of its own: the next line speaks of the older guard alone */
    if (az) v = z_spare_visible_locked(v, keeper, not_used, min_adj, prot, now);
    const int before_last = v;
    if (az) v = z_pages_last_locked(v, keeper, not_used, min_adj, prot, now, true);
    const int y = v >= 0 && v == before_last ? z_young_goes_locked(v, min_adj, prot, now, keeper ? "keeper" : "pool-full") : -1;  /* one under 900 */
    if (y >= 0) v = y;
    if (az) {
        int old = az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, false, now, 0, 0, 0, prot, front, spared, young, g_cfg.spare_young_below);
        if (old >= 0 && old != guarded && g_slots[old].az_logged_seq != g_slots[old].seq) {
            g_slots[old].az_logged_seq = g_slots[old].seq;
            g_n_az_spared++;
            char vname[48];
            if (guarded >= 0) snprintf(vname, sizeof vname, "slot%02d(oom_adj=%d)", guarded, g_slots[guarded].oom_adj);
            else snprintf(vname, sizeof vname, "none");
            ZLOGI("az-guard: %s spared slot%02d (pid=%d oom_adj=%d age_ms=%.0f nice=%s) victim=%s",
                  keeper ? "keeper" : "pool-full", old, g_slots[old].pid, g_slots[old].oom_adj,
                  g_slots[old].t_used > 0 ? now - g_slots[old].t_used : -1.0, g_slots[old].nice, vname);
        }
    }
    if (az && v >= 0 && v == before_last && az_guarded(g_slots, kNumSlots, v, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj)) {  /* one that pages_last_ms or young_goes_ms chose is no last resort: it is at rest */
        /* pool full found no other victim at oom_adj >= floor: a guarded process dies anyway (logged every time) */
        g_n_az_fallback++;
        char other[64] = "none";      /* a cached one inside its grace, however short: what spare_front_ms could take. Log only */
        if (!keeper && az_child_in_front(g_slots, kNumSlots, v, ZUSED, g_cfg.az_fg_adj)) {
            int o = az_pick_victim(g_slots, kNumSlots, ZUSED, min_adj, keeper, az, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj,
                                   g_cfg.az_floor_adj, prot, front, spared, young, g_cfg.spare_young_below, 1);
            if (o >= 0 && o != v)
                snprintf(other, sizeof other, "slot%02d(oom_adj=%d adj_age_ms=%.0f)", o, g_slots[o].oom_adj, now - g_slots[o].t_adj);
        }
        ZLOGI("az-guard: fallback victim slot%02d (pid=%d oom_adj=%d age_ms=%.0f nice=%s) %s other=%s",
              v, g_slots[v].pid, g_slots[v].oom_adj, g_slots[v].t_used > 0 ? now - g_slots[v].t_used : -1.0,
              g_slots[v].nice, keeper ? "keeper" : "pool-full", other);
    }
    return v;
}

/* start_over: who would go now for a start at a full pool, without a line and without a mark: the pool's first choice, and who goes instead of it by
 * pages_last_ms, or of one under 900 by young_goes_ms. *only: that is a page or graphics program of a browser that runs, a program in use, or nobody. g_zmu held. */
int z_would_go_locked(double now, bool *only) {
    const bool az = g_cfg.appzygote != 0;
    const auto with = [&](bool (*p)(const char *)) {
        return az_pick_victim(g_slots, kNumSlots, ZUSED, -100000, false, az, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj, g_cfg.az_floor_adj, p, g_cfg.spare_noticed ? g_cfg.az_fg_adj : INT_MIN,
                              g_cfg.spare_noticed ? z_pool_spared : nullptr, g_cfg.spare_young_ms, g_cfg.spare_young_below, g_cfg.spare_front_ms);
    };
    const auto page = [&](int i) { return az && i >= 0 && az_near(az_whose(g_slots, kNumSlots, i, ZUSED, g_cfg.az_fg_adj)) > 0; };
    int v = with(is_protected_nice);
    if (page(v)) {
        const int o = az_instead_of_last(g_slots, kNumSlots, v, ZUSED, now, g_cfg.az_grace_ms, g_cfg.az_fg_adj, is_protected_nice, false, -100000, g_cfg.pages_last_ms > 0 ? g_cfg.pages_last_ms : AZ_JUST_MS);
        *only = o < 0;
        return o >= 0 && g_cfg.pages_last_ms > 0 ? o : v;      /* a start takes a young one at rest here already: nothing for young_goes_ms */
    }
    const int y = z_young_goes_locked(v, -100000, is_protected_nice, now, nullptr);
    if (y >= 0) v = y;
    *only = v < 0 || !g_slots[v].adj_known || g_slots[v].oom_adj < kCachedAppMinAdj;
    return v;
}

/* start_over: a start at a full pool. true: it has the word for a place above and looks again; waits and both are its own marks. false: it goes as without the switch. g_zmu held. */
bool z_start_over_locked(const char *nice, double now, bool *waits, bool *both) {
    if (!z_over_on()) return false;
    bool only = false;
    const int v = z_would_go_locked(now, &only);
    if (g_cfg.start_over == 1 && !only) return false;
    if (z_open_above_locked() <= 0) {
        if (!*both && z_over_bound() > g_cfg.places) ZLOGI("start_over: no place above %d is left for %s, taken %d, promised %d", g_cfg.places, nice, z_above_locked(), g_over.granted);
        *both = true;
        return false;
    }
    g_over.granted++;
    if (!*waits) g_over.waiting++;
    *waits = true;
    char who[220] = "none";
    if (v >= 0)
        snprintf(who, sizeof who, "slot%02d (pid=%d oom_adj=%d age_ms=%.0f adj_age_ms=%.0f nice=%s)", v, g_slots[v].pid, g_slots[v].oom_adj, now - g_slots[v].t_used,
                 g_slots[v].adj_known ? now - g_slots[v].t_adj : -1.0, g_slots[v].nice);
    ZLOGI("start_over: %s has a place above %d and ends nobody, left above: %d, processes=%d, only pages or nobody at rest=%d, would=%s", nice, g_cfg.places, z_open_above_locked(), z_held_locked(), only, who);
    pthread_cond_broadcast(&g_zcond);
    return true;
}

/* ro.rh.zb.confirm_ms: mark slot v, wait, and say whether it is still to be ended. g_zmu held, released while waiting.
 * A value that Android sends meanwhile is taken in as for every program in use (lmkd_note_proc_prio: the place stays
 * ZUSED until here). come() says that nobody has to be ended any more; it is asked at every wake-up and once more at the end.
 * false: Android raised it, a place came by itself, or the place is no longer this program's. */
bool z_confirm_locked(int v, const char *who, const std::function<bool()> &come) {
    if (g_cfg.confirm_ms <= 0) return true;
    const int pid = g_slots[v].pid, was = g_slots[v].oom_adj;
    const uint32_t seq = g_slots[v].seq;
    const bool keeper = strcmp(who, "keeper") == 0;
    char nice[sizeof g_slots[v].nice];
    memcpy(nice, g_slots[v].nice, sizeof nice);
    if (!keeper) g_slots[v].marked = true;
    /* The clock belongs to the program, not to the question: a start that left its question for a place and picks the same
     * program again waits only what is left, so a burst of starts does not wait in turns. */
    const double t0 = znow_ms();
    if (g_slots[v].ask_seq != seq || t0 - g_slots[v].t_left > 20.0) {
        /* What the lines print stays the first asker's while its question runs: a start that asked beside the keeper made the keeper's
         * 150 ms look like 64 in the log (28 Dec), and a low value that had come before it was lost there. Nobody waits by t_mark. */
        if (g_slots[v].ask_seq != seq) g_slots[v].asking = 0;
        if (g_slots[v].asking == 0) {
            g_slots[v].t_mark = t0;
            g_slots[v].m_adj = g_slots[v].m_low = was;
            g_slots[v].m_known = g_slots[v].adj_known;
            g_slots[v].m_words = g_words;
            g_slots[v].m_adj_n = g_slots[v].adj_n;
        }
        g_slots[v].t_ask = t0;
        g_slots[v].ask_seq = seq;
    }
    g_slots[v].asking++;
    const double until = g_slots[v].t_ask + g_cfg.confirm_ms;
    bool came = false;
    for (double left = until - t0; !(came = come()) && left > 0; left = until - znow_ms()) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        const long ns = ts.tv_nsec + static_cast<long>(std::min(left, 50.0) * 1e6);
        ts.tv_sec += ns / 1000000000;
        ts.tv_nsec = ns % 1000000000;
        pthread_cond_timedwait(&g_zcond, &g_zmu, &ts);
    }
    if (g_slots[v].state != ZUSED || g_slots[v].seq != seq || g_slots[v].pid != pid) return false;  /* gone by itself */
    g_slots[v].asking--;
    g_slots[v].t_left = znow_ms();
    if (keeper && g_slots[v].marked) return false;  /* a start asks about it by now: it is that start's */
    if (!keeper) g_slots[v].marked = false;
    const int adj = g_slots[v].oom_adj;
    came = came || come();
    const bool raised = adj < was && adj < kCachedAppMinAdj;
    /* value_ms: how long after the mark the value that stands now came, -1 when none came. The wait itself is always the whole time. */
    ZLOGI("confirm: %s %s slot%02d (pid=%d nice=%s) oom_adj %d -> %d after %.0f ms value_ms=%.0f", who, came ? "spares" : raised ? "keeps" : "ends",
          v, pid, nice, was, adj, znow_ms() - t0, g_slots[v].t_adj > g_slots[v].t_mark ? g_slots[v].t_adj - g_slots[v].t_mark : -1.0);
    return !came && !raised;
}

void *keeper_main(void *) {
    ZLOGI("keeper started: keep %d slots not in use, evict oom_adj >= %d", g_cfg.keeper, g_cfg.keeper_adj);
    pthread_mutex_lock(&g_zmu);
    for (;;) {
        int not_used = 0;
        for (int i = 0; i < g_cfg.places; i++) {
            int st = g_slots[i].state;
            if ((st == ZFREE || st == ZWARMING || st == ZWARM || st == ZEVICTING) && !g_slots[i].claim) not_used++;
        }
        not_used = z_less_above_locked(not_used);
        int victim = -1;
        double now = znow_ms();
        z_over_note_locked(now);
        bool hold = false;
        const int go = g_cfg.let_go && g_classpath_loaded && !z_busy_locked(now) ? z_let_go_pick_locked(now) : -1;
        if (go >= 0) {
            ZLOGI("let go: slot%02d (pid=%d oom_adj=%d uid=%d nice=%s) age_ms=%.0f", go, g_slots[go].pid, g_slots[go].oom_adj,
                  g_slots[go].uid, g_slots[go].nice, now - g_slots[go].t_used);
            g_let_gone.push_back({g_slots[go].nice, g_slots[go].uid, now, false});
            z_note_picked_locked(go);
            z_end_line_locked(go, "let-go", false, 0, "let-go");  /* never asked about */
            const int gone_pid = g_slots[go].pid;
            const unsigned gone_k = g_picked_next - 1;
            const double gone_t = znow_ms();
            z_evict_slot(go);
            z_gone_line_locked(go, gone_pid, gone_k, gone_t);
            pthread_cond_broadcast(&g_zcond);
            continue;
        }
        const int target = g_cfg.keeper + z_let_empty_locked(now);
        if (g_classpath_loaded && not_used < target) {
            if (z_keeper_waits_locked(now)) {
                g_n_keeper_skip_busy++;
                hold = true;
            } else if (g_cfg.keeper_rate_ms > 0 && now - g_last_keeper_evict_ms < g_cfg.keeper_rate_ms) {
                hold = true;
            }
        }
        if (!hold && g_classpath_loaded && not_used < target) {
            g_left.held = false;
            victim = z_pick_victim_locked(g_cfg.keeper_adj, true, not_used);
        }
        z_keeper_left_locked(not_used, target, victim, now);
        z_over_long_locked(now, hold, victim);
        const auto no_need = [&] {  /* enough places came by themselves (for a page with pages_free: that many), or a start is running */
            return z_not_used_locked() >= g_cfg.keeper + z_let_empty_locked(znow_ms()) || z_page_waits_locked(victim, z_not_used_locked()) || z_keeper_waits_locked(znow_ms());
        };
        if (victim >= 0 && !z_confirm_locked(victim, "keeper", no_need)) continue;  /* look again */
        if (victim >= 0) now = znow_ms();  /* the question may have waited */
        if (victim >= 0) {
            g_n_keeper_evict++;
            g_last_keeper_evict_ms = now;
            z_end_line_locked(victim, "keeper", true, -1, "");
            ZLOGI("keeper: evicting slot%02d (pid=%d oom_adj=%d nice=%s) not_used=%d target=%d adj_age_ms=%.0f",
                  victim, g_slots[victim].pid, g_slots[victim].oom_adj, g_slots[victim].nice, not_used, target,
                  g_slots[victim].adj_known ? znow_ms() - g_slots[victim].t_adj : -1.0);
            if (g_cfg.keeper_busy && z_busy_locked(now)) {
                ZLOGI("keeper_busy: pid=%d ends while the user is busy: start-in-front=%d finger=%d draws=%d fps=%.0f since_ms=%.0f", g_slots[victim].pid,
                      g_busy_start, g_busy_finger, g_busy_draws, g_fps, now - g_busy_since_ms);
            }
            if (g_cfg.keeper_bounce) {
                for (size_t i = 0; i < g_kb_evicted.size(); i++) {
                    if (g_kb_evicted[i].first == g_slots[victim].nice) {
                        g_kb_evicted.erase(g_kb_evicted.begin() + static_cast<long>(i));
                        break;
                    }
                }
                if (g_kb_evicted.size() >= kKbMax) g_kb_evicted.erase(g_kb_evicted.begin());
                g_kb_evicted.emplace_back(g_slots[victim].nice, now);
            }
            z_note_picked_locked(victim);
            const int gone_pid = g_slots[victim].pid;
            const unsigned gone_k = g_picked_next - 1;
            const double gone_t = znow_ms();
            z_evict_slot(victim);
            z_gone_line_locked(victim, gone_pid, gone_k, gone_t);
            pthread_cond_broadcast(&g_zcond);
            continue;
        }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 250000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&g_zcond, &g_zmu, &ts);
    }
    return nullptr;
}

std::string resolve_seapp_ctx(int uid, const std::string &seinfo, const std::string &nice) {
    int appid = uid % 100000;
    if (appid == 1000) return nice == "system_server" ? "u:r:system_server:s0" : "u:r:system_app:s0";
    if (appid == 1001) return "u:r:radio:s0";
    if (appid == 1002) return "u:r:bluetooth:s0";
    if (appid == 1073) return "u:r:network_stack:s0";
    if (appid == 1027) return "u:r:nfc:s0";
    if (appid == 1068) return "u:r:secure_element:s0";
    if (appid == 2000) return "u:r:shell:s0";
    if (appid >= 90000 && appid <= 99999) return "u:r:isolated_app:s0";
    if (nice == "com.google.android.permissioncontroller") return "u:r:permissioncontroller_app:s0";
    if (nice == "com.google.android.gms" || nice.rfind("com.google.android.gms.", 0) == 0 ||
        nice.rfind("com.google.android.gms:", 0) == 0 || nice == "com.google.android.gsf") {
        return "u:r:gmscore_app:s0";
    }
    if (nice.rfind("com.android.providers.media.module", 0) == 0 ||
        nice.rfind("com.google.android.providers.media.module", 0) == 0) {
        return "u:r:mediaprovider_app:s0";
    }
    if (seinfo.find("platform") != std::string::npos) return "u:r:platform_app:s0";
    if (seinfo.find("privapp") != std::string::npos ||
        nice == "com.android.systemui" || nice.find("setupwizard") != std::string::npos ||
        nice.find("nexuslauncher") != std::string::npos) {
        return "u:r:priv_app:s0";
    }
    return "u:r:untrusted_app:s0";
}

bool is_protected_nice(const char *nice);
/* refill_nice_bg never slows these: top/top-follow spawns, the protected processes (SystemUI, launcher, setup
 * wizard, phone, ...), the IME (the osk gate), and everything before the guest's boot_completed (boot gate). */
bool z_nice_exempt(const char *nice, bool top) {
    return top || !g_boot_completed || is_protected_nice(nice) || strncmp(nice, "com.android.systemui", 20) == 0 ||
           strncmp(nice, "com.google.android.inputmethod", 30) == 0 || z_sync_nice(nice);
}

bool is_protected_nice(const char *nice) {
    return strcmp(nice, "com.android.systemui") == 0 ||
           strcmp(nice, "com.android.networkstack.process") == 0 ||
           strcmp(nice, "com.android.phone") == 0 ||
           strcmp(nice, "com.android.se") == 0 ||
           strcmp(nice, "com.google.android.setupwizard") == 0 ||
           strcmp(nice, "com.google.android.desktop.setupwizard") == 0 ||
           strcmp(nice, "com.google.android.apps.nexuslauncher") == 0 ||
           strcmp(nice, "com.android.chrome") == 0;
}

/* Picks a slot for a spawn. Returns its index, or -1. *deferred_claim != 0 means the slot is still warming: the pid
 * may be answered now and the handoff happens when it is ready (ro.rh.zb.async). Without async this is the
 * tab-s9-port behaviour: take any warm slot (resources warmed first), evict a victim when the pool is full. */
/* top_follow_n decision (pure; test: tools/tab/probe-r12/test_zb_follow.cpp): an other-package spawn counts as
 * top-app when both switches are on, a top-app spawn happened, it was less than follow_s ago and fewer than n spawns
 * were promoted since. */
bool top_follow_other(int follow_s, int n, bool have_top, double since_top_ms, int *used) {
    if (follow_s <= 0 || n <= 0 || !have_top || since_top_ms < 0 || since_top_ms >= follow_s * 1000.0 || *used >= n)
        return false;
    ++*used;
    return true;
}

/* files_follow decision (pure; test: tools/tab/probe-r12/test_zb_files.cpp): true for a document provider that Files waits
 * for, the first time its name comes; last_top, last_user and since_ms are the last top-app spawn's. The refill then begins
 * earlier (files_quiet_ms). */
bool files_follow_provider(int follow_s, const char *last_top, int last_user, double since_ms, const char *name, int user,
                           unsigned *used) {
    static const char *const kProviders[] = {"com.android.externalstorage", "android.process.media",
                                             "com.android.virtualization.terminal", "com.google.android.apps.docs"};
    if (follow_s <= 0 || since_ms < 0 || since_ms >= follow_s * 1000.0 || user != last_user) return false;
    if (strcmp(last_top, "com.google.android.documentsui") != 0 && strcmp(last_top, "com.android.documentsui") != 0) return false;
    for (unsigned i = 0; i < sizeof kProviders / sizeof *kProviders; i++) {
        if (strcmp(name, kProviders[i]) != 0) continue;
        if (*used & (1u << i)) return false;
        *used |= 1u << i;
        return true;
    }
    return false;
}

/* stuck_ms: this place was to come and has no process yet after that long */
bool z_stuck_locked(int i, double now) {
    return g_cfg.stuck_ms > 0 && g_slots[i].state == ZWARMING && g_slots[i].pid <= 0 && now - g_slots[i].t_warm0 > g_cfg.stuck_ms;
}

constexpr int kServiceAdj = 500;  /* the guest's oom_adj of a background service; below it: visible or noticed by the user */
constexpr double kAcquireMaxMs = 6000;  /* a start that finds no slot for this long fails */

int acquire_slot(const char *nice_name, bool is_top, uint32_t *deferred_claim, int *warm_left_out, bool *waited,
                 int *pid_out,
                 bool promoted = false) {
    *deferred_claim = 0;
    *pid_out = -1;
    if (waited) *waited = false;
    const double t_enter = znow_ms();
    int kept = 0, asked = 0;  /* confirm_ms: programs this start picked and then left, questions it asked */
    pthread_mutex_lock(&g_zmu);
    int counted = 0;  /* 1 while this spawn is counted in g_claim_waiters */
    bool exempt = false;  /* counted in g_claim_waiters_exempt (refill_nice_bg) */
    bool give = false;  /* this background start may take a slot of the top reserve (see "pool full" below) */
    bool over = false, over_both = false;  /* start_over: it has the word for a place above; it found none left */
    auto uncount = [&] {
        z_over_leave_locked(&over);
        if (counted) {
            g_claim_waiters--;
            if (is_top) g_claim_waiters_top--;
            if (exempt) g_claim_waiters_exempt--;
            counted = 0;
        }
    };
    /* wait_under_way: ends of ours that are under way (the keeper's, those of other starts) count for the starts that wait, one for one. All
     * under g_zmu: a start is counted in g_claim_waiters before it asks, and its own end stands as ZEVICTING before the lock is let go, so
     * no two starts wait for the same place. */
    constexpr int kUnderWayTopMs = 50;
    int uw = 0, uw_slot = -1;  /* 0 has not waited, 1 waits, 2 has waited and picks */
    double uw_since = 0, uw_end = 0, uw_left = 0;
    auto under_way = [&] {
        const int most = g_cfg.wait_under_way;
        const double now = znow_ms(), limit = is_top ? std::min(kUnderWayTopMs, most) : most;
        if (most <= 0 || !counted || uw == 2 || (uw == 0 && now - t_enter + 3.0 * most >= kAcquireMaxMs)) return false;
        int n = 0, first = -1;
        for (int i = 0; i < g_cfg.places; i++) {
            if (g_slots[i].state != ZEVICTING || g_slots[i].claim || now - g_slots[i].t_end >= most) continue;
            n++;
            if (first < 0 || g_slots[i].t_end < g_slots[first].t_end) first = i;
        }
        const double gone = uw ? now - uw_since : 0;
        if (n > 0 && n >= g_claim_waiters && gone < limit) {
            if (uw == 0) {
                uw = 1;
                uw_since = now;
                uw_slot = first;
                uw_end = g_slots[first].t_end;
                ZLOGI("under way: %s waits for slot%02d under way since %.0f ms, ends under way %d, waiting starts %d, at most %.0f ms",
                      nice_name, first, now - uw_end, n, g_claim_waiters, limit);
            }
            uw_left = std::min(limit - gone, most - (now - g_slots[first].t_end));
            return true;
        }
        if (uw == 1) {
            uw = 2;
            const bool still = g_slots[uw_slot].state == ZEVICTING && g_slots[uw_slot].t_end == uw_end;
            ZLOGI("under way: %s waited %.0f ms, slot%02d %s, picks", nice_name, gone, uw_slot,
                  still ? "did not come" : "came and is another start's");
        }
        return false;
    };
    auto under_way_got = [&](int slot) {
        if (uw == 1) ZLOGI("under way: %s got slot%02d, came after %.0f ms", nice_name, slot, znow_ms() - uw_since);
    };
    double t_told = 0;
    /* by the clock: two starts that wait wake each other, so a count of wake-ups says nothing about the time */
    for (;;) {
        int warm_cnt = 0;
        for (int i = 0; i < kNumSlots; i++) {
            if (g_slots[i].state == ZWARM) warm_cnt++;
        }
        /* follow_earmark: the top app's child takes the kept slot first; background spawns never see it; another
         * top-like spawn takes it only when nothing else is left */
        const bool em = z_em_live_locked(znow_ms());
        const bool em_mine = em && g_em_slot >= 0 && z_em_child(nice_name);
        if (em && g_em_slot >= 0 && g_slots[g_em_slot].state == ZWARM) warm_cnt--;
        /* an app start that waits goes first: give takes only what is left beyond the waiting ones, of the slots at all and
         * of those that can be answered now */
        if (give && z_unclaimed_warm_locked(nullptr) <= g_claim_waiters_top) give = false;
        int ready = 0;
        for (int i = 0; give && i < kNumSlots; i++)
            if ((g_slots[i].state == ZWARM || g_slots[i].state == ZWARMING) && !g_slots[i].claim && g_slots[i].pid > 0 && !z_em_is(i)) ready++;
        const bool behind_top = give && ready <= g_claim_waiters_top;
        /* with reserve_yield a slot that boots already goes first: the start is answered as fast, and the warm ones stay
         * for the app in front */
        bool boots = false;
        for (int i = 0; give && i < kNumSlots; i++)
            if (g_slots[i].state == ZWARMING && !g_slots[i].claim && g_slots[i].pid > 0 && !z_em_is(i)) boots = true;
        bool may_take_warm = !g_cfg.async || is_top || (give && !boots && !behind_top) ||
                             warm_cnt > az_reserve_now(g_cfg.top_reserve, g_cfg.boot_reserve, g_boot_completed);
        bool may_claim = true;
        if (g_cfg.top_reserve_booting && !is_top && !give && g_boot_completed &&
            znow_ms() - g_last_top_ms >= g_cfg.quiet_after_top_ms) {
            int booting = 0;
            for (int i = 0; i < kNumSlots; i++)
                if (g_slots[i].state == ZWARMING && !g_slots[i].claim && !z_em_is(i)) booting++;
            may_claim = az_may_claim(warm_cnt, booting, g_cfg.top_reserve, znow_ms() - t_enter, 1000);
        }
        int picked = -1;
        if (em_mine && g_slots[g_em_slot].state == ZWARM) picked = g_em_slot;
        for (int pass = 0; pass < 2 && picked < 0 && may_take_warm; pass++) {
            /* pass 1 may take the follow_earmark slot: a real top-app spawn only. A top_follow_n promotion (another
             * package's spawn after a top-app start) may take the top-reserved warm slot but never the earmark kept
             * for the top app's own children. */
            if (pass == 1 && (!is_top || promoted)) break;
            for (int i = 0; i < kNumSlots && picked < 0; i++) {
                if (g_slots[i].state == ZWARM && g_slots[i].res_warmed && (pass == 1 || !z_em_is(i))) picked = i;
            }
            for (int i = 0; i < kNumSlots && picked < 0; i++) {
                if (g_slots[i].state == ZWARM && (pass == 1 || !z_em_is(i))) picked = i;
            }
        }
        const bool took_em = picked >= 0 && z_em_is(picked);
        if (took_em) {
            ZLOGI("follow_earmark: %s took slot%02d (warm)%s", nice_name, picked, em_mine ? "" : " - not its child");
            if (em_mine) g_n_em_used++;
            g_em_slot = -1;
        }
        if (picked >= 0 && em && g_em_pending && z_em_child(nice_name)) {  /* served before the pending one started */
            ZLOGI("follow_earmark: %s got slot%02d (warm) before the pending earmark, dropped", nice_name, picked);
            g_em_pending = false;
        }
        if (picked >= 0) {
            g_slots[picked].state = ZUSED;
            g_slots[picked].seq = g_zseq++;
            g_slots[picked].t_used = znow_ms();
            g_slots[picked].adj_known = false;
            snprintf(g_slots[picked].nice, sizeof g_slots[picked].nice, "%s", nice_name);
            /* warm_cnt left a warm earmark out: taking it leaves warm_cnt, taking another one warm_cnt - 1 */
            if (warm_left_out) *warm_left_out = std::max(0, took_em ? warm_cnt : warm_cnt - 1);
            *pid_out = g_slots[picked].pid;
            under_way_got(picked);
            uncount();
            pthread_cond_broadcast(&g_zcond);
            pthread_mutex_unlock(&g_zmu);
            return picked;
        }
        if (g_cfg.async && may_claim && !behind_top) {
            /* the warming slot that started first (it is ready first) and already has its pid; with bg_claim_newest a
             * background spawn takes the one that started last and leaves the older ones to a top start */
            int claim_idx = -1, oldest = -1;
            const bool newest = g_cfg.bg_claim_newest && !is_top;
            if (em_mine && g_slots[g_em_slot].state == ZWARMING && g_slots[g_em_slot].pid > 0) claim_idx = g_em_slot;
            for (int pass = 0; pass < 2 && claim_idx < 0; pass++) {
                if (pass == 1 && (!is_top || promoted)) break;  /* background spawns and top_follow_n promotions never claim the earmark */
                for (int i = 0; i < kNumSlots; i++) {
                    if (g_slots[i].state != ZWARMING || g_slots[i].claim || g_slots[i].pid <= 0) continue;
                    if (pass == 0 && z_em_is(i)) continue;
                    if (oldest < 0 || g_slots[i].t_warm0 < g_slots[oldest].t_warm0) oldest = i;
                    if (claim_idx < 0 || (newest ? g_slots[i].t_warm0 > g_slots[claim_idx].t_warm0
                                                 : g_slots[i].t_warm0 < g_slots[claim_idx].t_warm0)) claim_idx = i;
                }
            }
            if (claim_idx >= 0 && oldest >= 0 && claim_idx != oldest) g_n_bg_newest++;
            if (claim_idx >= 0 && z_em_is(claim_idx)) {
                ZLOGI("follow_earmark: %s claimed slot%02d (warming, %.0f ms in)%s", nice_name, claim_idx,
                      znow_ms() - g_slots[claim_idx].t_warm0, em_mine ? "" : " - not its child");
                if (em_mine) g_n_em_used++;
                g_em_slot = -1;
            }
            if (claim_idx >= 0 && em && g_em_pending && z_em_child(nice_name)) {
                ZLOGI("follow_earmark: %s claimed slot%02d before the pending earmark, dropped", nice_name, claim_idx);
                g_em_pending = false;
            }
            if (claim_idx >= 0) {
                g_slots[claim_idx].claim = g_zclaim++;
                g_slots[claim_idx].seq = g_zseq++;
                g_slots[claim_idx].t_used = znow_ms();
                g_slots[claim_idx].adj_known = false;
                g_slots[claim_idx].oom_adj = 0;
                snprintf(g_slots[claim_idx].nice, sizeof g_slots[claim_idx].nice, "%s", nice_name);
                *deferred_claim = g_slots[claim_idx].claim;
                if (warm_left_out) *warm_left_out = warm_cnt;
                *pid_out = g_slots[claim_idx].pid;
                under_way_got(claim_idx);
                uncount();
                pthread_cond_broadcast(&g_zcond);
                pthread_mutex_unlock(&g_zmu);
                return claim_idx;
            }
        }
        if (znow_ms() - t_enter >= kAcquireMaxMs) break;  /* only after a look at the slots: this thread may have had no turn */
        if (waited) *waited = true;
        if (g_cfg.async && !counted) {
            g_claim_waiters++;
            if (is_top) g_claim_waiters_top++;
            exempt = z_nice_exempt(nice_name, is_top);
            if (exempt) g_claim_waiters_exempt++;
            counted = 1;
        }
        for (int i = 0; i < kNumSlots; i++) {
            if (g_slots[i].state == ZUSED && g_slots[i].pid > 0 &&
                kill(g_slots[i].pid, 0) != 0 && errno == ESRCH) {
                ZLOGI("acquire reaping dead slot%02d pid=%d oom_adj=%s adj_age_ms=%.0f nice=%s", i, g_slots[i].pid,
                      (g_slots[i].adj_known ? std::to_string(g_slots[i].oom_adj) : std::string("?")).c_str(),
                      g_slots[i].adj_known ? znow_ms() - g_slots[i].t_adj : -1.0, g_slots[i].nice);
                z_evict_slot(i);
            }
        }
        bool any_free = z_place_free_locked(over), any_warming = false;
        for (int i = 0; i < kNumSlots; i++) {
            if (may_claim && g_slots[i].state == ZWARMING && !g_slots[i].claim && ((is_top && !promoted) || !z_em_is(i)) &&
                !z_stuck_locked(i, znow_ms())) any_warming = true;
        }
        const bool coming = !any_free && !any_warming && under_way();
        if (!any_free && !any_warming && !coming) {
            if (z_start_over_locked(nice_name, znow_ms(), &over, &over_both)) continue;
            int victim = z_pick_victim_locked(-100000, false);
            /* reserve_yield: with top_reserve=5 background starts ended a page of the browser (oom_adj 250) beside five
             * warm slots, and a running service (800) beside four warm ones and one that booted. The start takes a slot of
             * the reserve instead: a booting one whose process is there, else a warm one, else it waits until the process
             * of a booting one is there (about 0.3 s on the tablet). The place is filled again as soon as a slot is free:
             * the keeper ends cached processes for that, nothing else. With an empty reserve the victim ends as before. The price, in a replay
             * where nothing is ever cached (limit 500): 0 instead of 252 such ends, but the next app start finds no
             * reserve and waits 4.2 s instead of 0.5 s. */
            const int limit = g_cfg.reserve_yield == 1 ? kServiceAdj : g_cfg.reserve_yield;
            if (limit && victim >= 0 && !is_top && !give && g_slots[victim].oom_adj < limit) {
                int booting = 0;
                const int left = z_unclaimed_warm_locked(&booting);
                if (left > g_claim_waiters_top) {
                    ZLOGI("pool full: %s takes a reserved slot, the victim was slot%02d (oom_adj=%d nice=%s) free warm=%d "
                          "booting=%d", nice_name, victim, g_slots[victim].oom_adj, g_slots[victim].nice, left - booting,
                          booting);
                    give = true;
                    continue;
                }
                ZLOGI("pool full: no reserved slot is free for %s", nice_name);
            }
            /* confirm_ms: a start waits here, so it asks only while it has time to spare, leaves at most two programs and asks at
             * most four times (places that come and go to others would else keep it asking); then it ends as without the switch. */
            bool came = false;
            const auto place_came = [&] {  /* a warm place this start may take now, or what any_free and any_warming above say */
                int warm = 0;
                bool mine = false;  /* never the follow_earmark slot: the loop above must be able to take what is named here */
                for (int i = 0; i < kNumSlots; i++) {
                    if (g_slots[i].state != ZWARM) continue;
                    warm++;
                    if (!z_em_is(i)) mine = true;
                }
                if (z_em_live_locked(znow_ms()) && g_em_slot >= 0 && g_slots[g_em_slot].state == ZWARM) warm--;
                if (mine && (!g_cfg.async || is_top || warm > az_reserve_now(g_cfg.top_reserve, g_cfg.boot_reserve, g_boot_completed)))
                    return came = true;
                if (z_place_free_locked(over) || (g_cfg.start_over == 2 && z_open_above_locked() > 0)) return came = true;
                for (int i = 0; i < kNumSlots; i++) {
                    if (may_claim && g_slots[i].state == ZWARMING && !g_slots[i].claim && ((is_top && !promoted) || !z_em_is(i)) &&
                        !z_stuck_locked(i, znow_ms())) return came = true;
                }
                return false;
            };
            const char *by = is_top ? "pool-full-top" : "pool-full", *noq = "";
            bool questioned = false;
            if (victim >= 0) {
                if (g_cfg.confirm_ms > 0 && !g_cfg.confirm_starts) noq = "start";
                else if (kept >= 2) noq = "kept2";
                else if (asked++ >= 4) noq = "asked4";
                else if (znow_ms() - t_enter + 3.0 * g_cfg.confirm_ms >= kAcquireMaxMs) noq = "time";
                else {
                    questioned = true;
                    if (!z_confirm_locked(victim, by, place_came)) {
                        if (!came) kept++;
                        continue;
                    }
                }
            }
            if (victim >= 0) {
                for (int i = 0; g_cfg.stuck_ms && i < kNumSlots; i++)
                    if (z_stuck_locked(i, znow_ms()))
                        ZLOGI("pool full: slot%02d has no process after %.0f ms, another place is ended", i,
                              znow_ms() - g_slots[i].t_warm0);
                z_end_line_locked(victim, by, questioned, g_cfg.confirm_ms > 0 ? std::min(asked, 4) : 0, noq);
                ZLOGI("pool full: evicting slot%02d (pid=%d oom_adj=%d nice=%s) adj_age_ms=%.0f",
                      victim, g_slots[victim].pid, g_slots[victim].oom_adj, g_slots[victim].nice,
                      g_slots[victim].adj_known ? znow_ms() - g_slots[victim].t_adj : -1.0);
                z_note_picked_locked(victim);
                const int gone_pid = g_slots[victim].pid;
                const unsigned gone_k = g_picked_next - 1;
                const double gone_t = znow_ms();
                z_evict_slot(victim);
                z_gone_line_locked(victim, gone_pid, gone_k, gone_t);
            }
        }
        if (znow_ms() - t_told >= 50) {  /* not at every wake-up: another start that waits would answer with its own */
            pthread_cond_broadcast(&g_zcond);
            t_told = znow_ms();
        }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += coming ? static_cast<long>(std::clamp(uw_left, 1.0, 50.0) * 1e6) : 50000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&g_zcond, &g_zmu, &ts);
    }
    uncount();
    pthread_mutex_unlock(&g_zmu);
    return -1;
}

/* Spawn packet exchange with a ready SlotLauncher: send the identity and argv, wait for GO, register the binder
 * identity, release it with OK. */
extern "C" void rh_sched_handoff(int pid);

bool z_handoff(int slot_idx, int spid, int uid, const std::string &ctx, const std::string &pkt, bool top,
               double *t_go_out, double *t_reg_out) {
    __atomic_add_fetch(&g_bi_handoffs, 1, __ATOMIC_SEQ_CST);
    char zsock[192];
    snprintf(zsock, sizeof zsock, "%s.zslot.slot%02d", g_pkg_name, slot_idx);
    int zk = z_connect_abs(zsock);
    bool launched = false;
    *t_go_out = *t_reg_out = znow_ms();
    if (zk < 0) return false;
    if (z_write_exact(zk, pkt.data(), pkt.size()) == 0) {
        std::string go;
        launched = z_read_line(zk, &go) && go == "GO";
    }
    *t_go_out = znow_ms();
    if (launched) {
        rh_sched_handoff(spid);   // off-the-way prewarm placement ends here (slot_jni.cpp)
        binder_register_all(g_zbf, spid, static_cast<uint32_t>(uid), ctx.c_str());
        /* SlotLauncher waits for OK before it enters the app: undo the prewarm placement first */
        pthread_mutex_lock(&g_zmu);
        int pwn = g_slots[slot_idx].pw_nice;
        pthread_mutex_unlock(&g_zmu);
        if (pwn > 0) (void)z_refill_boost(spid, pwn, &g_n_rn_ok, "before-ok", slot_idx);
        if (g_cfg.prewarm_low) {
            int moved = z_restore_slot(spid, top);
            pthread_mutex_lock(&g_zmu);
            g_n_restore++;
            g_n_threads_restored += static_cast<unsigned long>(moved);
            pthread_mutex_unlock(&g_zmu);
        }
        (void)z_write_exact(zk, "OK\n", 3);
    }
    *t_reg_out = znow_ms();
    close(zk);
    return launched;
}

struct deferred_job {
    int idx;
    uint32_t claim;
    int pid;
    int uid;
    bool top;
    std::string ctx, pkt, nice;
    double t_reply;
    bool sync;  /* sync_pkgs: runs in the request (z_deferred_handoff), the pid goes back after it */
};

/* Waits for the claimed slot, then hands it off. Deletes j. True when the guest process holds its identity. */
bool z_deferred_handoff(deferred_job *j, double *t_go_out, double *t_reg_out) {
    pthread_mutex_lock(&g_zmu);
    if (g_slots[j->idx].claim == j->claim && g_slots[j->idx].pid == j->pid) {
        /* a top / top-follow claim never waits on a park, nor SystemUI, the launcher, the setup wizard, the IME */
        bool exempt = j->top || j->sync || is_protected_nice(j->nice.c_str()) ||
                      strncmp(j->nice.c_str(), "com.android.systemui", 20) == 0 ||
                      strncmp(j->nice.c_str(), "com.google.android.inputmethod", 30) == 0;
        g_slots[j->idx].claim_top = exempt;
        if (g_slots[j->idx].parked) {
            if (exempt) g_n_park_claim_top++; else g_n_park_claim_bg++;
            if (exempt) z_unpark_locked(j->idx, &g_n_res_top);
        }
    }
    /* refill_nice_bg: a background claim keeps the slot at the nice until this time (0: boost now) */
    double hold_until = (g_cfg.refill_nice_bg && !z_nice_exempt(j->nice.c_str(), j->top))
                            ? j->t_reply + g_cfg.refill_nice_bg_ms : 0;
    int pwn0 = (g_slots[j->idx].claim == j->claim && g_slots[j->idx].pid == j->pid) ? g_slots[j->idx].pw_nice : 0;
    if (pwn0 > 0 && hold_until == 0) {  /* refill_nice: the claim's boost (handle_zygote_client leaves it here) */
        pthread_mutex_unlock(&g_zmu);
        (void)z_refill_boost(j->pid, pwn0, &g_n_rn_claim, "claim", j->idx);
        pthread_mutex_lock(&g_zmu);
    }
    const bool front = g_cfg.slot_nice0 && z_nice_exempt(j->nice.c_str(), j->top);  /* a background start: at the end */
    double deadline = znow_ms() + 60000.0;
    while (g_slots[j->idx].claim == j->claim && g_slots[j->idx].state == ZWARMING && znow_ms() < deadline) {
        if (front) {  /* every wake: the guest thread sets its own nice after the pid is out */
            pthread_mutex_unlock(&g_zmu);
            z_slot_nice(j->pid, true, j->nice.c_str());
            pthread_mutex_lock(&g_zmu);
            if (g_slots[j->idx].claim != j->claim || g_slots[j->idx].state != ZWARMING) break;
        }
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 100000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&g_zcond, &g_zmu, &ts);
        z_park_resume_locked();  /* the claim + bg_park_max_ms deadline */
        /* refill_nice: a claimed slot warms at full speed. Rescan on every wake: the guest thread may set its nice
         * after the claim's pass (the pid is published first), and threads cloned during a pass inherit it. */
        int pwn = (g_slots[j->idx].claim == j->claim && g_slots[j->idx].pid == j->pid) ? g_slots[j->idx].pw_nice : 0;
        /* background hold still running (nobody waits for a slot) */
        if (pwn > 0 && hold_until > 0 && znow_ms() < hold_until && g_claim_waiters == 0) pwn = 0;
        if (pwn > 0) {
            bool hold_end = hold_until > 0;
            hold_until = 0;
            pthread_mutex_unlock(&g_zmu);
            (void)z_refill_boost(j->pid, pwn, hold_end ? &g_n_rn_bghold : &g_n_rn_rescan, hold_end ? "bg-hold" : "warming",
                                 j->idx);
            pthread_mutex_lock(&g_zmu);
        }
    }
    bool ready = g_slots[j->idx].claim == j->claim && g_slots[j->idx].state == ZHANDOFF &&
                 g_slots[j->idx].pid == j->pid;
    if (!ready) {
        g_n_deferred_fail++;
        ZLOGE("deferred handoff failed nice=%s slot=slot%02d pid=%d state=%d (slot lost while warming; the guest "
              "never sees this pid attach)", j->nice.c_str(), j->idx, j->pid, g_slots[j->idx].state);
        if (g_slots[j->idx].claim == j->claim &&
            (g_slots[j->idx].state == ZWARMING || g_slots[j->idx].state == ZHANDOFF)) {
            z_evict_slot(j->idx);
        }
        pthread_cond_broadcast(&g_zcond);
        pthread_mutex_unlock(&g_zmu);
        delete j;
        return false;
    }
    pthread_mutex_unlock(&g_zmu);
    z_slot_nice(j->pid, z_nice_exempt(j->nice.c_str(), j->top), j->nice.c_str());
    double t_ready = znow_ms();
    double t_go = t_ready, t_reg = t_ready;
    bool launched = z_handoff(j->idx, j->pid, j->uid, j->ctx, j->pkt, j->top, &t_go, &t_reg);
    pthread_mutex_lock(&g_zmu);
    /* an eviction may have started meanwhile (lmkd PROCREMOVE): then the slot is ZEVICTING and belongs to the evictor */
    if (g_slots[j->idx].claim == j->claim && g_slots[j->idx].state == ZHANDOFF) {
        g_slots[j->idx].claim = 0;
        if (launched) {
            g_slots[j->idx].state = ZUSED;
            g_slots[j->idx].t_used = znow_ms();  /* the guest process exists from here: the grace starts again */
        } else {
            g_n_deferred_fail++;
            z_evict_slot(j->idx);
        }
    }
    pthread_cond_broadcast(&g_zcond);
    pthread_mutex_unlock(&g_zmu);
    ZLOGI("handoff nice=%s slot=slot%02d pid=%d top=%d ok=%d ready_after_reply_ms=%.2f ipc_go_ms=%.2f "
          "binder_reg_ms=%.2f%s",
          j->nice.c_str(), j->idx, j->pid, j->top ? 1 : 0, launched ? 1 : 0, t_ready - j->t_reply, t_go - t_ready,
          t_reg - t_go, j->sync ? " sync=1" : "");
    if (t_go_out) *t_go_out = t_go;
    if (t_reg_out) *t_reg_out = t_reg;
    delete j;
    return launched;
}

void *deferred_handoff_main(void *vp) {
    (void)z_deferred_handoff(static_cast<deferred_job *>(vp), nullptr, nullptr);
    return nullptr;
}

void *zygote_accept_thread(void *vp);

void handle_zygote_client(int cfd) {
    for (;;) {
        std::string hdr;
        if (!z_read_line(cfd, &hdr)) break;
        int argc = atoi(hdr.c_str());
        if (argc <= 0 || argc > 512) break;
        std::vector<std::string> args(static_cast<size_t>(argc));
        bool ok = true;
        for (int i = 0; i < argc; i++) {
            if (!z_read_line(cfd, &args[i])) { ok = false; break; }
        }
        if (!ok) break;

        if (argc == 1 && args[0] == "--query-abi-list") {
            const char abi[] = "arm64-v8a";
            uint32_t nlen = htonl(sizeof(abi) - 1);
            (void)z_write_exact(cfd, &nlen, 4);
            (void)z_write_exact(cfd, abi, sizeof(abi) - 1);
            continue;
        }
        if (argc == 1 && args[0] == "--get-pid") {
            uint32_t npid = htonl(static_cast<uint32_t>(getpid()));
            (void)z_write_exact(cfd, &npid, 4);
            continue;
        }
        bool is_ctrl = false;
        for (const auto &a : args) {
            if (a == "--boot-completed") {
                pthread_mutex_lock(&g_zmu);
                if (!g_boot_completed) {
                    g_boot_completed = 1;
                    g_boot_done_ms = znow_ms();
                    ZLOGI("boot-completed received: scaling warm target %d -> %d (workers=%d)",
                          g_target_warm_boot, g_target_warm_postboot, g_cfg.post_conc);
                }
                pthread_cond_broadcast(&g_zcond);
                pthread_mutex_unlock(&g_zmu);
                uint32_t zero = 0;
                (void)z_write_exact(cfd, &zero, 4);
                is_ctrl = true;
                break;
            }
            if (a == "--preload-default" ||
                a.rfind("--api-denylist-exemptions", 0) == 0 ||
                a.rfind("--set-api-denylist-exemptions", 0) == 0 ||
                a.rfind("--hidden-api-log-sampling-rate", 0) == 0 ||
                a.rfind("--hidden-api-statslog-sampling-rate", 0) == 0 ||
                a.rfind("--preload-package", 0) == 0 ||
                a.rfind("--preload-app", 0) == 0 ||
                a.rfind("--usap-pool-enabled", 0) == 0) {
                uint32_t zero = 0;
                (void)z_write_exact(cfd, &zero, 4);
                is_ctrl = true;
                break;
            }
        }
        if (is_ctrl) continue;

        double t0 = znow_ms();
        int uid = 0, gid = 0, target_sdk = 36;
        std::string gids, nice_name, seinfo, child_sock;
        bool start_child_zygote = false;
        bool is_top = false;
        std::vector<std::string> rem;
        for (int i = 0; i < argc; i++) {
            const std::string &a = args[i];
            if (a.rfind("--setuid=", 0) == 0) uid = atoi(a.c_str() + 9);
            else if (a.rfind("--setgid=", 0) == 0) gid = atoi(a.c_str() + 9);
            else if (a.rfind("--setgroups=", 0) == 0) gids = a.substr(12);
            else if (a.rfind("--nice-name=", 0) == 0) nice_name = a.substr(12);
            else if (a.rfind("--seinfo=", 0) == 0) seinfo = a.substr(9);
            else if (a.rfind("--target-sdk-version=", 0) == 0) target_sdk = atoi(a.c_str() + 21);
            else if (a == "--start-child-zygote") start_child_zygote = true;
            else if (a == "--is-top-app") is_top = true;
            else if (a.rfind("--zygote-socket=", 0) == 0) child_sock = a.substr(16);
            else if (a == "--invoke-with" && i + 1 < argc) i++;
            else if (a.rfind("--", 0) != 0) {
                for (int j = i; j < argc; j++) rem.push_back(args[j]);
                break;
            }
        }
        if (start_child_zygote && child_sock.empty()) {
            for (const auto &r : rem) {
                if (r.rfind("--zygote-socket=", 0) == 0) {
                    child_sock = r.substr(16);
                    break;
                }
            }
        }
        if (start_child_zygote && !child_sock.empty()) {
            char spath[640];
            snprintf(spath, sizeof spath, "%s/dev/socket/%s", g_zrootfs, child_sock.c_str());
            unlink(spath);
            int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
            struct sockaddr_un sa = {};
            sa.sun_family = AF_UNIX;
            snprintf(sa.sun_path, sizeof sa.sun_path, "%s", spath);
            int fs_ok = 0, abs_ok = 0;
            if (ls >= 0 && bind(ls, reinterpret_cast<struct sockaddr *>(&sa), sizeof sa) == 0 && listen(ls, 64) == 0) {
                fs_ok = 1;
                chmod(spath, 0666);
                pthread_t th;
                pthread_attr_t attr;
                pthread_attr_init(&attr);
                pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
                pthread_create(&th, &attr, zygote_accept_thread, reinterpret_cast<void *>(static_cast<intptr_t>(ls)));
                pthread_attr_destroy(&attr);
            } else if (ls >= 0) {
                close(ls);
            }
            if (child_sock.size() < sizeof sa.sun_path - 1) {
                int labs = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
                struct sockaddr_un sa_abs = {};
                sa_abs.sun_family = AF_UNIX;
                sa_abs.sun_path[0] = '\0';
                memcpy(sa_abs.sun_path + 1, child_sock.data(), child_sock.size());
                socklen_t alen = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + child_sock.size());
                if (labs >= 0 && bind(labs, reinterpret_cast<struct sockaddr *>(&sa_abs), alen) == 0 && listen(labs, 64) == 0) {
                    abs_ok = 1;
                    pthread_t th;
                    pthread_attr_t attr;
                    pthread_attr_init(&attr);
                    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
                    pthread_create(&th, &attr, zygote_accept_thread, reinterpret_cast<void *>(static_cast<intptr_t>(labs)));
                    pthread_attr_destroy(&attr);
                } else if (labs >= 0) {
                    close(labs);
                }
            }
            ZLOGI("child-zygote sock=%s fs_ok=%d abs_ok=%d pid=%d", child_sock.c_str(), fs_ok, abs_ok, getpid());
            uint32_t npid = htonl(static_cast<uint32_t>(getpid()));
            uint8_t wrap = 0;
            (void)z_write_exact(cfd, &npid, 4);
            (void)z_write_exact(cfd, &wrap, 1);
            continue;
        }

        if (rem.empty()) {
            ZLOGI("ctrl cmd (no class) argc=%d a0=%s -> 0", argc, args[0].c_str());
            uint32_t zero = 0;
            (void)z_write_exact(cfd, &zero, 4);
            continue;
        }
        if (nice_name.empty() && !rem.empty()) nice_name = rem[0];
        if (is_top && uid >= 100000 && g_cfg.bg_park_user_gate) {
            pthread_mutex_lock(&g_zmu);
            if (!g_user_top_seen) {
                g_user_top_seen = 1;
                ZLOGI("bg_park user gate: %s uid=%d is the first top-app start of user %d (boot_completed=%d)",
                      nice_name.c_str(), uid, uid / 100000, g_boot_completed);
            }
            pthread_mutex_unlock(&g_zmu);
        }
        bool top_like = is_top;
        bool promoted = false;   /* top_follow_n, files_follow: top-like for the reserve, never for the follow_earmark slot */
        if (is_top && g_cfg.fg_nice_clamp) {
            pthread_mutex_lock(&g_zmu);
            g_front_pkg = nice_name.substr(0, nice_name.find(':'));
            pthread_mutex_unlock(&g_zmu);
        }
        if (g_cfg.top_follow > 0 || g_cfg.quiet || g_cfg.files_follow > 0) {
            pthread_mutex_lock(&g_zmu);
            if (is_top) {
                g_last_top_pkg = nice_name.substr(0, nice_name.find(':'));
                g_last_top_ms = t0;
                if (nice_name == "com.google.android.apps.nexuslauncher") g_home_ms = t0;
                g_top_follow_used = 0;
                g_last_top_user = uid / 100000;
                g_files_used = 0;
            } else if (g_cfg.top_follow > 0 && !g_last_top_pkg.empty() &&
                       t0 - g_last_top_ms < g_cfg.top_follow * 1000.0 &&
                       nice_name.rfind(g_last_top_pkg + ":", 0) == 0) {
                top_like = true;
            } else if (files_follow_provider(g_cfg.files_follow, g_last_top_pkg.c_str(), g_last_top_user,
                                             t0 - g_last_top_ms, nice_name.c_str(), uid / 100000, &g_files_used)) {
                top_like = true;
                promoted = true;
                ZLOGI("files_follow: %s counts as top-app, %.0f ms after %s", nice_name.c_str(), t0 - g_last_top_ms,
                      g_last_top_pkg.c_str());
            } else if (top_follow_other(g_cfg.top_follow, g_cfg.top_follow_n, !g_last_top_pkg.empty(),
                                        t0 - g_last_top_ms, &g_top_follow_used)) {
                top_like = true;
                promoted = true;
                ZLOGI("top_follow_n: %s counts as top-app (%d/%d, %.0f ms after %s)", nice_name.c_str(),
                      g_top_follow_used, g_cfg.top_follow_n, t0 - g_last_top_ms, g_last_top_pkg.c_str());
            }
            pthread_mutex_unlock(&g_zmu);
        }
        if (g_cfg.front_child && !top_like) {
            pthread_mutex_lock(&g_zmu);
            top_like = az_front_child(g_slots, kNumSlots, ZUSED, g_cfg.az_fg_adj, nice_name.c_str());
            pthread_mutex_unlock(&g_zmu);
        }
        int warm_left = 0;
        uint32_t claim = 0;
        bool waited = false;
        int spid = -1;
        /* sync_pkgs: a listed name asks for a slot as a top-app start does (it may take the top_reserve warm slot,
         * claims the oldest warming one, counts as a top waiter), as without async it would take any warm slot;
         * top_like itself (log, handoff, follow_earmark) is unchanged */
        const bool listed = g_cfg.async && z_sync_nice(nice_name.c_str());
        /* like a top_follow_n promotion, a sync_pkgs spawn may take the reserve but never the follow_earmark slot */
        int slot_idx = acquire_slot(nice_name.c_str(), top_like || listed, &claim, &warm_left, &waited, &spid,
                                    promoted || (listed && !top_like));
        double t_acq = znow_ms();
        if (g_cfg.follow_earmark && is_top && slot_idx >= 0 && spid > 0 &&
            z_em_pkg_ok(nice_name.substr(0, nice_name.find(':')))) {
            pthread_mutex_lock(&g_zmu);
            int b = z_em_set_locked(nice_name.substr(0, nice_name.find(':')), t_acq);
            int bpid = b >= 0 ? g_slots[b].pid : 0, bn = b >= 0 ? g_slots[b].pw_nice : 0;
            pthread_mutex_unlock(&g_zmu);
            if (bpid > 0) (void)z_refill_boost(bpid, bn, &g_n_rn_claim, "earmark", b);
        }
        if (is_top && slot_idx >= 0 && spid > 0 && !g_comp_pkgs.empty())
            z_comp_open(nice_name.substr(0, nice_name.find(':')));
        if (slot_idx < 0 || spid <= 0) {
            if (slot_idx >= 0) {  /* a slot without a pid can not be answered: give it back */
                pthread_mutex_lock(&g_zmu);
                if (claim ? g_slots[slot_idx].claim == claim : g_slots[slot_idx].state == ZUSED) z_evict_slot(slot_idx);
                pthread_mutex_unlock(&g_zmu);
            }
            ZLOGE("no slot available for %s uid=%d", nice_name.c_str(), uid);
            uint32_t fail = htonl(static_cast<uint32_t>(-1));
            uint8_t wrap = 0;
            (void)z_write_exact(cfd, &fail, 4);
            (void)z_write_exact(cfd, &wrap, 1);
            continue;
        }
        pthread_mutex_lock(&g_zmu);
        g_slots[slot_idx].uid = uid;
        if (is_top) g_fg_user = uid / 100000;
        if (g_cfg.keeper_bounce) (void)z_kb_note_spawn_locked(nice_name, uid, t_acq);
        if (g_cfg.let_go) z_let_note_spawn_locked(nice_name, uid, znow_ms());
        const bool sync = claim && listed;
        if (sync) g_n_spawn_sync++;
        else if (claim) g_n_spawn_deferred++;
        else if (waited) g_n_spawn_waited++;
        else g_n_spawn_warm++;
        int claim_pwn = g_slots[slot_idx].pw_nice;
        pthread_mutex_unlock(&g_zmu);
        /* refill_nice: someone waits for this slot now (top-app or not): full speed from the claim on, before the
         * spawn packet. A deferred claim does it first thing in its handoff thread: the pid reply does not wait. */
        if (claim_pwn > 0 && !claim && (!g_cfg.refill_nice_bg || z_nice_exempt(nice_name.c_str(), top_like)))
            (void)z_refill_boost(spid, claim_pwn, &g_n_rn_claim, "claim", slot_idx);
        if (!claim) z_slot_nice(spid, z_nice_exempt(nice_name.c_str(), top_like), nice_name.c_str());
        std::string ctx = resolve_seapp_ctx(uid, seinfo, nice_name);
        std::string pkt = "UID " + std::to_string(uid) + "\n"
            + "GID " + std::to_string(gid) + "\n"
            + "GIDS " + gids + "\n"
            + "NICENAME " + nice_name + "\n"
            + "TARGETSDK " + std::to_string(target_sdk) + "\n";
        for (const auto &r : rem) pkt += "ARG " + r + "\n";
        pkt += "END\n";

        bool launched = false;
        double t_go = t_acq;
        double t_reg = t_acq;
        const char *mode = waited ? "waited" : "warm";
        if (claim) {
            /* Answer the pid now, like a zygote fork reply; the slot attaches to the guest AMS when it is warm. */
            mode = sync ? "sync" : "deferred";
            deferred_job *j = new deferred_job{slot_idx, claim, spid, uid, top_like, ctx, pkt, nice_name, 0.0, sync};
            if ((top_like || sync) && g_cfg.prewarm_low) {  /* someone is waiting for this one: full speed now */
                (void)z_restore_slot(spid, true);
                pthread_mutex_lock(&g_zmu);
                g_n_boost++;
                pthread_mutex_unlock(&g_zmu);
            }
            j->t_reply = znow_ms();
            if (sync) {
                /* sync_pkgs: wait here; the pid goes back after the handoff (a failed one answers -1, as a warm spawn) */
                launched = z_deferred_handoff(j, &t_go, &t_reg);
            } else {
                pthread_t th;
                pthread_attr_t attr;
                pthread_attr_init(&attr);
                pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
                launched = pthread_create(&th, &attr, deferred_handoff_main, j) == 0;
                pthread_attr_destroy(&attr);
                if (!launched) {
                    delete j;
                    pthread_mutex_lock(&g_zmu);
                    if (g_slots[slot_idx].claim == claim) z_evict_slot(slot_idx);
                    pthread_mutex_unlock(&g_zmu);
                }
                t_go = t_reg = znow_ms();
            }
        } else {
            launched = z_handoff(slot_idx, spid, uid, ctx, pkt, top_like, &t_go, &t_reg);
        }
        double dt = t_reg - t0;
        ZLOGI("spawned nice=%s uid=%d slot=slot%02d pid=%d ctx=%s ok=%d latency_ms=%.2f acquire_ms=%.2f ipc_go_ms=%.2f binder_reg_ms=%.2f warm_left=%d top=%d mode=%s",
              nice_name.c_str(), uid, slot_idx, spid, ctx.c_str(), launched ? 1 : 0,
              dt, t_acq - t0, t_go - t_acq, t_reg - t_go, warm_left, is_top ? 1 : (top_like ? 2 : 0), mode);
        if (g_cfg.sched_fg_family || g_cfg.fg_nice_clamp) {  /* a new front process is listed before its threads start */
            pthread_mutex_lock(&g_zmu);
            z_fgfam_publish_locked();
            pthread_mutex_unlock(&g_zmu);
        }
        uint32_t npid = htonl(launched ? static_cast<uint32_t>(spid) : static_cast<uint32_t>(-1));
        uint8_t wrap = 0;
        if (z_write_exact(cfd, &npid, 4) != 0 || z_write_exact(cfd, &wrap, 1) != 0) break;
    }
    close(cfd);
}

void *zygote_client_trampoline(void *vp) {
    handle_zygote_client(static_cast<int>(reinterpret_cast<intptr_t>(vp)));
    return nullptr;
}

void *zygote_accept_thread(void *vp) {
    int ls = static_cast<int>(reinterpret_cast<intptr_t>(vp));
    const uid_t self_uid = getuid();
    for (;;) {
        int c = accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (peer_uid(c) != self_uid || !zygote_peer_allowed(c)) {  /* host uid is shared; the broker identity allowlists system_server */
            close(c);
            continue;
        }
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &attr, zygote_client_trampoline, reinterpret_cast<void *>(static_cast<intptr_t>(c))) != 0)
            close(c);
        pthread_attr_destroy(&attr);
    }
    close(ls);
    return nullptr;
}

/* ro.rh.sched_fg_family: recompute the front app's child pids and rewrite the guest file when they
 * changed (tmp + rename: the shim never reads half a file). Called with g_zmu held; the write happens unlocked. */
std::string g_fgfam_last = "-", g_fgfront_last = "-";
unsigned long g_n_fgfam_writes = 0;
/* Rewrites <root>/data/rh/<name> when body changed (tmp + rename). Called with g_zmu held; writes unlocked. */
/* Each publish gets a sequence number under g_zmu and writes its own tmp file unlocked; the rename happens only if no
 * later publish of the same file was renamed first (g_zpub_mu), so an older body can never replace a newer one. A
 * failed or skipped write forgets the in-memory copy, so the next publish writes again. */
uint64_t g_zpub_seq = 0;  /* g_zmu */
pthread_mutex_t g_zpub_mu = PTHREAD_MUTEX_INITIALIZER;
uint64_t g_zpub_done_family = 0, g_zpub_done_front = 0, g_zpub_done_other = 0;  /* g_zpub_mu */
void z_publish_pids_locked(const char *name, std::string &last, const int *pids, int k) {
    std::string body;
    for (int i = 0; i < k; i++) body += std::to_string(pids[i]) + "\n";
    if (body == last) return;
    last = body;
    g_n_fgfam_writes++;
    const uint64_t seq = ++g_zpub_seq;
    std::string path = std::string(g_zrootfs) + "/data/rh/" + name;
    pthread_mutex_unlock(&g_zmu);
    std::string tmp = path + ".tmp." + std::to_string(seq);
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    bool ok = fd >= 0 && (body.empty() || write(fd, body.data(), body.size()) == static_cast<ssize_t>(body.size()));
    if (fd >= 0) close(fd);
    bool stale = false;
    pthread_mutex_lock(&g_zpub_mu);
    uint64_t &done = strcmp(name, "fg-family") == 0 ? g_zpub_done_family
                   : strcmp(name, "fg-front") == 0 ? g_zpub_done_front : g_zpub_done_other;
    if (ok && seq > done) {
        ok = rename(tmp.c_str(), path.c_str()) == 0;
        if (ok) done = seq;
    } else {
        stale = ok;  /* a later body is already in place */
    }
    pthread_mutex_unlock(&g_zpub_mu);
    if (!ok || stale) unlink(tmp.c_str());
    std::string shown = body.substr(0, 120);
    for (char &ch : shown) if (ch == '\n') ch = ' ';
    ZLOGI("%s: %d pid(s)%s %s", name, k, ok ? (stale ? " (superseded)" : "") : " WRITE FAILED", shown.c_str());
    pthread_mutex_lock(&g_zmu);
    if (!ok && last == body) last = "-";  /* not on disk: the next publish writes again */
}

/* ro.rh.sched_fg_family / ro.rh.fg_nice_clamp: recompute the front app's processes and publish them for
 * the guest shim (fg-family: its children; fg-front: main + children). Called with g_zmu held. */
void z_fgfam_publish_locked() {
    if (!g_zrootfs[0]) return;
    int pids[kNumSlots];
    if (g_cfg.sched_fg_family) {
        int k = az_fg_family(g_slots, kNumSlots, ZUSED, g_cfg.az_fg_adj, pids, kNumSlots);
        if (!g_comp_pkgs.empty() && znow_ms() < g_comp_until) {  /* fg_companions window: main + ":x" processes */
            for (int i = 0; i < kNumSlots && k < kNumSlots; i++) {
                if (g_slots[i].state != ZUSED || g_slots[i].pid <= 0) continue;
                std::string n(g_slots[i].nice);
                if (!z_csv_has(g_comp_pkgs, n.substr(0, n.find(':')))) continue;
                bool dup = false;
                for (int j = 0; j < k && !dup; j++) dup = pids[j] == g_slots[i].pid;
                if (!dup) pids[k++] = g_slots[i].pid;
            }
            std::sort(pids, pids + k);
        }
        z_publish_pids_locked("fg-family", g_fgfam_last, pids, k);
    }
    if (g_cfg.fg_nice_clamp) {
        int k = az_fg_front(g_slots, kNumSlots, ZUSED, g_cfg.az_fg_adj, g_front_pkg.c_str(), pids, kNumSlots);
        z_publish_pids_locked("fg-front", g_fgfront_last, pids, k);
    }
}

/* fg_companions: threads of pid above nice 0 go to 0 (recorded for the restore). Called without g_zmu. */
int z_comp_renice(int pid, std::vector<z_comp_rec> *rec) {
    char dpath[64];
    snprintf(dpath, sizeof dpath, "/proc/%d/task", pid);
    DIR *d = opendir(dpath);
    if (!d) return 0;
    int moved = 0;
    while (struct dirent *e = readdir(d)) {
        int tid = atoi(e->d_name);
        if (tid <= 0) continue;
        errno = 0;
        int nv = getpriority(PRIO_PROCESS, static_cast<id_t>(tid));
        if (errno || nv <= 0) continue;
        if (setpriority(PRIO_PROCESS, static_cast<id_t>(tid), 0) == 0) {
            rec->push_back({pid, tid, nv});
            moved++;
        }
    }
    closedir(d);
    return moved;
}
void *z_comp_end_main(void *vp) {
    uint32_t gen = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(vp));
    for (;;) {
        pthread_mutex_lock(&g_comp_mu);
        pthread_mutex_lock(&g_zmu);
        double left = g_comp_until - znow_ms();
        bool mine = gen == g_comp_gen;
        if (!mine) {  /* a later window owns the end (and the records) */
            pthread_mutex_unlock(&g_zmu);
            pthread_mutex_unlock(&g_comp_mu);
            return nullptr;
        }
        if (left > 0) {
            pthread_mutex_unlock(&g_zmu);
            pthread_mutex_unlock(&g_comp_mu);
            usleep(static_cast<useconds_t>(std::min(left, 500.0) * 1000));
            continue;
        }
        g_comp_until = 0;
        z_fgfam_publish_locked();
        pthread_mutex_unlock(&g_zmu);
        /* still under g_comp_mu: no open can renice (or record) until this restore is done */
        std::vector<z_comp_rec> rec;
        rec.swap(g_comp_reniced);
        int back = 0, gone = 0;
        for (auto &r : rec) {
            char tpath[64];
            snprintf(tpath, sizeof tpath, "/proc/%d/task/%d", r.pid, r.tid);
            if (access(tpath, F_OK) != 0) { gone++; continue; }  /* exited: its tid may belong to someone else now */
            errno = 0;
            int nv = getpriority(PRIO_PROCESS, static_cast<id_t>(r.tid));
            if (errno == 0 && nv == 0 && setpriority(PRIO_PROCESS, static_cast<id_t>(r.tid), r.nice) == 0) back++;
        }
        pthread_mutex_unlock(&g_comp_mu);
        pthread_mutex_lock(&g_zmu);
        g_n_comp_restored += back;
        pthread_mutex_unlock(&g_zmu);
        ZLOGI("fg_companions: window ended, %d thread(s) back to their nice (%d gone), fg-family without companions",
              back, gone);
        return nullptr;
    }
}
/* A top-app start of a front package opens (or extends) the window. Called without g_zmu. */
void z_comp_open(const std::string &front) {
    if (g_comp_pkgs.empty() || !z_csv_has(g_comp_fronts, front)) return;
    std::vector<int> pids;
    pthread_mutex_lock(&g_comp_mu);  /* an end in progress finishes its restore first */
    pthread_mutex_lock(&g_zmu);
    g_comp_until = znow_ms() + (g_cfg.top_follow > 0 ? g_cfg.top_follow : 10) * 1000.0;
    uint32_t gen = ++g_comp_gen;
    g_n_comp_windows++;
    for (int i = 0; i < kNumSlots; i++) {
        if (g_slots[i].state != ZUSED || g_slots[i].pid <= 0) continue;
        std::string n(g_slots[i].nice);
        if (z_csv_has(g_comp_pkgs, n.substr(0, n.find(':')))) pids.push_back(g_slots[i].pid);
    }
    z_fgfam_publish_locked();
    pthread_mutex_unlock(&g_zmu);
    std::vector<z_comp_rec> rec;
    int moved = 0;
    for (int pid : pids) moved += z_comp_renice(pid, &rec);
    g_comp_reniced.insert(g_comp_reniced.end(), rec.begin(), rec.end());
    pthread_mutex_unlock(&g_comp_mu);
    pthread_mutex_lock(&g_zmu);
    g_n_comp_threads += moved;
    pthread_mutex_unlock(&g_zmu);
    std::string shown;
    for (int pid : pids) shown += " " + std::to_string(pid);
    ZLOGI("fg_companions: %s started, %s for %d s: %zu process(es)%s, %d thread(s) to nice 0", front.c_str(),
          g_comp_pkgs.c_str(), g_cfg.top_follow > 0 ? g_cfg.top_follow : 10, pids.size(), shown.c_str(), moved);
    pthread_t t;
    if (pthread_create(&t, nullptr, z_comp_end_main, reinterpret_cast<void *>(static_cast<uintptr_t>(gen))) == 0)
        pthread_detach(t);
}

}  // namespace

void lmkd_note_proc_prio(int pid, int oom_adj) {
    pthread_mutex_lock(&g_zmu);
    bool live = false;
    if (pid > 0) z_value_in_locked(pid);
    for (int i = 0; i < kNumSlots; i++) {
        if ((g_slots[i].state == ZUSED || g_slots[i].claim) && g_slots[i].pid == pid) {
            live = g_slots[i].state != ZEVICTING;
            g_slots[i].oom_adj = oom_adj;
            g_slots[i].adj_known = true;
            g_slots[i].t_adj = znow_ms();
            g_slots[i].adj_n++;
            g_slots[i].m_low = std::min(g_slots[i].m_low, oom_adj);
            break;
        }
    }
    for (auto &p : g_picked) {
        if (live || pid <= 0 || p.pid != pid || znow_ms() - p.t > 10000) continue;
        p.last = oom_adj;
        p.last_ms = znow_ms() - p.t;
        if (!p.late++ || oom_adj < p.low) {
            p.low = oom_adj;
            p.low_ms = p.last_ms;
        }
        ZLOGI("late adj: pid=%d oom_adj=%d arrived %.0f ms after the pick (picked at oom_adj=%d)", pid, oom_adj,
              p.last_ms, p.adj);
    }
    z_fgfam_publish_locked();
    pthread_mutex_unlock(&g_zmu);
}

void lmkd_note_proc_remove(int pid) {
    pthread_mutex_lock(&g_zmu);
    for (int i = 0; i < kNumSlots; i++) {
        if ((g_slots[i].state == ZUSED || g_slots[i].claim) && g_slots[i].pid == pid) {
            ZLOGI("lmkd remove dead slot%02d pid=%d%s oom_adj=%s adj_age_ms=%.0f", i, pid, g_slots[i].claim ? " (deferred, before handoff)" : "",
                  (g_slots[i].adj_known ? std::to_string(g_slots[i].oom_adj) : std::string("?")).c_str(),
                  g_slots[i].adj_known ? znow_ms() - g_slots[i].t_adj : -1.0);
            z_evict_slot(i);
            break;
        }
    }
    pthread_mutex_unlock(&g_zmu);
}

static const char *z_pull(const uint8_t **cur, const uint8_t *end) {
    if (*cur >= end) return nullptr;
    const char *s = reinterpret_cast<const char *>(*cur);
    const uint8_t *nul = static_cast<const uint8_t *>(memchr(s, 0, static_cast<size_t>(end - *cur)));
    if (!nul) return nullptr;
    *cur = nul + 1;
    return s;
}

/* Reads ro.rh.zb.<key>=<int> lines from <files>/tune.prop (files = the parent of the guest root). */
/* ro.rh.zb.places: a number outside 48..kNumSlots means all of them */
static int z_places(int v) {
    if (v >= 48 && v <= kNumSlots) return v;
    ZLOGI("zb config: places=%d is not in 48..%d, using %d", v, kNumSlots, kNumSlots);
    return kNumSlots;
}

static void z_load_cfg(const char *rootfs) {
    std::string files(rootfs);
    while (files.size() > 1 && files.back() == '/') files.pop_back();
    size_t sl = files.rfind('/');
    if (sl == std::string::npos) return;
    files.resize(sl);
    std::string path = files + "/tune.prop";
    FILE *f = fopen(path.c_str(), "r");
    if (!f) return;
    struct { const char *key; int *val; int lo, hi; } keys[] = {
        {"ro.rh.zb.keeper", &g_cfg.keeper, 0, kNumSlots / 2},
        {"ro.rh.zb.keeper_adj", &g_cfg.keeper_adj, 200, 1001},
        {"ro.rh.zb.async", &g_cfg.async, 0, 1},
        {"ro.rh.zb.top_reserve", &g_cfg.top_reserve, 0, 8},
        {"ro.rh.zb.boot_reserve", &g_cfg.boot_reserve, -1, 8},
        {"ro.rh.zb.top_follow", &g_cfg.top_follow, 0, 120},
        {"ro.rh.zb.top_follow_n", &g_cfg.top_follow_n, 0, 16},
        {"ro.rh.zb.files_follow", &g_cfg.files_follow, 0, 10},
        {"ro.rh.zb.burst_conc", &g_cfg.burst_conc, 0, kMaxPrewarmWorkers},
        {"ro.rh.zb.boot_conc", &g_cfg.boot_conc, 1, kMaxPrewarmWorkers},
        {"ro.rh.zb.post_conc", &g_cfg.post_conc, 1, kMaxPrewarmWorkers},
        {"ro.rh.zb.boot_target", &g_cfg.boot_target, 1, 16},
        {"ro.rh.zb.post_target", &g_cfg.post_target, 1, 16},
        {"ro.rh.zb.prewarm_low", &g_cfg.prewarm_low, 0, 1},
        {"ro.rh.zb.prewarm_nice", &g_cfg.prewarm_nice, 1, 19},
        {"ro.rh.zb.refill_conc", &g_cfg.refill_conc, 0, kMaxPrewarmWorkers},
        {"ro.rh.zb.quiet", &g_cfg.quiet, 0, 1},
        {"ro.rh.zb.keeper_busy", &g_cfg.keeper_busy, 0, 2},
        {"ro.rh.zb.keeper_busy_after_s", &g_cfg.keeper_busy_after_s, 0, 60},
        {"ro.rh.zb.quiet_ms", &g_cfg.quiet_ms, 0, 60000},
        {"ro.rh.zb.busy_fps", &g_cfg.busy_fps, 1, 240},
        {"ro.rh.zb.quiet_after_top_ms", &g_cfg.quiet_after_top_ms, 0, 60000},
        {"ro.rh.zb.busy_bg_conc", &g_cfg.busy_bg_conc, 1, kMaxPrewarmWorkers},
        {"ro.rh.zb.front_child", &g_cfg.front_child, 0, 1},
        {"ro.rh.zb.top_reserve_booting", &g_cfg.top_reserve_booting, 0, 1},
        {"ro.rh.zb.reserve_yield", &g_cfg.reserve_yield, 0, 1000},
        {"ro.rh.zb.spare_noticed", &g_cfg.spare_noticed, 0, 1},
        {"ro.rh.zb.spare_gms", &g_cfg.spare_gms, 0, 1},
        {"ro.rh.zb.spare_ready_s", &g_cfg.spare_ready_s, 0, 3600},
        {"ro.rh.zb.let_go", &g_cfg.let_go, 0, 1},
        {"ro.rh.zb.stuck_ms", &g_cfg.stuck_ms, 0, 5000},
        {"ro.rh.zb.confirm_ms", &g_cfg.confirm_ms, 0, 500},
        {"ro.rh.zb.confirm_starts", &g_cfg.confirm_starts, 0, 1},
        {"ro.rh.zb.wait_under_way", &g_cfg.wait_under_way, 0, 500},
        {"ro.rh.zb.spare_young_ms", &g_cfg.spare_young_ms, 0, 10000},
        {"ro.rh.zb.spare_front_ms", &g_cfg.spare_front_ms, 0, 10000},
        {"ro.rh.zb.spare_visible", &g_cfg.spare_visible, 0, 2},
        {"ro.rh.zb.pages_last_ms", &g_cfg.pages_last_ms, 0, 10000},
        {"ro.rh.zb.young_goes_ms", &g_cfg.young_goes_ms, 0, 10000},
        {"ro.rh.zb.pages_free", &g_cfg.pages_free, 0, 8},
        {"ro.rh.zb.start_over", &g_cfg.start_over, 0, 2},
        {"ro.rh.zb.spare_young_below", &g_cfg.spare_young_below, 0, 1001},
        {"ro.rh.zb.places", &g_cfg.places, 0, 1000},
        {"ro.rh.zb.keeper_rate_ms", &g_cfg.keeper_rate_ms, 0, 60000},
        {"ro.rh.zb.keeper_bounce", &g_cfg.keeper_bounce, 0, 1},
        {"ro.rh.zb.keeper_bounce_ms", &g_cfg.keeper_bounce_ms, 1000, 600000},
        {"ro.rh.zb.slot_nice0", &g_cfg.slot_nice0, 0, 1},
        {"ro.rh.zb.slot_fonts", &g_cfg.slot_fonts, 0, 1},
        {"ro.rh.zb.refill_nice", &g_cfg.refill_nice, 0, 19},
        {"ro.rh.zb.refill_nice_bg", &g_cfg.refill_nice_bg, 0, 1},
        {"ro.rh.zb.bg_park", &g_cfg.bg_park, 0, 1},
        {"ro.rh.zb.bg_park_conc", &g_cfg.bg_park_conc, 1, kParkWorkers},
        {"ro.rh.zb.bg_park_max_ms", &g_cfg.bg_park_max_ms, 500, 8000},
        {"ro.rh.zb.bg_park_user_gate", &g_cfg.bg_park_user_gate, 0, 1},
        {"ro.rh.zb.bg_claim_newest", &g_cfg.bg_claim_newest, 0, 1},
        {"ro.rh.zb.follow_earmark", &g_cfg.follow_earmark, 0, 1},
        {"ro.rh.zb.refill_nice_bg_ms", &g_cfg.refill_nice_bg_ms, 0, 8000},
        {"ro.rh.ram_bridge", &g_cfg.ram_bridge, 0, 1},
        {"ro.rh.ram_low_mb", &g_cfg.ram_low_mb, 100, 8000},
        {"ro.rh.ram_crit_mb", &g_cfg.ram_crit_mb, 50, 8000},
        {"ro.rh.ram_low_swap_mb", &g_cfg.ram_low_swap_mb, 0, 64000},
        {"ro.rh.ram_crit_swap_mb", &g_cfg.ram_crit_swap_mb, 0, 64000},
        {"ro.rh.ram_low_psi", &g_cfg.ram_low_psi, 1, 100},
        {"ro.rh.ram_crit_psi", &g_cfg.ram_crit_psi, 1, 100},
        {"ro.rh.ram_hold_s", &g_cfg.ram_hold_s, 0, 600},
        {"ro.rh.ram_sample", &g_cfg.ram_sample, 0, 1},
        {"ro.rh.appzygote", &g_cfg.appzygote, 0, 1},
        {"ro.rh.bootimg", &g_cfg.bootimg, 0, 1},
        {"ro.rh.az_grace_ms", &g_cfg.az_grace_ms, 0, 120000},
        {"ro.rh.az_fg_adj", &g_cfg.az_fg_adj, 0, 1001},
        {"ro.rh.az_floor_adj", &g_cfg.az_floor_adj, 0, 1001},
        {"ro.rh.sched_fg_family", &g_cfg.sched_fg_family, 0, 1},
        {"ro.rh.fg_nice_clamp", &g_cfg.fg_nice_clamp, 0, 1},
    };
    char line[1024];
    while (fgets(line, sizeof line, f)) {
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = 0;
        if (strcmp(line, "ro.rh.ime") == 0) {  /* guest_slot_r12.sh: rh = dev.iml1s.rehost.ime is user 10's IME */
            g_cfg.ime_rh = strncmp(eq + 1, "rh", 2) == 0 && (eq[3] == 0 || eq[3] == '\n' || eq[3] == '\r');
            continue;
        }
        if (strcmp(line, "ro.rh.slot_exit") == 0) {  /* on only as the app and guest.sh read it: exactly "1" */
            g_cfg.slot_exit = strcmp(eq + 1, "1\n") == 0 || strcmp(eq + 1, "1") == 0;
            continue;
        }
        if (strcmp(line, "ro.rh.zb.keeper_sticky") == 0) {  /* comma-separated names / globs; the last line wins */
            g_cfg.keeper_sticky.clear();
            std::string v(eq + 1);
            size_t a = 0;
            while (a <= v.size()) {
                size_t b = v.find(',', a);
                if (b == std::string::npos) b = v.size();
                std::string t = v.substr(a, b - a);
                while (!t.empty() && strchr(" \t\r\n", t.back())) t.pop_back();
                while (!t.empty() && strchr(" \t", t.front())) t.erase(0, 1);
                if (!t.empty()) g_cfg.keeper_sticky.push_back(t);
                a = b + 1;
            }
            continue;
        }
        if (strcmp(line, "ro.rh.zb.sync_pkgs") == 0) {  /* comma-separated names / globs; the last line wins */
            g_cfg.sync_pkgs.clear();
            std::string v(eq + 1);
            size_t a = 0;
            while (a <= v.size()) {
                size_t b = v.find(',', a);
                if (b == std::string::npos) b = v.size();
                std::string t = v.substr(a, b - a);
                while (!t.empty() && strchr(" \t\r\n", t.back())) t.pop_back();
                while (!t.empty() && strchr(" \t", t.front())) t.erase(0, 1);
                if (!t.empty()) g_cfg.sync_pkgs.push_back(t);
                a = b + 1;
            }
            continue;
        }
        if (strcmp(line, "ro.rh.zb.follow_earmark_pkgs") == 0 || strcmp(line, "ro.rh.fg_companions") == 0 ||
            strcmp(line, "ro.rh.fg_companion_fronts") == 0) {  /* the string keys */
            std::string v(eq + 1);
            while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' ')) v.pop_back();
            if (v.empty()) continue;
            if (line[6] == 'z') g_em_pkgs = v;
            else if (strcmp(line, "ro.rh.fg_companions") == 0) g_comp_pkgs = v;
            else g_comp_fronts = v;
            continue;
        }
        for (auto &k : keys) {
            if (strcmp(line, k.key) != 0) continue;
            int v = atoi(eq + 1);
            if (v < k.lo) v = k.lo;
            if (v > k.hi) v = k.hi;
            *k.val = v;
        }
    }
    g_cfg.places = z_places(g_cfg.places);
    fclose(f);
}

int handle_start_zygote(int listen_fd, uint32_t flags, const uint8_t *pl, size_t plen) {
    const uint8_t *cur = pl, *end = pl + plen;
    const char *bf = z_pull(&cur, end);
    const char *rootfs = z_pull(&cur, end);
    const char *shim = z_pull(&cur, end);
    const char *env_csv = z_pull(&cur, end);
    if (!bf || !rootfs || !shim) return -EINVAL;

    pthread_mutex_lock(&g_zmu);
    snprintf(g_zbf, sizeof g_zbf, "%s", bf);
    snprintf(g_zrootfs, sizeof g_zrootfs, "%s", rootfs);
    snprintf(g_zshim, sizeof g_zshim, "%s", shim);
    if (flags & 0xff) {
        g_target_warm = static_cast<int>(flags & 0xff);
        g_target_warm_boot = g_target_warm;
        g_target_warm_postboot = g_target_warm < 8 ? 8 : g_target_warm;
    }
    if (!g_zbroker_started) {  /* worker count and the keeper are fixed by the first start: so is the config */
        g_cfg = zcfg{};
        z_load_cfg(rootfs);
        if (g_cfg.refill_nice && !g_cfg.async) {
            /* without async no spawn claims a warming slot, so every prewarm would count as a refill */
            ZLOGI("refill_nice=%d needs async=1: off", g_cfg.refill_nice);
            g_cfg.refill_nice = 0;
        }
        if (!g_cfg.refill_nice || !g_cfg.refill_nice_bg_ms) g_cfg.refill_nice_bg = 0;  /* nothing to hold */
        if (g_cfg.bg_park && !g_cfg.async) {
            ZLOGI("bg_park needs async=1: off");
            g_cfg.bg_park = 0;
        }
        if (g_cfg.bg_claim_newest && !g_cfg.async) g_cfg.bg_claim_newest = 0;  /* no deferred claims without async */
        if (g_cfg.follow_earmark && (!g_cfg.async || g_cfg.top_follow <= 0)) g_cfg.follow_earmark = 0;  /* needs both */
    }
    if (g_cfg.boot_target > 0) g_target_warm_boot = g_cfg.boot_target;
    if (g_cfg.post_target > 0) g_target_warm_postboot = g_cfg.post_target;
    g_zenvs.clear();
    if (env_csv && env_csv[0]) {
        const char *p = env_csv;
        while (*p) {
            const char *nl = strchr(p, '\n');
            std::string kv = nl ? std::string(p, static_cast<size_t>(nl - p)) : std::string(p);
            if (!kv.empty()) g_zenvs.push_back(kv);
            if (!nl) break;
            p = nl + 1;
        }
    }
    int already = g_zbroker_started;
    g_zbroker_started = 1;
    pthread_mutex_unlock(&g_zmu);

    if (!already) {
        /* Our own PID-bound identity: SlotLauncher accepts spawn requests only from this uid 0 u:r:zygote:s0 peer. */
        if (g_zbf[0]) binder_register_all(g_zbf, getpid(), 0, "u:r:zygote:s0");
        pthread_t ct;
        pthread_attr_t cattr;
        pthread_attr_init(&cattr);
        pthread_attr_setdetachstate(&cattr, PTHREAD_CREATE_DETACHED);
        pthread_create(&ct, &cattr, classpath_loader_main, nullptr);
        pthread_attr_destroy(&cattr);

        int nworkers = g_cfg.boot_conc > g_cfg.post_conc ? g_cfg.boot_conc : g_cfg.post_conc;
        if (g_cfg.burst_conc > nworkers) nworkers = g_cfg.burst_conc;
        if (g_cfg.bg_park) nworkers = kParkWorkers;
        z_bi_start();
        for (int wi = 0; wi < nworkers; wi++) {
            pthread_t pt;
            pthread_attr_t pattr;
            pthread_attr_init(&pattr);
            pthread_attr_setdetachstate(&pattr, PTHREAD_CREATE_DETACHED);
            pthread_create(&pt, &pattr, prewarm_worker_main, reinterpret_cast<void *>(static_cast<intptr_t>(wi)));
            pthread_attr_destroy(&pattr);
        }
        if (g_cfg.appzygote)
            ZLOGI("appzygote guard on: grace_ms=%d fg_adj=%d floor_adj=%d", g_cfg.az_grace_ms, g_cfg.az_fg_adj,
                  g_cfg.az_floor_adj);
        if (g_cfg.sched_fg_family) ZLOGI("sched_fg_family on: fg_adj=%d -> %s/data/rh/fg-family", g_cfg.az_fg_adj, g_zrootfs);
        if (g_cfg.fg_nice_clamp) ZLOGI("fg_nice_clamp on: fg_adj=%d -> %s/data/rh/fg-front", g_cfg.az_fg_adj, g_zrootfs);
        if (!g_comp_pkgs.empty())
            ZLOGI("fg_companions on: %s for %d s after a top-app start of %s (fg-family listing needs sched_fg_family=%d)",
                  g_comp_pkgs.c_str(), g_cfg.top_follow > 0 ? g_cfg.top_follow : 10, g_comp_fronts.c_str(),
                  g_cfg.sched_fg_family);
        if (g_cfg.bg_claim_newest) ZLOGI("bg_claim_newest on: background deferred claims take the newest warming slot");
        if (g_cfg.follow_earmark)
            ZLOGI("follow_earmark on: one slot kept for the children of %s for %d s after its top-app start",
                  g_em_pkgs.c_str(), g_cfg.top_follow);
        if (g_cfg.quiet || g_cfg.prewarm_low || g_cfg.refill_conc || g_cfg.keeper_rate_ms || g_cfg.keeper ||
            g_cfg.appzygote || g_cfg.refill_nice || g_cfg.bg_park || !g_cfg.sync_pkgs.empty() ||
            g_cfg.bg_claim_newest || g_cfg.follow_earmark) {
            pthread_t st;
            pthread_attr_t sattr;
            pthread_attr_init(&sattr);
            pthread_attr_setdetachstate(&sattr, PTHREAD_CREATE_DETACHED);
            pthread_create(&st, &sattr, stats_main, nullptr);
            pthread_attr_destroy(&sattr);
        }
        if (g_cfg.ram_bridge || g_cfg.ram_sample || g_cfg.let_go) {
            pthread_t rt;
            pthread_attr_t rattr;
            pthread_attr_init(&rattr);
            pthread_attr_setdetachstate(&rattr, PTHREAD_CREATE_DETACHED);
            pthread_create(&rt, &rattr, ram_main, nullptr);
            pthread_attr_destroy(&rattr);
        }
        if (g_cfg.keeper > 0) {
            pthread_t kt;
            pthread_attr_t kattr;
            pthread_attr_init(&kattr);
            pthread_attr_setdetachstate(&kattr, PTHREAD_CREATE_DETACHED);
            pthread_create(&kt, &kattr, keeper_main, nullptr);
            pthread_attr_destroy(&kattr);
        }
    }

    pthread_t at;
    pthread_attr_t aattr;
    pthread_attr_init(&aattr);
    pthread_attr_setdetachstate(&aattr, PTHREAD_CREATE_DETACHED);
    int rc = pthread_create(&at, &aattr, zygote_accept_thread, reinterpret_cast<void *>(static_cast<intptr_t>(listen_fd)));
    pthread_attr_destroy(&aattr);
    if (rc != 0) {
        close(listen_fd);
        return -rc;
    }
    ZLOGI("rhzygote-broker listening warm_target=%d rootfs=%s", g_target_warm, g_zrootfs);
    ZLOGI("zb config top_follow_n=%d front_child=%d top_reserve_booting=%d reserve_yield=%d slot_nice0=%d "
          "slot_fonts=%d boot_reserve=%d files_follow=%d spare_noticed=%d stuck_ms=%d wait_under_way=%d spare_young_ms=%d spare_young_below=%d places=%d confirm_ms=%d spare_front_ms=%d spare_visible=%d confirm_starts=%d keeper_busy=%d pages_last_ms=%d pages_free=%d start_over=%d keeper_busy_after_s=%d young_goes_ms=%d",
          g_cfg.top_follow_n, g_cfg.front_child, g_cfg.top_reserve_booting, g_cfg.reserve_yield, g_cfg.slot_nice0,
          g_cfg.slot_fonts, g_cfg.boot_reserve, g_cfg.files_follow, g_cfg.spare_noticed, g_cfg.stuck_ms, g_cfg.wait_under_way, g_cfg.spare_young_ms, g_cfg.spare_young_below, g_cfg.places, g_cfg.confirm_ms, g_cfg.spare_front_ms, g_cfg.spare_visible, g_cfg.confirm_starts, g_cfg.keeper_busy, g_cfg.pages_last_ms, g_cfg.pages_free, g_cfg.start_over, g_cfg.keeper_busy_after_s, g_cfg.young_goes_ms);
    {
        std::string sp;
        for (const auto &x : g_cfg.sync_pkgs) sp += (sp.empty() ? "" : ",") + x;
        std::string ks;
        for (const auto &x : g_cfg.keeper_sticky) ks += (ks.empty() ? "" : ",") + x;
        ZLOGI("zb config keeper_bounce=%d keeper_bounce_ms=%d keeper_sticky=%s ime=%s%s", g_cfg.keeper_bounce,
              g_cfg.keeper_bounce_ms, ks.empty() ? "-" : ks.c_str(), g_cfg.ime_rh ? "dev.iml1s.rehost.ime" : "gboard",
              g_cfg.keeper_bounce && g_cfg.keeper <= 0 ? " (inert: needs keeper>0)" : "");
        ZLOGI("zb config bg_park_user_gate=%d sync_pkgs=%s%s", g_cfg.bg_park_user_gate, sp.empty() ? "-" : sp.c_str(),
              !sp.empty() && !g_cfg.async ? " (inert: needs async=1)" : "");
    }
    ZLOGI("zb config keeper=%d keeper_adj=%d async=%d top_reserve=%d top_follow=%d boot_conc=%d post_conc=%d "
          "boot_target=%d post_target=%d burst_conc=%d prewarm_low=%d prewarm_nice=%d refill_conc=%d quiet=%d "
          "quiet_ms=%d busy_fps=%d quiet_after_top_ms=%d busy_bg_conc=%d keeper_rate_ms=%d ram_bridge=%d "
          "ram_low_mb=%d ram_crit_mb=%d ram_sample=%d refill_nice=%d refill_nice_bg=%d refill_nice_bg_ms=%d bg_park=%d bg_park_conc=%d bg_park_max_ms=%d",
          g_cfg.keeper, g_cfg.keeper_adj, g_cfg.async,
          g_cfg.top_reserve, g_cfg.top_follow, g_cfg.boot_conc,
          g_cfg.post_conc, g_target_warm_boot, g_target_warm_postboot, g_cfg.burst_conc, g_cfg.prewarm_low,
          g_cfg.prewarm_nice, g_cfg.refill_conc, g_cfg.quiet, g_cfg.quiet_ms, g_cfg.busy_fps,
          g_cfg.quiet_after_top_ms, g_cfg.busy_bg_conc, g_cfg.keeper_rate_ms, g_cfg.ram_bridge, g_cfg.ram_low_mb,
          g_cfg.ram_crit_mb, g_cfg.ram_sample, g_cfg.refill_nice, g_cfg.refill_nice_bg,
          g_cfg.refill_nice_bg_ms, g_cfg.bg_park, g_cfg.bg_park_conc, g_cfg.bg_park_max_ms);
    ZLOGI("zb config spare_gms=%d%s ram_low_swap_mb=%d ram_crit_swap_mb=%d ram_hold_s=%d spare_ready_s=%d let_go=%d%s", g_cfg.spare_gms,
          g_cfg.spare_gms && !g_cfg.spare_noticed ? " (inert without spare_noticed)" : "", g_cfg.ram_low_swap_mb,
          g_cfg.ram_crit_swap_mb, g_cfg.ram_hold_s, g_cfg.spare_ready_s, g_cfg.let_go,
          g_cfg.let_go && g_cfg.keeper <= 0 ? " (inert without keeper)" : "");
    return 0;
}
