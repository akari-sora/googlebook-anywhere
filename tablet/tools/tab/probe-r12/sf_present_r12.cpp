// Reuse the host rhpresent server for probe-r12 SlotMain.
#include <linux/input.h>
#include <algorithm>
#include <vector>
#include "../../../app/jni/rhpresent.cpp"
// Host end of the guest ADPF hint-session bridge (off unless the guest sets ro.rh.hint_forward=1).
#include "rhhint_r12.cpp"
#include "rhdns_r12.cpp"

// Keyboard: the guest's key injector (MotionInjector --keys, started by guest_slot_r12.sh as guest shell)
// connects here; SlotMain.dispatchKeyEvent sends one 32-byte record per host KeyEvent: action | 0x1000, keyCode,
// repeat, scanCode, flags & 0xffffff (floats, exact for these small integers), metaState, event time (ns).
// A separate socket keeps rh-graphics and the presenter protocol unchanged.
namespace keys {
std::mutex mu;
int client = -1;
struct Rec { int32_t action; uint32_t keyCode; float repeat, scanCode, flags; uint32_t meta; int64_t timeNs; };
static_assert(sizeof(Rec) == 32);
void serve() {
    constexpr char name[] = "dev.iml1s.googlebook.rehostboot.keys";
    Fd listener(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, sizeof(name) - 1);
    auto length = socklen_t(offsetof(sockaddr_un, sun_path) + sizeof(name));
    if (!listener || bind(listener.get(), reinterpret_cast<sockaddr*>(&address), length) || listen(listener.get(), 2)) {
        LOGE("key server bind failed: %s", strerror(errno));
        return;
    }
    for (;;) {
        int c = accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) { if (errno == EINTR) continue; return; }
        ucred cred{}; socklen_t size = sizeof cred;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &size) || cred.uid != getuid()) { close(c); continue; }
        std::lock_guard l(mu);
        if (client >= 0) close(client);
        client = c;
        LOGI("key injector connected pid=%d", cred.pid);
    }
}
}  // namespace keys

