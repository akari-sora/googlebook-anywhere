// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 Skylar Taylor-Barrick (gbos-vm)
// SPDX-FileCopyrightText: 2026 ImL1s (changes)
// Run the Googlebook VM once. No Python: a Mac without Apple's command line tools has none.
//
//   gbos-run WORK RUN_NAME [--seconds N] [--snapshot] [--offline] [--no-audio] [--no-bluetooth] [--display WxH]
//            [--memory MIB] [--cpus N] [--adb-port PORT] [--image DIR] [--viewer] [--print]
//   gbos-run --tell RUN_DIR LINE        one line to a running guest's control service (VM_POWEROFF, VM_STATUS, ...)
//
// WORK is the build folder (host/, image/, UTM-beta/). Logs and sockets go to WORK/logs/RUN_NAME; result.json appears there
// when the VM is gone. The disk is written to unless --snapshot is given. --seconds 0 (the default) means no limit.
// Networking is QEMU user-mode NAT with no inbound forwards; --offline removes it. SIGTERM powers Android off cleanly
// through the guest's control service before QEMU is stopped. --print shows the QEMU command and starts nothing.
//
// The app talks to it over RUN_DIR/run.sock, one line at a time. `open` means a window is there: the VM runs for as long
// as that connection lives. When it ends, however it ends, that is a closed laptop lid: the guest is locked (if the user
// has a PIN or password), then paused. The next `open` lets it run again. Other lines: `tell LINE`, `off`.
// A VM nobody looks at keeps its memory only for a while: after 30 minutes, or as soon as macOS reports memory pressure,
// Android is powered off cleanly. The next start is then a cold one.
//
// Bluetooth: if the Android emulator's netsimd is there (SDK "emulator" package, or GBOS_NETSIMD) it runs as a virtual
// Bluetooth controller. Otherwise, or with --no-bluetooth, the guest boots without Bluetooth.
//
// Switches in the environment, for comparisons and to go back to the old behaviour:
//   GB_HVF_TPM0_PLACEHOLDER=0   let Android wait 10 s for a security chip that is not there
//   GB_HVF_NO_BOOTANIM=0        play Android's boot animation
//   GB_HVF_SOUND_BUS=0          sound card on the shared USB controller: Android's USB manager waits 2.5 s for it
//   GB_HVF_IDLE_GUARD=0        allow guest suspend after screen-off (requires a vendor image with vm-awake)
//   GB_HVF_EARLY_POWER=0        Android learns after its login screen that it is on mains power, and plays its "charging" sparkles
//   GB_HVF_FAST_INIT=0          Android's init waits for every kernel module, stops the disk to set the read-ahead, and lets a
//                               USB keyboard calm down for 50 ms (usbhid; the fast way uses its always-poll quirk)
//   GB_HVF_PARK_MINUTES=N       how long a VM without a window is kept (30). 0: for ever, memory pressure or not
//   GB_HVF_SOUND_FILE=FILE      a test records what Android plays
#include <dispatch/dispatch.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <IOKit/IOMessage.h>
#include <libproc.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>

extern char **environ;

static char *format(const char *f, ...) {
 char *s; va_list a; va_start(a, f); if (vasprintf(&s, f, a) < 0) abort(); va_end(a); return s;
}
static void die(const char *f, ...) {
 va_list a; va_start(a, f); vfprintf(stderr, f, a); va_end(a); fputc('\n', stderr); exit(1);
}
static bool on(const char *name, bool standard) { const char *v = getenv(name); return v && *v ? strcmp(v, "0") != 0 : standard; }
static double now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
static bool exists(const char *p) { return !access(p, F_OK); }

// The kernel command line for images without their own cmdline.txt (mica-user 16471258).
static const char CMDLINE[] =
 "console=ttyAMA0,115200 earlycon=pl011,0x9000000 panic=0 root=/dev/ram0 androidboot.hardware=android-desktop "
 "androidboot.hardware.platform=android-desktop androidboot.slot_suffix=_a androidboot.boot_devices=3f000000.pcie "
 "androidboot.vbmeta.size=7680 androidboot.vbmeta.hash_alg=sha256 "
 "androidboot.vbmeta.digest=9118d58c024a0b43fef17a1dcdf6b999b5ea9cbc053fd4377d5d78c445b15692 "
 "androidboot.vbmeta.device_state=unlocked androidboot.verifiedbootstate=orange androidboot.veritymode=enforcing "
 "printk.devkmsg=on androidboot.vendor.apex.com.android.hardware.keymint.strongbox.desktop=none "
 "androidboot.vendor.apex.com.android.hardware.audio.desktop=none loglevel=3";

static char *command[160]; static int words;
static void add(const char *first, ...) {
 va_list a; va_start(a, first);
 for (const char *s = first; s; s = va_arg(a, const char *)) { if (words >= 159) abort(); command[words++] = strdup(s); }
 va_end(a);
}

static char *contents(const char *path) {
 FILE *f = fopen(path, "r"); if (!f) return NULL;
 char *s = calloc(1, 65536); size_t n = fread(s, 1, 65535, f); fclose(f);
 while (n && strchr(" \n\r\t", s[n - 1])) s[--n] = 0;
 return s;
}

static int dial(const char *run, const char *name) {
 struct sockaddr_un a = {.sun_family = AF_UNIX}; char *path = format("%s/%s", run, name); int fd = -1;
 if (strlcpy(a.sun_path, path, sizeof a.sun_path) < sizeof a.sun_path) {
  fd = socket(AF_UNIX, SOCK_STREAM, 0); int yes = 1; setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
  if (connect(fd, (struct sockaddr *)&a, sizeof a)) { close(fd); fd = -1; }
 }
 free(path); return fd;
}
// The guest's serial input stalls if more than its 16-byte FIFO arrives at once.
static bool tell(const char *run, const char *line) {
 int fd = dial(run, "serial.sock"); if (fd < 0) return false;
 char *text = format("%s\n", line); size_t size = strlen(text); bool ok = true;
 for (size_t i = 0; i < size && ok; i += 8) { size_t n = size - i < 8 ? size - i : 8; ok = write(fd, text + i, n) == (ssize_t)n; usleep(10000); }
 free(text); close(fd); return ok;
}

// Starts a program with its own process group, in `folder`, output to `log`.
static pid_t start(char **argv, char **env, const char *folder, const char *log) {
 posix_spawn_file_actions_t files; posix_spawnattr_t how; pid_t pid;
 posix_spawn_file_actions_init(&files); posix_spawnattr_init(&how);
 posix_spawn_file_actions_addchdir_np(&files, folder);
 posix_spawn_file_actions_addopen(&files, 0, "/dev/null", O_RDONLY, 0);
 posix_spawn_file_actions_addopen(&files, 1, log, O_WRONLY | O_CREAT | O_TRUNC, 0600);
 posix_spawn_file_actions_adddup2(&files, 1, 2);
 sigset_t none, all; sigemptyset(&none); sigfillset(&all);
 posix_spawnattr_setsigmask(&how, &none); posix_spawnattr_setsigdefault(&how, &all);
 posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_CLOEXEC_DEFAULT);
 int error = posix_spawn(&pid, argv[0], &files, &how, argv, env);
 if (error) die("cannot start %s: %s", argv[0], strerror(error));
 posix_spawn_file_actions_destroy(&files); posix_spawnattr_destroy(&how);
 return pid;
}
static char **with(char **env, char **more) {   // a copy of env plus NAME=VALUE pairs, which win; "NAME" alone removes
 int n = 0, m = 0; while (env[n]) n++; while (more[m]) m++;
 char **e = calloc(n + m + 1, sizeof *e); int k = 0;
 for (int i = 0; i < n; i++) {
  bool replaced = false;
  for (int j = 0; j < m; j++) { size_t l = strcspn(more[j], "="); replaced |= !strncmp(env[i], more[j], l) && env[i][l] == '='; }
  if (!replaced) e[k++] = env[i];
 }
 for (int j = 0; j < m; j++) if (strchr(more[j], '=')) e[k++] = more[j];
 return e;
}

// Waits for `pid` to end, at most until the deadline (0: for ever). True once it ended; *code is negative for a signal.
static int queue; static bool told_to_stop;
static bool ended(pid_t pid, double deadline, int *code) {
 for (;;) {
  int status; pid_t p = waitpid(pid, &status, WNOHANG);
  if (p == pid || (p < 0 && errno == ECHILD)) { if (p == pid) *code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status); return true; }
  double left = deadline - now(); if (deadline && left <= 0) return false;
  struct timespec t = {(time_t)left, (long)((left - (time_t)left) * 1e9)}; struct kevent e;
  if (kevent(queue, NULL, 0, &e, 1, deadline ? &t : NULL) > 0 && e.filter == EVFILT_SIGNAL && e.ident != SIGCHLD) told_to_stop = true;
 }
}
static void stop_group(pid_t pid, double patience) {
 int ignored; if (pid <= 0 || ended(pid, now() + .01, &ignored)) return;
 kill(-pid, SIGTERM); if (!ended(pid, now() + patience, &ignored)) { kill(-pid, SIGKILL); ended(pid, now() + 5, &ignored); }
}