// Guest hardware keyboard (rehost-term, guest switch ro.rh.term_hwkbd=1): with the switch the guest root has a
// placeholder /dev/input/event9 and tawcroot (src/rhkbd.c) turns the guest EventHub's open of it into a stream
// connection to this server, so the guest sees an external (USB) alphabetic keyboard (Configuration.keyboard QWERTY:
// Gboard keeps its soft keyboard down and nothing moves on the first key). presentKey then writes evdev records
// (EV_KEY + SYN_REPORT, host CLOCK_MONOTONIC == guest clock) instead of the injector record; with no keyboard
// client (switch off, or before the guest opened it) the injector path stays as it was. A new connection (guest
// system_server restart: its EventHub opens the node again) is added; a dead one is dropped on the next write.
namespace kbd {
std::mutex mu;
std::vector<int> clients;
long sent = 0, dropped = 0;
void serve() {
    constexpr char name[] = "dev.iml1s.googlebook.rehostboot.kbd";
    Fd listener(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, sizeof(name) - 1);
    auto length = socklen_t(offsetof(sockaddr_un, sun_path) + sizeof(name));
    if (!listener || bind(listener.get(), reinterpret_cast<sockaddr*>(&address), length) || listen(listener.get(), 4)) {
        LOGE("kbd server bind failed: %s", strerror(errno));
        return;
    }
    for (;;) {
        int c = accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) { if (errno == EINTR) continue; return; }
        ucred cred{}; socklen_t size = sizeof cred;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &size) || cred.uid != getuid()) { close(c); continue; }
        std::lock_guard l(mu);
        clients.push_back(c);
        LOGI("kbd: guest keyboard opened pid=%d (clients=%zu)", cred.pid, clients.size());
    }
}
// Android keycode -> Linux KEY_* (the guest's Generic.kl, reversed) for what the host sends: `input text` gives
// scanCode 0, so the keycode decides. shift: LEFTSHIFT is synthesized around it (KEYCODE_AT etc. have no Linux key).
struct Map { int code; bool shift; };
Map linuxKey(int k, int scan) {
    if (k >= 29 && k <= 54) {  // A..Z
        static const int az[26] = {30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50,
                                   49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44};
        return {az[k - 29], false};
    }
    if (k >= 8 && k <= 16) return {k - 6, false};              // 1..9 -> KEY_1 (2)..KEY_9 (10)
    if (k >= 131 && k <= 140) return {59 + (k - 131), false};  // F1..F10
    switch (k) {
        case 7: return {11, false};    // 0
        case 141: return {87, false};  // F11
        case 142: return {88, false};  // F12
        case 62: return {57, false};   // SPACE
        case 66: return {28, false};   // ENTER
        case 67: return {14, false};   // DEL (backspace)
        case 61: return {15, false};   // TAB
        case 111: return {1, false};   // ESCAPE
        case 69: return {12, false};   // MINUS
        case 70: return {13, false};   // EQUALS
        case 71: return {26, false};   // LEFT_BRACKET
        case 72: return {27, false};   // RIGHT_BRACKET
        case 73: return {43, false};   // BACKSLASH
        case 74: return {39, false};   // SEMICOLON
        case 75: return {40, false};   // APOSTROPHE
        case 76: return {53, false};   // SLASH
        case 68: return {41, false};   // GRAVE
        case 55: return {51, false};   // COMMA
        case 56: return {52, false};   // PERIOD
        case 59: return {42, false};   // SHIFT_LEFT
        case 60: return {54, false};   // SHIFT_RIGHT
        case 57: return {56, false};   // ALT_LEFT
        case 58: return {100, false};  // ALT_RIGHT
        case 113: return {29, false};  // CTRL_LEFT
        case 114: return {97, false};  // CTRL_RIGHT
        case 117: return {125, false}; // META_LEFT
        case 118: return {126, false}; // META_RIGHT
        case 115: return {58, false};  // CAPS_LOCK
        case 19: return {103, false};  // DPAD_UP
        case 20: return {108, false};  // DPAD_DOWN
        case 21: return {105, false};  // DPAD_LEFT
        case 22: return {106, false};  // DPAD_RIGHT
        case 122: return {102, false}; // MOVE_HOME
        case 123: return {107, false}; // MOVE_END
        case 92: return {104, false};  // PAGE_UP
        case 93: return {109, false};  // PAGE_DOWN
        case 124: return {110, false}; // INSERT
        case 112: return {111, false}; // FORWARD_DEL
        case 77: return {3, true};     // AT = shift 2
        case 18: return {4, true};     // POUND = shift 3
        case 17: return {9, true};     // STAR = shift 8
        case 81: return {13, true};    // PLUS = shift =
        default: return {scan > 0 && scan < 128 ? scan : 0, false};
    }
}
bool shiftHeld = false;
// Under mu. Writes n records to every client; false if none took them.
bool writeAll(const input_event* ev, size_t n) {
    bool any = false;
    for (size_t i = 0; i < clients.size();) {
        ssize_t w;
        do w = send(clients[i], ev, n * sizeof *ev, MSG_NOSIGNAL | MSG_DONTWAIT); while (w < 0 && errno == EINTR);
        if (w == ssize_t(n * sizeof *ev)) { any = true; ++i; continue; }
        if (w < 0 && errno == EAGAIN) { dropped += long(n); ++i; continue; }  // guest not reading: keep the client
        LOGI("kbd: guest keyboard closed (send %zd: %s)", w, strerror(errno));
        close(clients[i]);
        clients.erase(clients.begin() + long(i));
    }
    return any;
}
bool present(int action, int keyCode, int repeat, int scanCode) {
    Map m = linuxKey(keyCode, scanCode);
    std::lock_guard l(mu);
    if (clients.empty() || m.code <= 0) return false;
    if (action == 0 && repeat > 0) return true;  // the guest InputReader repeats by itself (EventHub turns kernel repeat off)
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    timeval tv{ts.tv_sec, long(ts.tv_nsec / 1000)};
    input_event ev[4]{};
    size_t n = 0;
    bool synth = m.shift && !shiftHeld;
    auto add = [&](int type, int code, int value) {
        ev[n].time = tv; ev[n].type = uint16_t(type); ev[n].code = uint16_t(code); ev[n].value = value; ++n;
    };
    if (action == 0 && synth) add(EV_KEY, 42, 1);
    add(EV_KEY, m.code, action == 0 ? 1 : 0);
    if (action != 0 && synth) add(EV_KEY, 42, 0);
    add(EV_SYN, SYN_REPORT, 0);
    if (m.code == 42 || m.code == 54) shiftHeld = action == 0;
    bool ok = writeAll(ev, n);
    if (ok) {
        ++sent;
        // Never the key itself: the log would hold typed passwords. The harness counts "kbd: key" lines.
        if (action == 0) LOGI("kbd: key 0 -> guest, down (sent %ld, dropped %ld)", sent, dropped);
    }
    return ok;
}
}  // namespace kbd