// The window's side of the VM: see run.sock above. Everything happens in one loop, so nothing here can overlap.
static struct {
 const char *out, *mark; int listener, window, monitor, serial; enum { RUNNING, LOCKING, STOPPED } state;
 bool opened, locked, covered, hostPaused; double act; int tries; char heard[256];
 int lock; double keep, alone, look;   // seconds a VM without a window is kept; since when it is one; when to check on it next
} vm = {.listener = -1, .window = -1, .monitor = -1, .serial = -1, .lock = -1};

static void hear(int fd) { struct kevent e; EV_SET(&e, fd, EVFILT_READ, EV_ADD, 0, 0, NULL); kevent(queue, &e, 1, NULL, 0, NULL); }
static void hang_up(int *fd) { if (*fd >= 0) close(*fd); *fd = -1; }
static void say(const char *line) { if (vm.window >= 0) write(vm.window, line, strlen(line)); }
static void note(const char *what) {   // RUN_DIR/window.log: when the window came and went, and what the guest did then
 char *path = format("%s/window.log", vm.out); FILE *f = fopen(path, "a"); free(path);
 if (f) { fprintf(f, "%.3f %s\n", clock_gettime_nsec_np(CLOCK_REALTIME) / 1e9, what); fclose(f); }
}
static void *telling(void *line) { tell(vm.out, line); free(line); return NULL; }
static void tell_later(char *line) { pthread_t t; if (!pthread_create(&t, NULL, telling, line)) pthread_detach(t); }
// The guest's wall clock stood still while it was paused. 40 ms: about what the line takes to get there.
static char *time_line(void) { return format("VM_TIME %lld", (long long)(clock_gettime_nsec_np(CLOCK_REALTIME) / 1000000) + 40); }
static bool monitor(const char *command) {   // one QMP command, answered
 if (vm.monitor < 0) {
  if ((vm.monitor = dial(vm.out, "control.sock")) < 0) return false;
  struct timeval limit = {3, 0}; setsockopt(vm.monitor, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
  if (!monitor("qmp_capabilities")) { hang_up(&vm.monitor); return false; }
 }
 char *line = format("{\"execute\":\"%s\"}\n", command), text[8192]; size_t used = 0; ssize_t n; bool ok = write(vm.monitor, line, strlen(line)) == (ssize_t)strlen(line);
 free(line); if (!ok) return false;
 while (used < sizeof text - 1 && (n = read(vm.monitor, text + used, sizeof text - 1 - used)) > 0) {
  text[used += n] = 0; if (strstr(text, "\"error\"")) return false;
  char *answer = strstr(text, "{\"return\""); if (answer && strchr(answer, '\n')) return true;
 }
 return false;
}
// IOKit delivers on a serial dispatch queue. Only the runner loop owns QMP and the window state.
// Acknowledge idle requests immediately. Defer the actual sleep acknowledgement until QMP stops.
static io_connect_t power;
static io_object_t notifier;
static int events[2] = {-1, -1};
struct PowerEvent { natural_t type; long token; };
static void power_changed(void *context, io_service_t service, natural_t type, void *argument) {
 struct PowerEvent event = {type, (long)argument};
 if (type == kIOMessageCanSystemSleep) IOAllowPowerChange(power, event.token);
 else if (type == kIOMessageSystemWillSleep || type == kIOMessageSystemHasPoweredOn) {
  if (write(events[1], &event, sizeof event) != sizeof event && type == kIOMessageSystemWillSleep)
   IOAllowPowerChange(power, event.token);
 }
}
static void watch_power(void) {
 IONotificationPortRef port;
 if (pipe(events) || fcntl(events[1], F_SETFL, O_NONBLOCK) ||
     !(power = IORegisterForSystemPower(NULL, &port, power_changed, &notifier))) {
  note("cannot watch system sleep"); return;
 }
 hear(events[0]);
 IONotificationPortSetDispatchQueue(port, dispatch_queue_create("gbos.power", DISPATCH_QUEUE_SERIAL));
}
static void host_sleep(void) {
 // Any QEMU that is not parked yet (no window so far, the window just closed and LOCKING, or covered) must not run through
 // the Mac's sleep: it would miss the stop and the VM_TIME on wake. A parked one (STOPPED) is resumed by the next open.
 if (vm.state == STOPPED || vm.hostPaused) return;
 // A lost reply can mean that stop succeeded. Send cont on wake in either case.
 vm.hostPaused = true;
 if (monitor("stop")) note("host sleep: paused");
 else { hang_up(&vm.monitor); note("host sleep: pause unconfirmed"); }
}
static void host_wake(bool sync_clock) {
 if (!vm.hostPaused) return;
 vm.hostPaused = false;
 if (!monitor("cont")) {
  hang_up(&vm.monitor);
  if (!monitor("cont")) { note("host wake: resume failed"); return; }
 }
 note("host wake: resumed");
 if (sync_clock) tell_later(time_line());
}
static void lock_guest(void) {
 hang_up(&vm.serial); *vm.heard = 0; vm.act = now() + 3;
 if ((vm.serial = dial(vm.out, "serial.sock")) >= 0) { hear(vm.serial); write(vm.serial, "VM_LOCK\n", 8); }   // fits the FIFO
}
static void pause_guest(void) {
 vm.act = 0; vm.alone = now(); vm.look = vm.alone + 5; hang_up(&vm.serial); bool ok = monitor("stop"); vm.state = ok ? STOPPED : RUNNING;
 if (ok) vm.hostPaused = false;   // parked now: the host wake must not resume it, the next open does (and sets the clock)
 note(ok ? vm.locked ? "paused" : "paused, not locked" : "could not pause");
}
static void window_closed(void) {
 hang_up(&vm.window); if (!vm.opened || vm.state != RUNNING) return;
 host_wake(false);   // let Android handle VM_LOCK even if the window closed during host sleep
 note("window closed"); vm.opened = vm.locked = vm.covered = false; vm.state = LOCKING; vm.tries = 0; lock_guest();
}
static void window_opened(void) {
 bool was = vm.state == STOPPED; vm.opened = true; vm.act = vm.alone = 0; hang_up(&vm.serial);
 FILE *f = fopen(vm.mark, "w"); if (f) { fputs(vm.out, f); fclose(f); }
 if (was) {
  // The guest was paused before it could show its lock screen: keep the window covered until it does.
  if (!vm.locked) { vm.covered = true; say("cover\n"); }
  if (!monitor("cont")) { note("could not resume"); vm.opened = false; vm.alone = now(); say("gone\n"); return; }
  if (vm.covered) lock_guest();
  tell_later(time_line());
 }
 vm.state = RUNNING; note(was ? "resumed" : "window opened"); say("running\n");
}
static void guest_said(const char *text) {   // the answer to VM_LOCK
 size_t used = strlen(vm.heard), more = strlen(text), room = sizeof vm.heard - 1;
 if (used + more > room) { size_t drop = used + more - room; if (drop >= used) { text += drop - used; *vm.heard = 0; } else memmove(vm.heard, vm.heard + drop, used - drop + 1); }
 strlcat(vm.heard, text, sizeof vm.heard);
 bool locked = strstr(vm.heard, "VM_CONTROL locked"); char *open = strstr(vm.heard, "VM_CONTROL lock-none"); if (!locked && !(open && strchr(open, '\n'))) return;
 note(locked ? "guest locked" : strstr(vm.heard, "login screen") ? "guest at its login screen" : "guest has no PIN"); vm.locked = true; *vm.heard = 0; hang_up(&vm.serial); vm.act = 0;
 if (vm.covered) { vm.covered = false; usleep(300000); say("uncover\n"); }
 else if (vm.state == LOCKING) vm.act = now() + (locked ? 1.2 : .01);   // its animation takes 1 s; paused half way, it would end in front of the user
}
static void time_is_up(void) {
 if (vm.state == LOCKING && (vm.locked || vm.tries++)) pause_guest(); else if (vm.state == LOCKING || vm.covered) lock_guest(); else vm.act = 0;
}
static void window_said(char *text) {
 for (char *line; (line = strsep(&text, "\n"));) {
#ifdef GB_TEST_POWER
  if (!strcmp(line, "sleep")) host_sleep();
  if (!strcmp(line, "wake")) host_wake(true);
#endif
  if (!strcmp(line, "open")) window_opened(); else if (!strncmp(line, "tell ", 5)) tell_later(strdup(line + 5)); else if (!strcmp(line, "off")) told_to_stop = true;
 }
}
// macOS's own judgement: 1 normal, 2 warning, 4 critical. (A test names another counter.)
static bool memory_is_short(void) {
 int level = 0; size_t size = sizeof level; const char *name = getenv("GB_HVF_PRESSURE_SYSCTL") ?: "kern.memorystatus_vm_pressure_level";
 return !sysctlbyname(name, &level, &size, NULL, 0) && level >= 2;
}
// Nobody looks at the VM and no window is waiting to. Called every 5 s: has it been kept long enough?
static bool let_go(void) {
 if (!vm.alone || now() < vm.look) return false;
 vm.look = now() + 5;
 if (!vm.keep) return false;
 bool old = now() >= vm.alone + vm.keep; if (!old && !memory_is_short()) return false;
 note(old ? "kept long enough: powering off" : "memory is short: powering off"); return true;
}
// From here on a new window finds no VM to open, and a new gbos-run waits for this one (see vm.lock in main).
static void say_goodbye(void) {
 if (vm.opened || vm.state != RUNNING || vm.alone) unlink(vm.mark);
 char *path = format("%s/run.sock", vm.out); unlink(path); free(path); hang_up(&vm.listener);
 if (vm.lock >= 0) { ftruncate(vm.lock, 0); pwrite(vm.lock, "ending", 6, 0); }
}
// Until the VM ends (true), or until we are told to stop or the time is up (false).
static bool serve(pid_t pid, double limit, int *code) {
 struct sockaddr_un a = {.sun_family = AF_UNIX}; char *path = format("%s/run.sock", vm.out);
 if (strlcpy(a.sun_path, path, sizeof a.sun_path) < sizeof a.sun_path && (vm.listener = socket(AF_UNIX, SOCK_STREAM, 0)) >= 0) {
  if (bind(vm.listener, (struct sockaddr *)&a, sizeof a) || listen(vm.listener, 4)) hang_up(&vm.listener); else hear(vm.listener);
 }
 for (;;) {
  int status; if (waitpid(pid, &status, WNOHANG) == pid) { *code = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status); return true; }
  if (told_to_stop || (limit && now() >= limit)) return false;
  if (vm.act && now() >= vm.act) time_is_up();
  double next = vm.act && (!limit || vm.act < limit) ? vm.act : limit;
  if (vm.alone && (!next || vm.look < next)) next = vm.look;
  double left = next - now(); if (left < 0) left = 0;
  struct timespec t = {(time_t)left, (long)((left - (time_t)left) * 1e9)}; struct kevent e; char text[2048];
  if (kevent(queue, NULL, 0, &e, 1, next ? &t : NULL) <= 0) { if (let_go()) return false; continue; }   // nothing is waiting, so no window either
  if (e.filter == EVFILT_SIGNAL) { if (e.ident != SIGCHLD) told_to_stop = true; continue; }
  int fd = (int)e.ident;
  if (fd == events[0]) {
   struct PowerEvent event;
   if (read(fd, &event, sizeof event) == sizeof event) {
    if (event.type == kIOMessageSystemWillSleep) { host_sleep(); IOAllowPowerChange(power, event.token); }
    else host_wake(true);
   }
   continue;
  }
  if (fd == vm.listener) {
   int new = accept(fd, NULL, NULL), yes = 1; if (new < 0) continue;
   if (vm.window >= 0) hang_up(&vm.window);   // one window; the newest wins
   setsockopt(new, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes); vm.window = new; hear(new); continue;
  }
  ssize_t n = read(fd, text, sizeof text - 1); if (n > 0) text[n] = 0;
  if (fd == vm.window) { if (n > 0) window_said(text); else window_closed(); }
  else if (fd == vm.serial) { if (n > 0) guest_said(text); else hang_up(&vm.serial); }
  else close(fd);
 }
}