// One host key to the guest now: the guest hardware keyboard if attached (kbd), else the key injector record.
static bool sendKeyNow(long long eventTimeMs, int action, int keyCode, int repeat, int metaState, int scanCode,
                       int flags) {
    if (kbd::present(action, keyCode, repeat, scanCode)) return true;  // guest hardware keyboard (switch on)
    std::lock_guard l(keys::mu);
    if (keys::client < 0) return false;
    keys::Rec r{0x1000 | action, uint32_t(keyCode), float(repeat), float(scanCode), float(uint32_t(flags) & 0xffffffu),
                uint32_t(metaState), eventTimeMs * 1000000LL};
    ssize_t n; do n = send(keys::client, &r, sizeof r, MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
    if (n != ssize_t(sizeof r)) {
        LOGE("key send failed (%zd): %s", n, strerror(errno));
        close(keys::client); keys::client = -1;
        return false;
    }
    if (action == 0) LOGI("key 0 down -> guest");  // never the key itself (typed passwords); the harness counts lines
    return true;
}

// ro.rh.bg_rest: tell the injector to put the guest to sleep (1) or wake it (0); ro.rh.sound: to hold its sound (3) or
// let it go on (2); ro.rh.net_renew: its network is gone (5) or a new one (4). The key socket, its own record type;
// not through the guest keyboard or the key hold. False: no injector connected, the caller tries again.
static bool sendRest(int what) {
    std::lock_guard l(keys::mu);
    if (keys::client < 0) return false;
    keys::Rec r{0x2000 | what, 0, 0, 0, 0, 0, 0};
    ssize_t n; do n = send(keys::client, &r, sizeof r, MSG_NOSIGNAL); while (n < 0 && errno == EINTR);
    if (n != ssize_t(sizeof r)) {
        LOGE("rest send failed (%zd): %s", n, strerror(errno));
        close(keys::client); keys::client = -1;
        return false;
    }
    return true;
}

// ro.rh.mouse: one event of the tablet's mouse. The key socket, its own record type 0x3000 (MouseInjector.java says what lies
// where). It never waits long on the app's main thread: a guest that does not read misses a move, and when a release cannot
// go the socket is closed, for at its end the injector lets go of everything that is held.
static bool sendMouse(const keys::Rec& r, bool move, bool release) {
    std::lock_guard l(keys::mu);
    for (int i = 0; keys::client >= 0; ++i) {
        ssize_t n; do n = send(keys::client, &r, sizeof r, MSG_NOSIGNAL | MSG_DONTWAIT); while (n < 0 && errno == EINTR);
        if (n == ssize_t(sizeof r)) return true;
        if (n < 0 && errno == EAGAIN) {
            if (move || (i == 5 && !release)) return false;
            if (i < 5) { pollfd p{keys::client, POLLOUT, 0}; poll(&p, 1, 20); continue; }
        }
        LOGE("mouse send failed (%zd): %s", n, strerror(errno));
        close(keys::client); keys::client = -1;
    }
    return false;
}

// Key hold (rehost-term, guest switch ro.rh.key_hold=1|<cap ms>, default off): keys typed while a guest IME show is in
// flight are lost (t9-t21 Terminal: the first key makes Gboard raise itself, the next keys vanish; t20 K2 / t18 DS3 /
// t19 G12: keys typed into Chrome's omnibox while Gboard (re)starts its input were dropped). The guest watcher
// (MotionInjector --imewatch, started by guest_slot_r12.sh only with the switch) follows the framework's ImeTracker
// log and sends 'H' + u32 cap ms while a keyboard is on its way, 'R' when it is there or does not come (ImeShows.java).
// While held, host keys queue here in order and flush on 'R', at the cap, or before a press of a finger or a button
// (beforePress); any IME, any app, both key paths. Without a watcher nothing is ever held.
namespace hold {
struct Ev { long long t; int action, keyCode, repeat, meta, scan, flags; };
constexpr auto kPressWait = std::chrono::milliseconds(200), kPressGap = std::chrono::milliseconds(50), kPressGapPerKey = std::chrono::milliseconds(5);
std::mutex mu;
std::condition_variable cv;
std::deque<Ev> q;
bool holding = false, draining = false, pressing = false;
std::chrono::steady_clock::time_point began, since, until, sentAt;  // since: where the cap counts from, the last press or `began`
long holds = 0, heldKeys = 0, capped = 0, sent = 0;                 // sent: held keys that went out in one go, the last one at sentAt

void keep(uint32_t cap) {  // under mu
    if (!holding) { holding = true; began = since = until = std::chrono::steady_clock::now(); ++holds; LOGI("keyhold: hold (cap %u ms)", cap); }
    until = std::max(until, since + std::chrono::milliseconds(std::min(cap, 2500u)));
    cv.notify_all();
}

void release(const char* why) {  // under mu
    if (!holding) return;
    holding = false;
    long ms = long(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
    LOGI("keyhold: release (%s) after %ld ms, %zu keys queued (holds %ld, capped %ld)", why, ms, q.size(), holds, capped);
    cv.notify_all();
}

bool modifier(int keyCode) { return (keyCode >= 57 && keyCode <= 60) || (keyCode >= 113 && keyCode <= 119); }

// The first queued release of a key that went down before the hold: the guest repeats a key as long as it is down, so this one is not kept
// back. A modifier waits for the keys typed with it.
std::deque<Ev>::iterator comingUp() {  // under mu
    for (auto i = q.begin(); i != q.end(); ++i)
        if (i->action == 1 && (i == q.begin() || !modifier(i->keyCode)) &&
            std::none_of(q.begin(), i, [&](const Ev& e) { return e.keyCode == i->keyCode; })) return i;
    return q.end();
}

void flusher() {
    std::unique_lock l(mu);
    for (;;) {
        auto next = q.begin();
        if (holding && !pressing) {
            if (std::chrono::steady_clock::now() >= until) { ++capped; release("cap"); continue; }
            next = comingUp();
            if (next == q.end()) { cv.wait_until(l, until); continue; }
        }
        if (next == q.end()) { draining = false; cv.notify_all(); cv.wait(l); continue; }
        Ev e = *next;
        q.erase(next);
        sent = draining ? sent + 1 : 1;
        draining = true;
        l.unlock();
        sendKeyNow(e.t, e.action, e.keyCode, e.repeat, e.meta, e.scan, e.flags);
        l.lock();
        sentAt = std::chrono::steady_clock::now();
    }
}

void serve() {
    constexpr char name[] = "dev.iml1s.googlebook.rehostboot.keyhold";
    Fd listener(socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0));
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, sizeof(name) - 1);
    auto length = socklen_t(offsetof(sockaddr_un, sun_path) + sizeof(name));
    if (!listener || bind(listener.get(), reinterpret_cast<sockaddr*>(&address), length) || listen(listener.get(), 2)) {
        LOGE("keyhold server bind failed: %s", strerror(errno));
        return;
    }
    std::thread(flusher).detach();
    for (;;) {
        int c = accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC);
        if (c < 0) { if (errno == EINTR) continue; return; }
        ucred cred{}; socklen_t size = sizeof cred;
        if (getsockopt(c, SOL_SOCKET, SO_PEERCRED, &cred, &size) || cred.uid != getuid()) { close(c); continue; }
        LOGI("keyhold: guest IME watcher connected pid=%d", cred.pid);
        for (;;) {
            unsigned char op;
            ssize_t n = read(c, &op, 1);
            if (n <= 0) { if (n < 0 && errno == EINTR) continue; break; }
            if (op == 'H') {
                uint32_t cap = 0;
                size_t got = 0;
                while (got < sizeof cap) {
                    ssize_t m = read(c, reinterpret_cast<char*>(&cap) + got, sizeof cap - got);
                    if (m <= 0) { if (m < 0 && errno == EINTR) continue; break; }
                    got += size_t(m);
                }
                if (got != sizeof cap) break;
                std::lock_guard l(mu);
                keep(cap);
            } else if (op == 'R') {
                std::lock_guard l(mu);
                release("ime settled");
            }
        }
        close(c);
        std::lock_guard l(mu);
        release("watcher gone");
        LOGI("keyhold: guest IME watcher disconnected");
    }
}