static char *find_netsimd(void) {
 const char *own = getenv("GBOS_NETSIMD"); if (own && !access(own, X_OK)) return strdup(own);
 // The last two are where prereqs.sh puts the SDK when it installs one through Homebrew.
 const char *sdk[] = {getenv("ANDROID_SDK"), getenv("ANDROID_HOME"), getenv("ANDROID_SDK_ROOT"), format("%s/Library/Android/sdk", getenv("HOME") ?: ""),
                      "/opt/homebrew/share/android-commandlinetools", "/usr/local/share/android-commandlinetools"};
 for (size_t i = 0; i < sizeof sdk / sizeof *sdk; i++) if (sdk[i]) { char *p = format("%s/emulator/netsimd", sdk[i]); if (!access(p, X_OK)) return p; free(p); }
 return NULL;
}
static int free_port(void) {
 struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)}; socklen_t n = sizeof a;
 int fd = socket(AF_INET, SOCK_STREAM, 0); bind(fd, (struct sockaddr *)&a, n); getsockname(fd, (struct sockaddr *)&a, &n); close(fd);
 return ntohs(a.sin_port);
}

static void write_command(const char *path, long limit) {
 FILE *f = fopen(path, "w"); if (!f) die("%s: %s", path, strerror(errno));
 fputs("{\n  \"command\": [", f);
 for (int i = 0; i < words; i++) {
  fprintf(f, "%s\n    \"", i ? "," : "");
  for (unsigned char *c = (unsigned char *)command[i]; *c; c++) { if (*c == '"' || *c == '\\') fputc('\\', f); if (*c < 32) fprintf(f, "\\u%04x", *c); else fputc(*c, f); }
  fputc('"', f);
 }
 fprintf(f, "\n  ],\n  \"seconds\": %ld\n}\n", limit); fclose(f);
}