// True if the key was queued (a hold is on, or earlier held keys are still flushing: order is kept).
bool queue(long long t, int action, int keyCode, int repeat, int meta, int scan, int flags) {
    std::lock_guard l(mu);
    if (!holding && !draining && q.empty()) return false;
    if (holding && repeat > 0) return true;  // a key held down: the guest repeats it by itself
    q.push_back({t, action, keyCode, repeat, meta, scan, flags});
    ++heldKeys;
    cv.notify_all();
    return true;
}

// Keys typed before a press go to the guest before it: the press may move the focus or close the field they were typed into. The gap is for
// the app, which gets a key only after the keyboard has seen it (2 ms each on an emulator, so a whole address needs more than a letter).
void beforePress() {
    std::unique_lock l(mu);
    since = std::chrono::steady_clock::now();  // a request that this press makes gets the whole cap, not what is left of the hold before it
    if (!q.empty() || draining) {
        LOGI("keyhold: a press, %zu keys go first", q.size());
        pressing = true;
        cv.notify_all();
        cv.wait_for(l, kPressWait, [] { return q.empty() && !draining; });
        pressing = false;
        cv.notify_all();
    }
    auto handled = sentAt + kPressGap + std::min(sent, 50L) * kPressGapPerKey;
    l.unlock();
    std::this_thread::sleep_until(handled);
}
}  // namespace hold

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_presentRest(JNIEnv*, jclass, jint what) {
    return sendRest(what);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_presentKey(
        JNIEnv*, jclass, jlong eventTimeMs, jlong, jint action, jint keyCode, jint repeat,
        jint metaState, jint scanCode, jint flags) {
    if (hold::queue(eventTimeMs, action, keyCode, repeat, metaState, scanCode, flags)) return true;
    return sendKeyNow(eventTimeMs, action, keyCode, repeat, metaState, scanCode, flags);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_presentMouse(
        JNIEnv*, jclass, jlong timeMs, jint action, jint buttons, jint button, jint meta,
        jfloat x, jfloat y, jfloat v, jfloat h) {
    constexpr int down = 0, up = 1, move = 2, cancel = 3, hoverMove = 7, scroll = 8, hoverExit = 10, buttonRelease = 12;
    if (action == down) hold::beforePress();
    {
        std::lock_guard l(mu);
        if (peer < 0 || !surface || surfaceW <= 0 || surfaceH <= 0 || guestW <= 0 || guestH <= 0) return false;
        auto [scale, left, top] = fitGuest(surfaceW, surfaceH);
        x = (x - left) / scale; y = (y - top) / scale;
        bool begins = action == down || action == hoverMove || action == scroll;
        if (begins && (x < 0 || y < 0 || x >= guestW || y >= guestH)) return false;
        x = std::clamp(x, 0.0f, float(guestW - 1));
        y = std::clamp(y, 0.0f, float(guestH - 1));
    }
    auto wide = uint32_t(uint16_t(int16_t(std::clamp(h * 256, -32767.0f, 32767.0f))));
    keys::Rec r{0x3000 | action, uint32_t(buttons & 0xff) | uint32_t(button & 0xff) << 8 | wide << 16, x, y, v,
                uint32_t(meta), timeMs * 1000000LL};
    if (!sendMouse(r, action == move || action == hoverMove,
                   action == up || action == cancel || action == hoverExit || action == buttonRelease)) return false;
    std::lock_guard l(mu);
    wakeVsyncLocked();
    activityInput(clockNs());
    return true;
}

// Display-timer marker (round hw_keys): a solid magenta 48 px layer in the bottom-left corner of the presenter's own
// SurfaceControl tree, above every guest layer, shown from the dispatched hardware-path Enter. In the presenter's tree
// because a window View in that corner never reached the screen (s8 round 8: no magenta in the recording).
namespace marker {
ASurfaceControl* sc = nullptr;
ASurfaceControl* parent = nullptr;
}  // namespace marker

extern "C" JNIEXPORT void JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_presentEnterMarker(JNIEnv*, jclass, jboolean on) {
    std::lock_guard l(mu);
    if (!surface || surfaceH <= 0) return;
    if (marker::sc && marker::parent != surface) {  // the host surface was recreated: the old layer went with it
        ASurfaceControl_release(marker::sc);
        marker::sc = nullptr;
    }
    if (!marker::sc) {
        marker::sc = ASurfaceControl_create(surface, "rehost-enter-marker");
        marker::parent = surface;
        if (!marker::sc) return;
    }
    ASurfaceTransaction* t = ASurfaceTransaction_create();
    ASurfaceTransaction_setZOrder(t, marker::sc, 0x7ffffff0);
    ASurfaceTransaction_setColor(t, marker::sc, 1.f, 0.f, 1.f, 1.f, ADATASPACE_SRGB);
    // A colour layer has no buffer: it fills its parent, whatever setGeometry says, so the mark covered the whole screen.
    // Only a crop bounds it.
    ASurfaceTransaction_setCrop(t, marker::sc, ARect{0, surfaceH - 48, 48, surfaceH});
    ASurfaceTransaction_setVisibility(t, marker::sc, on ? ASURFACE_TRANSACTION_VISIBILITY_SHOW
                                                         : ASURFACE_TRANSACTION_VISIBILITY_HIDE);
    ASurfaceTransaction_apply(t);
    ASurfaceTransaction_delete(t);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_startPresenter(JNIEnv*, jclass) {
    static bool started = false;
    if (started) return JNI_TRUE;
    started = true;
    touchLog = access("/data/data/dev.iml1s.googlebook.rehostboot/files/touch-log", F_OK) == 0;
    std::thread(keys::serve).detach();
    std::thread(kbd::serve).detach();
    std::thread(hold::serve).detach();
    {
        std::lock_guard l(mu);
        if (!appPresenterStartNs) appPresenterStartNs = clockNs();
    }
    std::thread(vsyncLoop).detach();
    rhhint::start();
    rhdns::start("/data/data/dev.iml1s.googlebook.rehostboot/files");
    activityMap("/data/data/dev.iml1s.googlebook.rehostboot/files/rh-activity");  // read by the slot broker
    constexpr char name[] = "dev.iml1s.googlebook.rehostboot.present";
    Fd listener(socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0));
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, sizeof(name) - 1);
    auto length = socklen_t(offsetof(sockaddr_un, sun_path) + sizeof(name));
    if (!listener || bind(listener.get(), reinterpret_cast<sockaddr*>(&address), length) ||
        listen(listener.get(), 8)) {
        LOGE("R12 presenter bind failed: %s", strerror(errno));
        return JNI_FALSE;
    }
    std::thread([listener = std::move(listener)] {
        for (;;) {
            int client = accept4(listener.get(), nullptr, nullptr, SOCK_CLOEXEC);
            if (client < 0) {
                if (errno == EINTR) continue;
                return;
            }
            ucred credentials{};
            socklen_t size = sizeof(credentials);
            if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &credentials, &size) ||
                credentials.uid != getuid()) {
                close(client);
                continue;
            }
            std::thread([client, pid = credentials.pid] {
                LOGI("R12 guest client connected pid=%d fd=%d", pid, client);
                serve(client);
                {
                    std::lock_guard l(mu);
                    if (peer == client) {
                        tracePresentFences();
                        logPerfSummaryLocked("final");
                        peer = -1;
                        subscribed = false;
                        releaseHostLayersLocked();
                    }
                }
                close(client);
                LOGI("R12 guest client disconnected pid=%d fd=%d", pid, client);
            }).detach();
        }
    }).detach();
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_presentSurface(
        JNIEnv* env, jclass, jobject jsurface, jint w, jint h) {
    setPresentSurface(env, jsurface, w, h);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_dev_iml1s_googlebook_rehostboot_SlotMain_presentMotion(
        JNIEnv* env, jclass cls, jlong time, jint action, jint source,
        jint pointer, jint buttons, jfloat x, jfloat y, jfloat pressure) {
    if (action == 0 || action == 5) hold::beforePress();  // ACTION_DOWN, ACTION_POINTER_DOWN
    return Java_dev_iml1s_googlebook_rehost_Main_presentMotion(
            env, cls, time, action, source, pointer, buttons, x, y, pressure);
}