int main(int argc, char **argv) {
 if (argc == 4 && !strcmp(argv[1], "--tell")) return tell(argv[2], argv[3]) ? 0 : 1;
 if (argc < 3 || argv[1][0] == '-') die("usage: gbos-run WORK RUN_NAME [options]; see host/gbos-run.c");
 umask(077);
 char *work = realpath(argv[1], NULL), *name = argv[2], *image = NULL, *display = "1920x1200"; if (!work) die("missing: %s", argv[1]);
 long seconds = 0, memory = 4096, cpus = 6, adb = 0; bool snapshot = false, offline = false, silent = false, no_bluetooth = false, viewer = false, show = false;
 for (int i = 3; i < argc; i++) {
  struct { const char *name; bool *flag; long *number; char **text; } options[] = {
   {"--snapshot", &snapshot}, {"--offline", &offline}, {"--no-audio", &silent}, {"--no-bluetooth", &no_bluetooth}, {"--viewer", &viewer}, {"--print", &show},
   {"--seconds", NULL, &seconds}, {"--memory", NULL, &memory}, {"--cpus", NULL, &cpus}, {"--adb-port", NULL, &adb}, {"--display", NULL, NULL, &display}, {"--image", NULL, NULL, &image}};
  size_t n = sizeof options / sizeof *options, k = 0; while (k < n && strcmp(argv[i], options[k].name)) k++;
  if (k == n || (!options[k].flag && i + 1 >= argc)) die("unknown or incomplete option: %s", argv[i]);
  char *end = "";
  if (options[k].flag) *options[k].flag = true; else if (options[k].text) *options[k].text = argv[++i]; else *options[k].number = strtol(argv[++i], &end, 10);
  if (*end) die("%s wants a number", options[k].name);
 }
 if (!*name || strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") != strlen(name)) die("bad run name: %s", name);
 int width, height; char rest;
 if (sscanf(display, "%dx%d%c", &width, &height, &rest) != 2 || width < 320 || height < 200) die("--display wants WIDTHxHEIGHT");
 if (memory < 1024 || cpus < 1 || cpus > 64 || seconds < 0) die("--memory, --cpus or --seconds out of range");
 if (adb && (offline || adb < 1024 || adb > 65535)) die("--adb-port requires networking and an unprivileged TCP port");
 if (image && !(image = realpath(image, NULL))) die("missing image folder"); if (!image) image = format("%s/image", work);
 char *host = format("%s/host", work), *beta = getenv("UTM_BETA_APP") ? strdup(getenv("UTM_BETA_APP")) : format("%s/UTM-beta/UTM.app", work), *utm = realpath(beta, NULL) ?: beta;
 char *viewer_path = format("%s/Googlebook VM.app/Contents/MacOS/GooglebookViewer", host);
 char *needed[] = {format("%s/qemu-interop", host), format("%s/qemu-aarch64-softmmu", host), format("%s/virgl_render_server", host), format("%s/googlebook.raw", image),
                   format("%s/initrd.img", image), format("%s/kernel.Image", image), format("%s/Contents/Frameworks", utm), viewer ? viewer_path : host};
 for (size_t i = 0; i < sizeof needed / sizeof *needed; i++) if (!exists(needed[i])) die("missing: %s", needed[i]);

 char *logs = format("%s/logs", work), *out = format("%s/%s", logs, name); mkdir(logs, 0700);
 if (!show) {
  // The kernel drops this lock when we end, however we end. A VM that is just powering off is worth waiting for.
  int lock = vm.lock = open(format("%s/vm.lock", logs), O_RDWR | O_CREAT | O_CLOEXEC, 0600); double patience = now() + 45; char last[7] = "";
  while (lock < 0 || flock(lock, LOCK_EX | LOCK_NB)) {
   if (lock < 0 || now() > patience || pread(lock, last, 6, 0) != 6 || strcmp(last, "ending")) die("another VM from this folder is already running");
   usleep(50000);
  }
  // A gbos-run that crashed leaves its QEMU behind, with this very disk open. Two of them would ruin it.
  char held[32] = "", path[PROC_PIDPATHINFO_MAXSIZE] = ""; int orphan = pread(lock, held, sizeof held - 1, 0) > 5 && !strncmp(held, "qemu ", 5) ? atoi(held + 5) : 0;
  if (orphan > 1 && proc_pidpath(orphan, path, sizeof path) > 0 && !strcmp(path, realpath(needed[0], NULL) ?: "")) {
   kill(orphan, SIGCONT); kill(orphan, SIGTERM);
   for (int i = 0; i < 200 && !kill(orphan, 0); i++) { if (i == 160) kill(orphan, SIGKILL); usleep(50000); }
   if (!kill(orphan, 0)) die("an older VM (process %d) still has the disk open", orphan);
  }
  ftruncate(lock, 0);
  if (strlen(out) + strlen("/control.sock") >= sizeof ((struct sockaddr_un *)0)->sun_path) die("the path of the work folder is too long for macOS: %s", work);
  if (mkdir(out, 0700)) die("%s: %s", out, strerror(errno));
 }
 queue = kqueue(); int signals[] = {SIGTERM, SIGINT, SIGHUP, SIGCHLD};
 for (int i = 0; i < 4; i++) { struct kevent e; signal(signals[i], signals[i] == SIGCHLD ? SIG_DFL : SIG_IGN); EV_SET(&e, signals[i], EVFILT_SIGNAL, EV_ADD, 0, 0, NULL); kevent(queue, &e, 1, NULL, 0, NULL); }

 char *base = contents(format("%s/cmdline.txt", image)) ?: strdup(CMDLINE);
 char *line = base;   // the words below are read by our init file in the vendor image (quartz-vm.rc)
 if (on("GB_HVF_TPM0_PLACEHOLDER", true)) line = format("%s androidboot.gbos_tpm0=none", line);
 if (on("GB_HVF_NO_BOOTANIM", true)) line = format("%s androidboot.gbos_bootanim=off", line);
 if (on("GB_HVF_IDLE_GUARD", true)) line = format("%s androidboot.gbos_idle=guard", line);
 if (on("GB_HVF_EARLY_POWER", true)) line = format("%s androidboot.gbos_power=early", line);
 line = format("%s androidboot.gbos_init=%s", line, on("GB_HVF_FAST_INIT", true) ? "fast usbhid.quirks=0x0627:0x0001:0x400" : "wait");
 if (adb) line = format("%s androidboot.gb_hvf_id=%s", line, name);
 char *netsimd = no_bluetooth || show ? NULL : find_netsimd(); pid_t netsim = 0; int bluetooth = 0;
 if (netsimd) {   // it ends by itself when QEMU disconnects
  char *folder = format("%s/netsim", out); mkdir(folder, 0700); bluetooth = free_port();
  char *run[] = {netsimd, "--hci-port", format("%d", bluetooth), "--no-web-ui", "--no-cli-ui", "--logtostderr", "--instance", "27", NULL}, *more[] = {format("TMPDIR=%s", folder), NULL};
  netsim = start(run, with(environ, more), folder, format("%s/netsim.log", out));
  line = format("%s androidboot.product.vendor.sku=vmbt", line);
 }
 printf("bluetooth: %s\n", netsimd ? format("virtual controller (%s)", netsimd) : "none"); fflush(stdout);

 add(needed[0], "-L", format("%s/Contents/Resources/qemu", utm), "-nodefaults", "-vga", "none", "-name", name, "-nic", "none",
     "-device", "virtio-gpu-gl-pci,hostmem=8G,blob=true,venus=true",
     "-global", format("virtio-gpu-gl-pci.xres=%d", width), "-global", format("virtio-gpu-gl-pci.yres=%d", height),
     "-cpu", "host", "-smp", format("cpus=%ld,sockets=1,cores=%ld,threads=1", cpus, cpus),
     "-machine", "virt,gic-version=3,highmem=on,highmem-ecam=off", "-accel", "hvf,ipa-granule-size=0x1000", "-m", format("%ld", memory), "-audio", "none",
     "-kernel", needed[5], "-initrd", needed[4], "-append", line,
     "-drive", format("if=none,media=disk,id=driveimage,format=raw,file=%s", needed[3]),
     "-device", "virtio-blk-pci,drive=driveimage", "-device", "virtio-serial", "-no-reboot",
     "-device", "qemu-xhci,id=xhci,addr=0x5", "-device", "usb-kbd,id=keyboard,bus=xhci.0",
     "-device", "usb-mouse,id=mouse,bus=xhci.0", "-display", "none",
     "-spice", "unix=on,addr=spice.sock,disable-ticketing=on,disable-copy-paste=on,disable-agent-file-xfer=on,gl=es",
     "-chardev", "socket,id=serial0,path=serial.sock,server=on,wait=off,logfile=serial.log", "-serial", "chardev:serial0",
     "-qmp", "unix:qmp.sock,server=on,wait=off", "-qmp", "unix:control.sock,server=on,wait=off", NULL);
 if (snapshot) add("-snapshot", NULL);
 if (!offline) add("-netdev", adb ? format("user,id=googlebooknet,ipv6=off,hostfwd=tcp:127.0.0.1:%ld-:5555", adb) : "user,id=googlebooknet,ipv6=off",
                   "-device", "usb-net,id=ethernet,netdev=googlebooknet,bus=xhci.0,mac=52:54:00:12:34:56", NULL);
 // /dev/hvc0 in the guest; the Bluetooth service there speaks HCI over it.
 if (netsimd) add("-chardev", format("socket,id=bluetooth,host=127.0.0.1,port=%d,reconnect-ms=500", bluetooth), "-device", "virtconsole,chardev=bluetooth", NULL);
 if (!silent) {
  const char *record = getenv("GB_HVF_SOUND_FILE");
  add("-audiodev", record ? format("wav,id=audio0,path=%s", record) : "coreaudio,id=audio0", NULL);
  // Android's USB manager waits 2.5 s for any sound card that was there before it. On a USB bus of its own, which our
  // vendor image keeps from that manager (ueventd.rc), the card is just the built-in speaker.
  if (on("GB_HVF_SOUND_BUS", true)) add("-device", "qemu-xhci,id=soundbus,addr=0x10", "-device", "usb-audio,audiodev=audio0,bus=soundbus.0", NULL);
  else add("-device", "usb-audio,audiodev=audio0,bus=xhci.0", NULL);
 }
 if (show) { for (int i = 0; i < words; i++) puts(command[i]); return 0; }

 char *icd = getenv("GB_HVF_MOLTENVK_ICD");
 char *more[] = {format("VM_QEMU_LIBRARY=%s", needed[1]), format("DYLD_FRAMEWORK_PATH=%s/Contents/Frameworks", utm), format("RENDER_SERVER_EXEC_PATH=%s", needed[2]),
                 icd ? format("VK_DRIVER_FILES=%s", icd) : format("VK_DRIVER_FILES=%s/Contents/Resources/vulkan/icd.d/MoltenVK_icd.json", utm), "ANGLE_DEFAULT_PLATFORM=metal",
                 format("XDG_RUNTIME_DIR=%s", out), format("TMPDIR=%s", out), "APP_SANDBOX_GROUP_ID", NULL};
 write_command(format("%s/command.json", out), seconds);
 int code = 0; pid_t qemu = start(command, with(environ, more), out, format("%s/host.log", out)), front = 0;
 printf("PID %d logs %s\n", qemu, out); fflush(stdout);
 char *owner = format("qemu %d", qemu); pwrite(vm.lock, owner, strlen(owner), 0);
 bool gone = false;
 if (viewer) {
  char *socket = format("%s/spice.sock", out); double limit = now() + 10;
  while (!exists(socket) && now() < limit && !told_to_stop && !(gone = ended(qemu, now() + .05, &code)));
  char *run[] = {viewer_path, socket, NULL};
  if (!gone && exists(socket)) front = start(run, environ, out, format("%s/viewer.log", out));
 }
 vm.out = out; vm.mark = format("%s/.resident", work);
 const char *minutes = getenv("GB_HVF_PARK_MINUTES"); vm.keep = 60 * (minutes && *minutes ? atof(minutes) : 30);
 if (!gone) watch_power();
 if (!gone) gone = serve(qemu, seconds ? now() + seconds : 0, &code);
 say_goodbye();
 if (power) IODeregisterForSystemPower(&notifier);
 if (!gone) host_wake(false);
 if (!gone && vm.state == STOPPED && monitor("cont")) tell(out, time_line());   // a paused guest cannot shut down
 if (front) { int ignored; if (!ended(front, now() + .01, &ignored)) { kill(front, SIGTERM); ended(front, now() + 3, &ignored); } }
 if (!gone && tell(out, "VM_POWEROFF")) gone = ended(qemu, now() + 30, &code);
 if (!gone) { kill(-qemu, SIGTERM); if (!ended(qemu, now() + 8, &code)) { kill(-qemu, SIGKILL); ended(qemu, 0, &code); } }
 if (netsim) { int ignored; if (!ended(netsim, now() + 3, &ignored)) stop_group(netsim, 2); }
 char *pending = format("%s/result.json.tmp", out); FILE *f = fopen(pending, "w");
 if (f) { fprintf(f, "{\"exit_code\": %d}", code); fclose(f); rename(pending, format("%s/result.json", out)); }
 printf("exit %d\n", code);
 return 0;
}
