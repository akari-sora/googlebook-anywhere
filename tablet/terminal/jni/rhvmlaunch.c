// SPDX-License-Identifier: Apache-2.0
/*
 * rhvmlaunch: host-side launcher for the Terminal's Debian "VM" on rehost.
 *
 * Runs in the rehost app outside any tawcroot instance and listens on the
 * abstract socket @dev.iml1s.googlebook.rehost.vmlaunch, a name tawcroot lets
 * guest processes reach (abstract_rehost_bridge). The crosvm stand-in sends
 * "START <cid> <name>"; the launcher writes <deb>/tawcroot/vsock_cid and
 * starts
 *     tawcroot -r <deb>/root --owners <binds> -- env -i ... rh-vm-init
 * in its own session, answers "OK pid=N", copies the instance's output as
 * "C <line>" and ends with "EXIT <status>". If the stand-in goes away first
 * (virtmgr killed it), the whole process tree of the instance is stopped:
 * SIGTERM, then SIGKILL after 3 s. One VM at a time.
 *
 * usage: rhvmlaunch TAWCROOT DEBDIR
 *   DEBDIR holds root/ (the Debian tree), tawcroot/ (its store) and vsockdev.
 *
 * -DRHVM_LIB (part of libprobe_r12_jni.so, switch ro.rh.term_proc=1): the same
 * launcher and device watcher as threads of the app's :sys_term process, so
 * they are no child processes, and the relay from the instance's vsock port
 * 7681 to ttyd's socket runs here too (rh-vm-init then starts no socat).
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#ifdef RHVM_LIB
#include <pthread.h>
#endif

#define LAUNCHER_NAME "dev.iml1s.googlebook.rehost.vmlaunch"
#define MAXP 4096

static const char *g_tw, *g_deb, *g_guest;
/* A person's own installation (ro.rh.term_person=1; switch file DEBDIR/../person): the tree is made at the first START
 * out of the files that the app's own "Install" left (rhimage.c), one for each user of the guest. */
static int g_person;
static int g_watch;   /* ro.rh.term_watch=1, the word "watch" in that file: device_watcher() sleeps until a folder changes */
static int g_helpers; /* ro.rh.term_helpers=1, the file term-helpers beside it: device_sockets() leaves the machine's own helpers their names */
static char g_term[MAXP];   /* the folder of all trees */
static int g_no_room;   /* there is too little room for the tree, and somebody waits for it */
static int g_asked;   /* the app asked at the open port of this START: its window stands */
static char g_user[12] = "10";   /* the guest's user whose Terminal asked, from the stand-in */
static int backup_bind(char **argv, int max);
static int g_gui;   /* terminal/gui switch: DEBDIR/../gui exists */
static int shared_folder_binds(char **argv, int max);
static int wayland_bridge_bind(char **argv, int max);
static int g_bridge;   /* the app's wayland bridge is bound into this instance */
static int g_bridge_sw;   /* per-app windows switch: DEBDIR/../gui-bridge exists */
static FILE *g_log;

static double now(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

#define TREE_ROOM 2000000000ull   /* above what librhimage.so asks for (1864 MiB: `want` in rhimage.c), else it starts again and again */

static unsigned long long room(void)
{
	struct statvfs v;
	return statvfs(g_term, &v) ? 0 : (unsigned long long)v.f_bavail * v.f_frsize;
}

static void logf_(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	fprintf(g_log, "%.3f rhvmlaunch: ", now());
	vfprintf(g_log, fmt, ap);
	fputc('\n', g_log);
	fflush(g_log);
	va_end(ap);
}

static uid_t peer_uid(int fd)
{
	struct ucred uc;
	socklen_t l = sizeof uc;
	return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &uc, &l) ? (uid_t)-1 : uc.uid;
}

static void say(int fd, const char *fmt, ...)
{
	char b[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n > 0) (void)!send(fd, b, (size_t)n, MSG_NOSIGNAL);
}

/* All descendants of `root` (root included), found through /proc/<pid>/stat.
 * Collected before signalling so reparented orphans are not missed. */
static int collect_tree(pid_t root, pid_t *out, int cap)
{
	static pid_t pid[MAXP], ppid[MAXP];
	int n = 0;
	DIR *d = opendir("/proc");
	struct dirent *e;
	while (d && (e = readdir(d)) && n < MAXP) {
		char p[64], buf[512];
		if (e->d_name[0] < '0' || e->d_name[0] > '9') continue;
		snprintf(p, sizeof p, "/proc/%s/stat", e->d_name);
		int fd = open(p, O_RDONLY | O_CLOEXEC);
		if (fd < 0) continue;
		ssize_t r = read(fd, buf, sizeof buf - 1);
		close(fd);
		if (r <= 0) continue;
		buf[r] = 0;
		char *cp = strrchr(buf, ')');
		int pp;
		char st;
		if (!cp || sscanf(cp + 1, " %c %d", &st, &pp) != 2) continue;
		pid[n] = (pid_t)atoi(e->d_name);
		ppid[n] = pp;
		n++;
	}
	if (d) closedir(d);
	int m = 0;
	out[m++] = root;
	for (int i = 0; i < m && m < cap; i++)
		for (int j = 0; j < n && m < cap; j++)
			if (ppid[j] == out[i]) out[m++] = pid[j];
	return m;
}

/* The launcher is a child subreaper, so every process of the instance,
 * orphans included, stays in its tree. Stop them all and reap. */
static void stop_all(void)
{
	static pid_t tree[MAXP];
	int n = collect_tree(getpid(), tree, MAXP);
	for (int i = 1; i < n; i++) kill(tree[i], SIGTERM);
	for (int w = 0; w < 30; w++) {
		int alive = 0;
		while (waitpid(-1, NULL, WNOHANG) > 0) {}
		for (int i = 1; i < n; i++)
			if (kill(tree[i], 0) == 0) alive++;
		if (!alive) break;
		usleep(100000);
	}
	for (int i = 1; i < n; i++) kill(tree[i], SIGKILL);
	while (waitpid(-1, NULL, WNOHANG) > 0) {}
	logf_("stopped %d processes of the instance", n - 1);
}

/* Keep the instance off the slowest CPU cluster. Shell work is many short
 * processes; the scheduler places each new one on an idle (little, low-clock,
 * deep-sleeping) core before its load can move it. Tab S9, fork+exec of
 * /bin/true under tawcroot: 7.6-7.9 ms unpinned, 4.4-4.7 ms on a little core,
 * 2.1 ms on the mid cores. Returns the number of CPUs to keep (in *want), 0 for
 * no change. RH_VM_ALL_CPUS=1 keeps the inherited mask. */
static int fast_cpus(cpu_set_t *want)
{
	if (getenv("RH_VM_ALL_CPUS") && !strcmp(getenv("RH_VM_ALL_CPUS"), "1")) return 0;
	cpu_set_t have;
	if (sched_getaffinity(0, sizeof have, &have)) return 0;
	long freq[CPU_SETSIZE] = { 0 }, lo = 0, hi = 0;
	for (int c = 0; c < CPU_SETSIZE; c++) {
		if (!CPU_ISSET(c, &have)) continue;
		char p[96];
		snprintf(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
		FILE *f = fopen(p, "r");
		if (!f) continue;
		if (fscanf(f, "%ld", &freq[c]) != 1) freq[c] = 0;
		fclose(f);
		if (freq[c] && (!lo || freq[c] < lo)) lo = freq[c];
		if (freq[c] > hi) hi = freq[c];
	}
	if (!lo || hi <= lo) return 0;   /* one cluster, or unknown */
	CPU_ZERO(want);
	for (int c = 0; c < CPU_SETSIZE; c++)
		if (freq[c] > lo) CPU_SET(c, want);
	return CPU_COUNT(want);
}

/* In a forked child, before its exec: only async-signal-safe calls, because
 * -DRHVM_LIB forks a process with many threads. There the runtime also blocks
 * signals (SIGPIPE among them) and holds descriptors that must not reach the
 * instance. */
static void child_setup(void)
{
	setsid();
#ifdef RHVM_LIB
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_IGN);   /* as the launcher process leaves it */
#endif
}

static void child_close_fds(void)
{
#ifdef RHVM_LIB
	if (syscall(__NR_close_range, 3, ~0U, 0))
		for (int fd = 3; fd < 4096; fd++) close(fd);
#endif
}

static pid_t spawn_vm(unsigned cid, int out_fd)
{
	char p[MAXP];
	snprintf(p, sizeof p, "%s/tawcroot", g_deb);
	mkdir(p, 0700);
	snprintf(p, sizeof p, "%s/tawcroot/vsock_cid", g_deb);
	FILE *f = fopen(p, "w");
	if (!f) return -1;
	fprintf(f, "%u\n", cid);
	fclose(f);
	snprintf(p, sizeof p, "%s/tawcroot/distro_init", g_deb);   /* see tawcroot_distro_init_session */
	close(open(p, O_WRONLY | O_CREAT | O_CLOEXEC, 0600));

	/* Everything the child needs is made here, before the fork. */
	cpu_set_t want;
	int fast = fast_cpus(&want);
	if (fast) logf_("instance kept on the %d faster CPUs (RH_VM_ALL_CPUS=1 to keep all)", fast);
	static char root[MAXP], vsdev[MAXP], vsb[MAXP + 16];
	snprintf(root, sizeof root, "%s/root", g_deb);
	snprintf(vsdev, sizeof vsdev, "%s/vsockdev", g_deb);
	close(open(vsdev, O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
	snprintf(vsb, sizeof vsb, "%s:/dev/vsock", vsdev);
	static char cmdb[MAXP + 32];
	snprintf(cmdb, sizeof cmdb, "%s/cmdline:/proc/cmdline", g_deb);
	/* No BPF without a VM: the guest agent's port monitor reads the rehost
	 * stand-in (terminal/debian/tcpstates-libbpf) in place of the image's
	 * /usr/sbin/tcpstates-libbpf, whose file stays as it is. */
	static char tss[MAXP + 64], tsb[MAXP + 96];
	snprintf(tss, sizeof tss, "%s/root/usr/local/lib/rehost/tcpstates-libbpf", g_deb);
	snprintf(tsb, sizeof tsb, "%s:/usr/sbin/tcpstates-libbpf", tss);
	/* The instance is a tawcroot init session, like the VM's own init: PID 1,
	 * hostname debian, emulated capabilities (the unit's own setpriv drop
	 * works). Its store's distro_init keeps the kernel's netlink answers and
	 * the guest's own no_new_privs (sudo). RH_VM_INIT=0 runs it plain. */
	const char *vi = getenv("RH_VM_INIT");
	const char *ac = getenv("RH_AGENT_CMD");   /* test hook: replace the agent */
	static char agent[512];
	char *argv[64];
	int a = 0;
	argv[a++] = (char *)g_tw;
	argv[a++] = "-r";
	argv[a++] = root;
	if (!vi || strcmp(vi, "0")) {
		argv[a++] = "--init";
		argv[a++] = "--all-caps";
	}
	argv[a++] = "--owners";
	argv[a++] = "-b"; argv[a++] = "/dev:/dev";
	argv[a++] = "-b"; argv[a++] = "/proc:/proc";
	argv[a++] = "-b"; argv[a++] = "/sys:/sys";
	argv[a++] = "-b"; argv[a++] = vsb;
	argv[a++] = "-b"; argv[a++] = cmdb;   /* /proc/cmdline as the VM's kernel saw it (serve) */
	if (g_gui) a += shared_folder_binds(argv + a, 16);
	a += wayland_bridge_bind(argv + a, 2);
	a += backup_bind(argv + a, 2);
	if (access(tss, X_OK) == 0) { argv[a++] = "-b"; argv[a++] = tsb; }
	argv[a++] = "--";
	argv[a++] = "/usr/bin/env";
	argv[a++] = "-i";
	argv[a++] = "PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin";
	argv[a++] = "HOME=/root";
	argv[a++] = "TERM=xterm";
	argv[a++] = "LANG=C.UTF-8";
	if (ac && *ac) {
		snprintf(agent, sizeof agent, "RH_AGENT_CMD=%s", ac);
		argv[a++] = agent;
	}
#ifdef RHVM_LIB
	argv[a++] = "RH_TTYD_RELAY=1";   /* rh-vm-init: no socat, relay_start() below */
#endif
	argv[a++] = "/usr/local/sbin/rh-vm-init";
	argv[a] = NULL;

	pid_t pid = fork();
	if (pid != 0) return pid;
	child_setup();
	/* The kernel intersects with the cpuset (a top-app-only prime core is
	 * dropped); EINVAL only if nothing is left, then the old mask stays. */
	if (fast) sched_setaffinity(0, sizeof want, &want);
	dup2(out_fd, 1);
	dup2(out_fd, 2);
	int nul = open("/dev/null", O_RDONLY);
	if (nul >= 0) dup2(nul, 0);
	child_close_fds();
	if (chdir(root)) _exit(126);
	execv(g_tw, argv);
	_exit(127);
}

/* Sound (terminal/gui): the instance's PulseAudio serves its null sink's
 * monitor on a socket in the tree; librhaudio.so (next to this launcher)
 * plays it with AAudio here on the host, as crosvm_vu_snd does in the VM.
 * Started with the instance, stopped with it (stop_all). */
static void spawn_audio(void)
{
	char exe[MAXP];
#ifdef RHVM_LIB
	snprintf(exe, sizeof exe - 32, "%s", g_tw);   /* the same folder; our own exe is the app's */
#else
	ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 32);
	if (n <= 0) return;
	exe[n] = 0;
#endif
	char *slash = strrchr(exe, '/');
	if (!slash) return;
	snprintf(slash + 1, sizeof exe - (size_t)(slash + 1 - exe), "librhaudio.so");
	if (access(exe, X_OK)) return;
	static char sock[MAXP];
	snprintf(sock, sizeof sock, "%s/root/run/user/1000/pulse/rh-out.sock", g_deb);
	pid_t p = fork();
	if (p == 0) {
		child_setup();
		child_close_fds();
		execl(exe, "rhaudio", sock, (char *)NULL);
		_exit(127);
	}
	logf_("audio player pid %d (%s)", (int)p, sock);
}

/* /mnt/shared (terminal/gui). The VM serves /storage/emulated/<user> over
 * virtiofs (crosvm_vu_fs --tag=android) and lets through only the folders the
 * user shared in the app (allowlist; SharedPreferences terminal_settings,
 * shared_folders_uris, SAF tree URIs "…/tree/primary%3A<path>"). Here each
 * shared folder of the guest's /data/media/<user> is bound at the same place
 * under /mnt/shared, read at instance start. Up to max/2 folders. */
static int url_decode(const char *s, char *out, size_t n)
{
	size_t o = 0;
	for (; *s && o + 1 < n; s++) {
		if (s[0] == '%' && s[1] && s[2]) {
			char h[3] = { s[1], s[2], 0 };
			out[o++] = (char)strtol(h, NULL, 16);
			s += 2;
		} else {
			out[o++] = *s;
		}
	}
	out[o] = 0;
	return (int)o;
}

static int shared_folder_binds(char **argv, int max)
{
	static char binds[8][MAXP + 64];
	int a = 0, nb = 0;
	if (!g_guest) return 0;
	const char *u = getenv("RH_SHARED_USER");
	const char *const users[] = { g_user, "0" };     /* a person's installation: the asking user's folders and no other's */
	for (int k = u ? -1 : 0; k < (g_person ? 1 : 2) && !nb; k++) {
		const char *user = k < 0 ? u : users[k];
		char pf[MAXP];
		snprintf(pf, sizeof pf, "%s/data/user/%s/com.android.virtualization.terminal/shared_prefs/terminal_settings.xml",
			 g_guest, user);
		FILE *f = fopen(pf, "r");
		if (!f) continue;
		char line[4096];
		int in_set = 0;
		while (fgets(line, sizeof line, f) && nb < 8 && a + 2 <= max) {
			if (strstr(line, "name=\"shared_folders_uris\"")) in_set = 1;
			if (!in_set) continue;
			char *t = strstr(line, "/tree/primary%3A"), *e;
			if (t && (e = strstr(t, "</string>"))) {
				*e = 0;
				char rel[MAXP], host[MAXP], mnt[MAXP];
				url_decode(t + 16, rel, sizeof rel);
				if (strstr(rel, "..") || strchr(rel, ':')) continue;
				snprintf(host, sizeof host, "%s/data/media/%s/%s", g_guest, user, rel);
				struct stat st;
				if (stat(host, &st) || !S_ISDIR(st.st_mode)) continue;
				/* a real directory in the tree, so `ls /mnt/shared` shows it */
				snprintf(mnt, sizeof mnt, "%s/root/mnt/shared/%s", g_deb, rel);
				char *p = mnt + strlen(g_deb) + 6;
				for (; *p; p++)
					if (*p == '/') { *p = 0; mkdir(mnt, 0755); *p = '/'; }
				mkdir(mnt, 0755);
				snprintf(binds[nb], sizeof binds[nb], "%s:/mnt/shared/%s", host, rel);
				argv[a++] = "-b";
				argv[a++] = binds[nb++];
				logf_("shared folder %s -> /mnt/shared/%s", host, rel);
			}
			if (strstr(line, "</set>")) in_set = 0;
		}
		fclose(f);
		if (!nb) logf_("no shared folders in %s", pf);
	}
	return a;
}

/* Per-app windows (terminal/gui). The Terminal app runs its own Wayland
 * compositor (libwayland_android_bridge: each toplevel becomes a
 * WaylandActivity) on files/wayland-0. In the VM, crosvm carries it into the
 * guest (virtio-gpu cross-domain) when the user turned on Settings ->
 * wayland_bridge, the guest gets `wayland_bridge` on its command line, and the
 * image's enable_display exports WAYLAND_DISPLAY=wayland-proxy-0. Here the
 * app's socket itself is bound there, so Debian's Wayland clients connect to
 * the app directly. Own switch, DEBDIR/../gui-bridge (files/term/gui-bridge):
 * with it the bridge is wired whenever the app's socket exists; the app's own
 * Settings -> wayland_bridge value is logged (in the VM it also needs the
 * gfxstream mode). Decided at instance start. */
static int wayland_bridge_bind(char **argv, int max)
{
	static char b[MAXP + 64];
	g_bridge = 0;
	if (!g_bridge_sw || !g_guest || max < 2) return 0;
	const char *u = getenv("RH_SHARED_USER");
	const char *const users[] = { g_user, "0" };
	for (int k = u ? -1 : 0; k < (g_person ? 1 : 2); k++) {
		const char *user = k < 0 ? u : users[k];
		char pf[MAXP], sock[MAXP], line[1024];
		snprintf(pf, sizeof pf, "%s/data/user/%s/com.android.virtualization.terminal/shared_prefs/terminal_settings.xml",
			 g_guest, user);
		FILE *f = fopen(pf, "r");
		if (!f) continue;
		int on = 0;
		while (fgets(line, sizeof line, f))
			if (strstr(line, "name=\"wayland_bridge\"") && strstr(line, "value=\"true\"")) on = 1;
		fclose(f);
		snprintf(sock, sizeof sock, "%s/data/user/%s/com.android.virtualization.terminal/files/wayland-0", g_guest, user);
		struct stat st;
		int have = !stat(sock, &st) && S_ISSOCK(st.st_mode);
		logf_("wayland bridge: setting %s, app socket %s", on ? "on" : "off", have ? "present" : "absent");
		if (!have) return 0;
		snprintf(b, sizeof b, "%s:/run/user/1000/wayland-proxy-0", sock);
		argv[0] = "-b";
		argv[1] = b;
		g_bridge = 1;
		return 2;
	}
	return 0;
}

/* The tree of an installation that the person reset with "back up" stands beside the new one; the image's restore-backup
 * reads it at /mnt/backup, where the VM mounts the old disk. */
static int backup_bind(char **argv, int max)
{
	static char b[MAXP + 64];
	char mnt[MAXP], ours[MAXP];
	if (!g_person || max < 2) return 0;
	int n = snprintf(b, sizeof b, "%s.backup/root", g_deb);
	snprintf(mnt, sizeof mnt, "%s/root/mnt/backup", g_deb);
	snprintf(ours, sizeof ours, "%s/.rh-backup-mnt", g_deb);     /* the folder is ours, not one that the person made */
	if (access(b, F_OK)) {
		if (!unlink(ours)) rmdir(mnt);
		return 0;
	}
	if (!mkdir(mnt, 0755)) close(open(ours, O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
	snprintf(b + n, sizeof b - (size_t)n, ":/mnt/backup");
	argv[0] = "-b";
	argv[1] = b;
	return 2;
}

#ifdef RHVM_LIB
/* vsock port 7681 of the instance -> ttyd's socket in its tree, as the image's
 * ttyd_vsock_bridge.service does with socat. The Terminal app connects to
 * (cid, 7681); tawcroot (src/vsock.c) carries that as the abstract socket
 * "rhvs.<uid>.l.<cid>.<port>". One thread waits for ttyd, listens and accepts;
 * two threads copy each connection. */
static unsigned g_vm_gen;   /* one more at every instance start and end */

struct relay_conn { int fd[2], refs; };
struct relay_dir { struct relay_conn *c; int from; };

static void *relay_copy(void *arg)
{
	struct relay_dir d = *(struct relay_dir *)arg;
	free(arg);
	int in = d.c->fd[d.from], out = d.c->fd[!d.from];
	char buf[65536];
	for (;;) {
		ssize_t k = recv(in, buf, sizeof buf, 0);
		if (k < 0 && errno == EINTR) continue;
		if (k <= 0) break;
		ssize_t w = 0;
		while (w < k) {
			ssize_t r = send(out, buf + w, (size_t)(k - w), MSG_NOSIGNAL);
			if (r < 0 && errno == EINTR) continue;
			if (r <= 0) break;
			w += r;
		}
		if (w < k) break;
	}
	shutdown(out, SHUT_WR);
	shutdown(in, SHUT_RD);
	if (__atomic_sub_fetch(&d.c->refs, 1, __ATOMIC_ACQ_REL) == 0) {
		close(d.c->fd[0]);
		close(d.c->fd[1]);
		free(d.c);
	}
	return NULL;
}

static int thread_start(void *(*fn)(void *), void *arg, const char *name)
{
	pthread_t t;
	int rc = pthread_create(&t, NULL, fn, arg);
	if (rc) return rc;
	pthread_setname_np(t, name);
	pthread_detach(t);
	return 0;
}

/* Too little room for the tree: the person reads it in the Terminal's own window, in the place of the terminal's page. The app
 * takes this page for one, as it finds window.term and .terminal.xterm in it. The page asks on, shows the room there is, and
 * goes away when ttyd answers: by a form, as the app gives every other way out of a page to the browser. Its address
 * has the settings behind the "?" (font size, screen reader, ...) and those that the app has set in window.term.options meanwhile:
 * it gives the colours only once, to the first page that is ready, and ttyd takes them from the address too.
 * The two numbers are MB (10^6 bytes, as Android's settings count): needed, free. */
static const char NO_ROOM_PAGE[] =
	"<!doctype html><html><head><meta charset=utf-8><title>Terminal</title><style>body{margin:0;padding:15vh 10vw;font:18px/1.5 sans-serif;"
	"background:#fff;color:#1f1f1f}@media(prefers-color-scheme:dark){body{background:#111;color:#eee}}</style></head>"
	"<body class=\"terminal xterm\"><p id=t></p><script>window.term={focus:function(){},blur:function(){},options:{}};"
	"var l=navigator.language||'en',p=document.getElementById('t'),T={"
	"en:['There is not enough free space to set up Linux. Needed: # GB. Free now: # GB. Free up space on this device. The setup then goes on by itself, and nothing is downloaded again.','Linux is being set up.'],"
	"tw:['可用空間不足，無法設定 Linux。需要 # GB，目前可用 # GB。請在這台裝置上騰出空間，之後設定會自動繼續，不必重新下載。','正在設定 Linux。'],"
	"zh:['可用空间不足，无法设置 Linux。需要 # GB，目前可用 # GB。请在这台设备上腾出空间，之后设置会自动继续，无需重新下载。','正在设置 Linux。'],"
	"ja:['空き容量が足りないため、Linux を設定できません。必要な容量は # GB、現在の空き容量は # GB です。この端末の空き容量を増やすと、設定は自動的に続きます。ダウンロードし直す必要はありません。','Linux を設定しています。']};"
	"document.documentElement.lang=l;T=T[/^zh-(TW|HK|MO|Hant)/.test(l)?'tw':l.slice(0,2)]||T.en;"
	"function show(m){p.textContent=+m[1]<+m[0]?T[0].replace('#',(m[0]/1000).toFixed(1)).replace('#',(Math.floor(m[1]/10)/100).toFixed(2)):T[1]}"
	"function ask(){var k=setTimeout(function(){p.textContent=T[1]},1500);fetch('/').then(function(r){clearTimeout(k);var h=r.headers.get('X-Rh-Wait');"
	"if(h){show(h.split(' '));setTimeout(ask,3000)}else{var f=document.createElement('form'),q=new URLSearchParams(location.search),o=window.term.options,n;"
	"for(n in o)q.set(n,typeof o[n]=='object'?JSON.stringify(o[n]):o[n]);f.method='post';f.action='/?'+q;document.body.appendChild(f);f.submit()}},function(){clearTimeout(k);setTimeout(ask,3000)})}"
	"show([%u,%u]);setTimeout(ask,3000);</script></body></html>";

static void answer_no_room(int ls)
{
	struct pollfd p = { .fd = ls, .events = POLLIN };
	int a = poll(&p, 1, 200) > 0 ? accept4(ls, NULL, NULL, SOCK_CLOEXEC) : -1;
	struct timeval wait = { .tv_sec = 2 };
	double end = now() + 2;     /* for the whole request: a slow one must not hold up the terminal */
	char b[8192];
	size_t n = 0;
	ssize_t k;
	if (a < 0) return;
	setsockopt(a, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
	b[0] = 0;
	while (now() < end && peer_uid(a) == getuid() && n < sizeof b - 1 && !strstr(b, "\r\n\r\n") && (k = recv(a, b + n, sizeof b - 1 - n, 0)) > 0) b[n += (size_t)k] = 0;
	if (strstr(b, "\r\n\r\n")) {
		char page[sizeof NO_ROOM_PAGE + 32];
		unsigned need = TREE_ROOM / 1000000, have = (unsigned)(room() / 1000000);
		int len = snprintf(page, sizeof page, NO_ROOM_PAGE, need, have);
		int h = snprintf(b, sizeof b, "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: %d\r\nCache-Control: no-store\r\n"
				 "X-Rh-Wait: %u %u\r\nConnection: close\r\n\r\n%s", len, need, have, page);
		if (h < (int)sizeof b) (void)!send(a, b, (size_t)h, MSG_NOSIGNAL);
	}
	close(a);
}

struct relay_arg { unsigned cid, gen; char sock[MAXP]; };

static int relay_wait(const struct relay_arg *ra, int ls)
{
	struct stat st;
	/* spawn_vm removed an older instance's socket, so this one is ttyd's. */
	while (stat(ra->sock, &st) || !S_ISSOCK(st.st_mode)) {
		if (__atomic_load_n(&g_vm_gen, __ATOMIC_ACQUIRE) != ra->gen) return -1;
		if (ls >= 0 && __atomic_load_n(&g_no_room, __ATOMIC_ACQUIRE)) answer_no_room(ls);
		else {
			struct pollfd p = { .fd = ls, .events = POLLIN };
			if (ls >= 0 && poll(&p, 1, 0) > 0) __atomic_store_n(&g_asked, 1, __ATOMIC_RELEASE);
			usleep(10000);
		}
	}
	return 0;
}

/* ttyd's socket has its name a moment before ttyd listens on it, and the page's call waits for just that moment: it is
 * refused then. Hanging up on the page would leave the Terminal at "Initializing terminal..." for ever, because the page asks
 * only once. So ask ttyd again, for up to 5 s. */
static int ttyd_connect(int fd, const struct sockaddr_un *u, const struct relay_arg *ra)
{
	double t0 = now();
	int again = 0;
	while (connect(fd, (const struct sockaddr *)u, sizeof *u)) {
		if ((errno != ECONNREFUSED && errno != ENOENT) || now() - t0 > 5 || __atomic_load_n(&g_vm_gen, __ATOMIC_ACQUIRE) != ra->gen) return -1;
		again = 1;
		usleep(1000);
	}
	if (again) logf_("relay cid %u: ttyd listens %.3f s after it was first asked", ra->cid, now() - t0);
	return 0;
}

static void *relay_main(void *arg)
{
	struct relay_arg ra = *(struct relay_arg *)arg;
	free(arg);
	int person = g_person, dfd = -1;
	double t0 = now();
	if (!person && relay_wait(&ra, -1)) return NULL;
	struct sockaddr_un l = { .sun_family = AF_UNIX }, u = { .sun_family = AF_UNIX };
	int n = snprintf(l.sun_path + 1, sizeof l.sun_path - 1, "rhvs.%u.l.%u.7681", (unsigned)getuid(), ra.cid);
	int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (ls < 0 ||
	    bind(ls, (struct sockaddr *)&l, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + (size_t)n)) ||
	    listen(ls, 64)) {
		/* An older rh-vm-init started its socat: then that one serves the port. */
		logf_("relay cid %u port 7681: %s", ra.cid, strerror(errno));
		goto out;
	}
	/* A person's first start makes the tree before there is a ttyd, and the port is open meanwhile: the Terminal app
	 * tries it 600 times, 100 ms apart, and then gives up; a connection that waits in the queue here ends that count. */
	if (person && relay_wait(&ra, ls)) goto out;
	*strrchr(ra.sock, '/') = 0;
	dfd = open(ra.sock, O_PATH | O_DIRECTORY | O_CLOEXEC);
	snprintf(u.sun_path, sizeof u.sun_path, "/proc/self/fd/%d/ttyd.sock", dfd);
	if (dfd < 0) {
		logf_("relay cid %u: %s: %s", ra.cid, ra.sock, strerror(errno));
		goto out;
	}
	logf_("relay cid %u port 7681 -> ttyd, %.3f s after the start", ra.cid, now() - t0);
	while (__atomic_load_n(&g_vm_gen, __ATOMIC_ACQUIRE) == ra.gen) {
		struct pollfd p = { .fd = ls, .events = POLLIN };
		if (poll(&p, 1, 200) <= 0) continue;
		int a = accept4(ls, NULL, NULL, SOCK_CLOEXEC);
		if (a < 0) continue;
		if (peer_uid(a) != getuid()) { /* the name is abstract: any app can connect, and behind it is a shell */
			logf_("relay cid %u: peer uid %u refused", ra.cid, (unsigned)peer_uid(a));
			close(a);
			continue;
		}
		int b = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		struct relay_conn *c = malloc(sizeof *c);
		struct relay_dir *d0 = malloc(sizeof *d0), *d1 = malloc(sizeof *d1);
		if (b < 0 || !c || !d0 || !d1 || ttyd_connect(b, &u, &ra)) {
			logf_("relay cid %u: ttyd: %s", ra.cid, strerror(errno));
			goto drop;
		}
		*c = (struct relay_conn){ { a, b }, 2 };
		*d0 = (struct relay_dir){ c, 0 };
		*d1 = (struct relay_dir){ c, 1 };
		if (thread_start(relay_copy, d0, "RhVmRelay")) goto drop;
		if (thread_start(relay_copy, d1, "RhVmRelay")) {
			/* the first thread owns its half: end both directions through it */
			shutdown(a, SHUT_RDWR);
			shutdown(b, SHUT_RDWR);
			__atomic_sub_fetch(&c->refs, 1, __ATOMIC_ACQ_REL);
			free(d1);
		}
		continue;
drop:
		free(c);
		free(d0);
		free(d1);
		if (b >= 0) close(b);
		close(a);
	}
out:
	if (ls >= 0) close(ls);
	if (dfd >= 0) close(dfd);
	return NULL;
}

static void relay_start(unsigned cid)
{
	struct relay_arg *a = malloc(sizeof *a);
	if (!a) return;
	a->cid = cid;
	a->gen = __atomic_add_fetch(&g_vm_gen, 1, __ATOMIC_ACQ_REL);
	snprintf(a->sock, sizeof a->sock, "%s/root/run/ttyd/ttyd.sock", g_deb);
	int rc = thread_start(relay_main, a, "RhVmRelay");
	if (rc) {
		logf_("relay thread: %s", strerror(rc));
		free(a);
	}
}
#endif

/* The kernel command line the real VM boots with (vm_config params plus the
 * hostname virtmgr adds); used when the stand-in sends none. */
#define DEFAULT_CMDLINE "root=/dev/vda1 ds=nocloud arm64.nompam 8250.nr_uarts=4 console=ttyS0 hostname=debian"

/* A person's own installation: the tree of the user who asked. */

static void log_into(const char *folder)
{
	char p[MAXP];
	snprintf(p, sizeof p, "%s/launch.log", folder);
	int fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (fd < 0) return;
	if (g_log != stderr) dup3(fd, fileno(g_log), O_CLOEXEC);
	close(fd);
}

static void mark(const char *sw, const char *file)     /* a switch file beside the trees -> a file that rh-vm-init reads */
{
	char p[MAXP], q[MAXP];
	snprintf(p, sizeof p, "%s/%s", g_term, sw);
	snprintf(q, sizeof q, "%s/root/%s", g_deb, file);
	if (access(p, F_OK)) unlink(q);
	else close(open(q, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0644));     /* the tree is the person's: a link there is not followed, a pipe not waited for */
}

/* Which tree: "deb" is user 10's, the person's own; any other user has "deb-uN". */
static void tree_choose(void)
{
	static char deb[MAXP];
	snprintf(deb, sizeof deb, strcmp(g_user, "10") ? "%s/deb-u%s" : "%s/deb", g_term, g_user);
	g_deb = deb;
	log_into(g_term);
}

#define NO_ROOM 66                   /* librhimage.so's own word for it */

static int stand_in_gone(int c, int ms)
{
	struct pollfd p = { .fd = c, .events = POLLIN };
	char x[64];
	return poll(&p, 1, ms) > 0 && recv(c, x, sizeof x, MSG_DONTWAIT) <= 0;
}

/* Makes it when it is not there yet (librhimage.so make; at once when it is). 1: ready. 0: not, and the stand-in knows
 * why or is gone. A maker whose stand-in is gone runs on, and the next START waits for it. With too little room the
 * person is told (NO_ROOM_PAGE), and the making begins again when there is enough.
 * A maker with work to do waits for the end of its stdin: the Terminal's window and its web view come first. The disk is busy
 * while the tree is written, and Android closes the window when a process of the web view does not start in time. */
#define WINDOW_S 4.0       /* from the app's first word at the port; the web view's last process was asked for 3.5 s after it */
#define WINDOW_MAX_S 8.0   /* without such a word */
static int tree_make(int c)
{
	char exe[MAXP], from[MAXP], own[MAXP];
	snprintf(exe, sizeof exe, "%s", g_tw);
	char *slash = strrchr(exe, '/');
	if (!slash || !g_guest) return 0;
	snprintf(slash, sizeof exe - (size_t)(slash - exe), "/librhimage.so");
	int n = strcmp(g_user, "0") ? snprintf(from, sizeof from, "%s/data/user/%s", g_guest, g_user) : snprintf(from, sizeof from, "%s/data/data", g_guest);
	snprintf(from + n, sizeof from - (size_t)n, "/com.android.virtualization.terminal/files/linux");
	snprintf(own, sizeof own, "%s/..", g_term);     /* the app's copies of our own files */
	char *argv[] = { "rhimage", "make", from, (char *)g_deb, own, "wait", NULL };
	cpu_set_t want;
	int fast = fast_cpus(&want), out = fileno(g_log), status = 0;
	double t0 = now(), asked = 0;
again:;
	int go[2] = { -1, -1 };
	(void)!pipe2(go, O_CLOEXEC);     /* without one the maker reads an end at once */
	pid_t pid = fork(), w = 0;
	if (pid == 0) {
		child_setup();
		if (go[0] >= 0) dup2(go[0], 0);
		if (fast) sched_setaffinity(0, sizeof want, &want);
		dup2(out, 1);
		dup2(out, 2);
		child_close_fds();
		execv(exe, argv);
		_exit(127);
	}
	if (go[0] >= 0) close(go[0]);
	while (pid > 0 && !(w = waitpid(pid, &status, WNOHANG))) {
		int gone = stand_in_gone(c, 10);
		if (!asked && __atomic_load_n(&g_asked, __ATOMIC_ACQUIRE)) asked = now();
		if (go[1] >= 0 && (gone || (asked && now() - asked > WINDOW_S) || now() - t0 > WINDOW_MAX_S)) close(go[1]), go[1] = -1;
		if (gone) {
			logf_("stand-in gone after %.3f s, the tree of user %s is being made", now() - t0, g_user);
			return 0;
		}
	}
	if (go[1] >= 0) close(go[1]);
	int code = w == pid && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	char neu[MAXP + 8];
	snprintf(neu, sizeof neu, "%s.new", g_deb);
	if (code == NO_ROOM && !access(neu, F_OK) && !stand_in_gone(c, 1000)) {     /* the disk filled up while it wrote: the next one deletes that first, so the page counts it as free */
		logf_("no room any more while the tree of user %s was written", g_user);
		goto again;
	}
	if (code == NO_ROOM) {
		logf_("the tree of user %s waits for room", g_user);
		__atomic_store_n(&g_no_room, 1, __ATOMIC_RELEASE);
		int gone;
		do gone = stand_in_gone(c, 5000);
		while (!gone && room() < TREE_ROOM);
		__atomic_store_n(&g_no_room, 0, __ATOMIC_RELEASE);
		if (!gone) goto again;
		logf_("stand-in gone after %.3f s, no tree for user %s", now() - t0, g_user);
		return 0;
	}
	if (code) {
		logf_("no tree for user %s: rhimage ends with %d after %.3f s", g_user, code, now() - t0);
		say(c, "ERR no tree for user %s: rhimage ends with %d\n", g_user, code);
		return 0;
	}
	if (now() - t0 > 1) logf_("the tree of user %s is made, %.3f s", g_user, now() - t0);
	log_into(g_deb);
	mark("term-page", "etc/rh-term-page");
	mark("term-imefix", "etc/rh-term-imefix");
	mark("term-keep", "etc/rh-term-keep");
	return 1;
}

static void serve(int c)
{
	char req[2048];
	ssize_t n = recv(c, req, sizeof req - 1, 0);
	if (n <= 0) return;
	req[n] = 0;
	unsigned cid = 0;
	char name[64] = "";
	int off = 0;
	if (sscanf(req, "START %u %63s %n", &cid, name, &off) < 1 || cid < 3) {
		say(c, "ERR bad request\n");
		return;
	}
	/* "START cid name [user=N] [kernel params...]": the instance's /proc/cmdline. */
	const char *params = off > 0 ? req + off : "";
	unsigned user = 10;
	off = 0;
	if (sscanf(params, "user=%u %n", &user, &off) == 1) params += off;
	snprintf(g_user, sizeof g_user, "%u", user);
	char *nl = strchr(req, '\n');
	if (nl) *nl = 0;
	if (g_person) {
		tree_choose();
#ifdef RHVM_LIB
		char old[MAXP];
		snprintf(old, sizeof old, "%s/root/run/ttyd/ttyd.sock", g_deb);
		unlink(old);   /* an earlier instance's: relay_wait waits for this one's */
		__atomic_store_n(&g_asked, 0, __ATOMIC_RELEASE);
		relay_start(cid);
#endif
		if (!tree_make(c)) goto end;
	}
	char cp[MAXP];
	snprintf(cp, sizeof cp, "%s/cmdline", g_deb);
	FILE *cf = fopen(cp, "w");
	if (cf) {
		/* wayland_bridge: as the VM's command line carries it when the app's
		 * bridge is wired in; whether it is, is decided again in spawn_vm. */
		char *dummy[2];
		int bridge = wayland_bridge_bind(dummy, 2) == 2;
		fprintf(cf, "%s%s%s\n", *params ? params : DEFAULT_CMDLINE, g_gui ? " rh_gui" : "",
			bridge && !strstr(params, "wayland_bridge") ? " wayland_bridge" : "");
		fclose(cf);
	}
	int pfd[2];
	if (pipe2(pfd, O_CLOEXEC)) {
		say(c, "ERR pipe: %s\n", strerror(errno));
		goto end;
	}
	double t0 = now();
#ifdef RHVM_LIB
	char tsock[MAXP];
	snprintf(tsock, sizeof tsock, "%s/root/run/ttyd/ttyd.sock", g_deb);
	if (!g_person) unlink(tsock);   /* an earlier instance's: relay_main waits for this one's */
#endif
	pid_t vm = spawn_vm(cid, pfd[1]);
	close(pfd[1]);
	if (vm < 0) {
		say(c, "ERR spawn: %s\n", strerror(errno));
		close(pfd[0]);
		goto end;
	}
	logf_("START cid %u name %s: instance pid %d%s", cid, name, (int)vm, g_gui ? " (terminal/gui on)" : "");
	if (g_gui) spawn_audio();
#ifdef RHVM_LIB
	if (!g_person) relay_start(cid);
#endif
	say(c, "OK pid=%d cid=%u\n", (int)vm, cid);

	struct pollfd p[2] = { { .fd = pfd[0], .events = POLLIN }, { .fd = c, .events = POLLIN } };
	char buf[4096], line[4096 + 4];
	int status = -1, out_open = 1;
	for (;;) {
		int r = poll(p, 2, 200); /* also catches an exit while the pipe stays open */
		if (r < 0 && errno != EINTR) break;
		if (out_open && (p[0].revents & (POLLIN | POLLHUP))) {
			ssize_t k = read(pfd[0], buf, sizeof buf);
			if (k <= 0) {
				out_open = 0;
				p[0].fd = -1;
			} else {
				fwrite(buf, 1, (size_t)k, g_log);
				fflush(g_log);
				/* Console copy for the stand-in, one "C " record per chunk. */
				char *s = buf, *end = buf + k;
				while (s < end) {
					char *nl = memchr(s, '\n', (size_t)(end - s));
					size_t len = nl ? (size_t)(nl - s + 1) : (size_t)(end - s);
					int m = snprintf(line, sizeof line, "C %.*s%s", (int)len, s, nl ? "" : "\n");
					(void)!send(c, line, (size_t)m, MSG_NOSIGNAL);
					s += len;
				}
			}
		}
		if (p[1].revents & (POLLIN | POLLHUP | POLLERR)) {
			char x[64];
			if (recv(c, x, sizeof x, MSG_DONTWAIT) <= 0) {
				logf_("stand-in gone after %.3f s: stopping the instance", now() - t0);
				stop_all();
				break;
			}
		}
		pid_t w = waitpid(vm, &status, WNOHANG);
		if (w == vm) {
			int code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
			logf_("instance exited with %d after %.3f s", code, now() - t0);
			stop_all(); /* leftover sessions (ttyd shells) */
			say(c, "EXIT %d\n", code);
			break;
		}
	}
	close(pfd[0]);
end:;
#ifdef RHVM_LIB
	__atomic_add_fetch(&g_vm_gen, 1, __ATOMIC_ACQ_REL);   /* ends this instance's relay */
#endif
}

/* writes into the file that is open for reading */
static int write_at(int fd, const char *b, size_t n, off_t at)
{
	char p[64];
	snprintf(p, sizeof p, "/proc/self/fd/%d", fd);
	int w = open(p, O_WRONLY | O_CLOEXEC);
	int ok = w >= 0 && pwrite(w, b, n, at) == (ssize_t)n;
	if (w >= 0) close(w);
	return ok;
}

/* A person's own installation: Google's vm_config.json asks for a network card of the VM ("network": true), and virtmgr
 * waits for ever for the service that makes one, which this guest does not start. The instance uses the device's own
 * network, so the word becomes false, as stage-terminal-image.sh writes it, in place and with the same length. In
 * Google's archive 80 MB of other files come behind this one, and only then the app can start: 0.1 s is soon enough. */
static void config_no_network(const char *groot)
{
	static struct { ino_t ino; long ns; off_t size; } seen[64];
	static const char yes[] = "\"network\": true", no[] = "\"network\":false";
	char p[MAXP], b[8192];
	snprintf(p, sizeof p, "%s/data/user", groot);
	DIR *d = opendir(p);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char *end, *at;
		unsigned long u = strtoul(e->d_name, &end, 10);
		if (*end || end == e->d_name) continue;
		snprintf(p, sizeof p, u ? "%s/data/user/%lu/%s" : "%s/data/data%.0lu/%s", groot, u,
			 "com.android.virtualization.terminal/files/linux/vm_config.json");
		/* for reading: closing it wakes nobody who waits for a written file; O_NONBLOCK: a pipe of that name holds nobody up */
		int fd = open(p, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
		struct stat st;
		if (fd < 0) continue;
		if (!fstat(fd, &st) && S_ISREG(st.st_mode) && (seen[u % 64].ino != st.st_ino || seen[u % 64].ns != st.st_mtim.tv_nsec || seen[u % 64].size != st.st_size)) {
			ssize_t n = pread(fd, b, sizeof b - 1, 0);
			b[n > 0 ? n : 0] = 0;
			if ((at = strstr(b, yes)) && write_at(fd, no, sizeof no - 1, at - b))
				logf_("user %lu: vm_config.json without the VM's network card", u);
			else if ((at = strrchr(b, '}')) && !at[1 + strspn(at + 1, " \r\n\t")] && !strstr(b, no) && !strstr(b, "\"network\": false"))
				logf_("user %lu: vm_config.json has no network line that is known here, left as it is", u);
			if (strchr(b, '}') && !fstat(fd, &st)) seen[u % 64].ino = st.st_ino, seen[u % 64].ns = st.st_mtim.tv_nsec, seen[u % 64].size = st.st_size;
		}
		close(fd);
	}
	if (d) closedir(d);
}

/* With a guest root (3rd argument): the sockets of virtmgr's vhost-user devices.
 * virtmgr spawns `crosvm device fs|snd --socket-path=P`
 * and waits up to 5 s for P. The stand-in (rhcrosvm.c) listens there itself, 10
 * to 30 ms after the folder is made, and ends when its machine goes.
 * Without g_helpers this look makes both names itself, as soon as it sees the
 * folder. When it comes after the stand-ins it takes the names away from them:
 * they get no frontend, stay for their own 60 s, and virtmgr waits for them
 * before the machine counts as closed (27 Dec: 14 and 41 s).
 * With g_helpers a name that is there is never touched; only where one is
 * missing HELPERS_MS after the folder was seen is it made here.
 * Connections to a name made here stay queued (never read), as a frontend that
 * only needs the socket to exist and to connect. Bound through /proc/self/fd:
 * the host paths exceed sun_path.
 * Returns 1 while a machine's names are still awaited. */
#ifndef HELPERS_MS
#define HELPERS_MS 1000
#endif
static int device_sockets(const char *vs)
{
	static const char *const names[] = { "android", "vhost_user_snd" };
	static struct { unsigned cid; int done; long long since; } last[64], *m;     /* the last 64 machines; the folder of an older one is long gone */
	static unsigned nlast;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	long long now = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
	int awaited = 0;
	DIR *d = opendir(vs);
	struct dirent *e;
	while (d && (e = readdir(d))) {
		char *end;
		unsigned long cid = strtoul(e->d_name, &end, 10);
		if (*end || !cid) continue;
		m = NULL;
		for (unsigned i = 0; i < sizeof last / sizeof *last; i++) if (last[i].cid == cid) m = &last[i];
		if (!m) m = &last[nlast++ % (sizeof last / sizeof *last)], m->cid = (unsigned)cid, m->done = 0, m->since = now;
		if (m->done) continue;
		char dir[MAXP];
		snprintf(dir, sizeof dir, "%s/%lu", vs, cid);
		int dfd = open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC);
		if (dfd < 0) continue;
		int here[2];
		struct stat st;
		for (unsigned i = 0; i < 2; i++) here[i] = g_helpers && !fstatat(dfd, names[i], &st, AT_SYMLINK_NOFOLLOW) && S_ISSOCK(st.st_mode);
		m->done = !g_helpers || (here[0] && here[1]) || now - m->since >= HELPERS_MS;
		if (here[0] && here[1]) logf_("device sockets %lu: both names are there, %lld ms after the folder was seen", cid, now - m->since);
		for (unsigned i = 0; m->done && i < 2; i++) {
			if (here[i]) continue;
			int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			struct sockaddr_un a = { .sun_family = AF_UNIX };
			snprintf(a.sun_path, sizeof a.sun_path, "/proc/self/fd/%d/%s", dfd, names[i]);
			if (!g_helpers) unlinkat(dfd, names[i], 0);
			if (bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 16)) {
				logf_("device socket %lu/%s: %s", cid, names[i], strerror(errno));
				close(fd);
			} else {
				fchmodat(dfd, names[i], 0777, 0);
				logf_("device socket %lu/%s listening (for virtmgr's vhost-user wait)", cid, names[i]);
			}
		}
		close(dfd);
		awaited |= !m->done;
	}
	if (d) closedir(d);
	return awaited;
}

/* Watches every folder in which the next step of the two looks above appears: a machine's folder; a user, the
 * Terminal's folder of that user, files, linux, and vm_config.json when it is written and closed. From the top down: what
 * is made after a folder's watch wakes us, what was there before is found on the way. A folder that is watched already
 * keeps its watch, one that is gone lost it, so this runs again after every change. 0, or errno and the folder in p. */
static int watch_folders(int in, const char *groot, char *p, size_t max)
{
	static const char *const below[] = { "", "/com.android.virtualization.terminal", "/files", "/linux" };
	const uint32_t what = IN_CREATE | IN_MOVED_TO | IN_ONLYDIR;
	snprintf(p, max, "%s/data/misc/virtualizationservice", groot);
	if (inotify_add_watch(in, p, what) < 0) return errno;
	snprintf(p, max, "%s/data/user", groot);
	if (inotify_add_watch(in, p, what) < 0) return errno;
	DIR *d = opendir(p);
	if (!d) return errno;
	struct dirent *e;
	int bad = 0;
	while (!bad && (e = readdir(d))) {
		char *end;
		unsigned long u = strtoul(e->d_name, &end, 10);
		if (*end || end == e->d_name) continue;
		size_t n = (size_t)(u ? snprintf(p, max, "%s/data/user/%lu", groot, u) : snprintf(p, max, "%s/data/data", groot));
		for (unsigned i = 0; !bad && i < sizeof below / sizeof *below && n < max; i++) {
			n += (size_t)snprintf(p + n, max - n, "%s", below[i]);
			if (inotify_add_watch(in, p, what | (i == 3 ? IN_CLOSE_WRITE : 0)) < 0) {
				if (errno == ENOENT || errno == ENOTDIR) break;     /* not yet: the folder above it is watched */
				bad = errno;
			}
		}
	}
	closedir(d);
	return bad;
}

/* The two looks, every 50 and every 100 ms. With g_watch: once after every change in the folders that count, and nothing in
 * between, but while a machine's helpers are awaited. While a watch cannot be set (a folder is missing, the system gives no
 * more watches) it looks as without the switch, says so once, and tries again every second. */
static void device_watcher(const char *groot)
{
	char vs[MAXP], p[MAXP], ev[4096] __attribute__((aligned(8)));
	snprintf(vs, sizeof vs, "%s/data/misc/virtualizationservice", groot);
	int in = g_watch ? inotify_init1(IN_CLOEXEC) : -1, told = -1;     /* told: 0 = "on", else the error */
	if (g_watch && in < 0) logf_("watch: %s, looking every 50 ms instead", strerror(errno));
	for (unsigned turn = 0;; turn++) {
		int bad = -1;
		if (in >= 0 && (told <= 0 || turn % 20 == 0) && (bad = watch_folders(in, groot, p, sizeof p)) != told) {
			if (bad) logf_("watch: %s: %s, looking every 50 ms instead", p, strerror(bad));
			else logf_("watch: on, no look until a folder changes");
			told = bad;
		}
		if (g_person && (!bad || !(turn & 1))) config_no_network(groot);
		if (device_sockets(vs) || bad) usleep(50000);
		else while (read(in, ev, sizeof ev) < 0 && errno == EINTR) {}
	}
}

/* The switches, the log and the listening socket; -1 when it cannot listen. */
static int launcher_open(const char *tw, const char *deb, const char *guest)
{
	prctl(PR_SET_CHILD_SUBREAPER, 1);
	g_tw = tw;
	g_deb = deb;
	g_guest = guest;
	char sw[MAXP], lp[MAXP];
	snprintf(sw, sizeof sw, "%s/../gui", g_deb);
	g_gui = access(sw, F_OK) == 0;
	snprintf(sw, sizeof sw, "%s/../gui-bridge", g_deb);
	g_bridge_sw = access(sw, F_OK) == 0;
	snprintf(g_term, sizeof g_term, "%s", g_deb);
	*strrchr(g_term, '/') = 0;
	snprintf(sw, sizeof sw, "%s/person", g_term);
	int sf = open(sw, O_RDONLY | O_CLOEXEC);
	char word[8] = "";
	g_person = sf >= 0;
	g_watch = g_person && read(sf, word, 5) == 5 && !strcmp(word, "watch");
	if (sf >= 0) close(sf);
	snprintf(sw, sizeof sw, "%s/term-helpers", g_term);
	g_helpers = access(sw, F_OK) == 0;
	snprintf(lp, sizeof lp, "%s/launch.log", g_deb);
	g_log = fopen(lp, "ae");
	if (!g_log && g_person) snprintf(lp, sizeof lp, "%s/launch.log", g_term), g_log = fopen(lp, "ae");
	if (!g_log) g_log = stderr;

	int l = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	size_t n = strlen(LAUNCHER_NAME);
	memcpy(a.sun_path + 1, LAUNCHER_NAME, n);
	if (bind(l, (struct sockaddr *)&a, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n)) ||
	    listen(l, 4)) {
		logf_("listen @%s: %s", LAUNCHER_NAME, strerror(errno));
		close(l);
		return -1;
	}
	logf_("listening @%s (tawcroot %s, debian %s)%s", LAUNCHER_NAME, g_tw, g_deb, g_helpers ? ", the machine's helpers keep their sockets" : "");
	return l;
}

static void launcher_loop(int l)
{
	for (;;) {
		int c = accept4(l, NULL, NULL, SOCK_CLOEXEC);
		if (c < 0) {
			if (errno == EINTR) continue;
			return;
		}
		if (peer_uid(c) != getuid()) { /* the name is abstract: any app can connect */
			close(c);
			continue;
		}
		serve(c);
		close(c);
	}
}

#ifdef RHVM_LIB
static void *watcher_thread(void *groot)
{
	device_watcher(groot);
	return NULL;
}

/* This thread never ends: the instance is tied to it (tawcroot asks for
 * SIGKILL when the thread that forked it exits). */
static void *launcher_thread(void *l)
{
	launcher_loop((int)(intptr_t)l);
	return NULL;
}

/* Called once by :sys_term (SlotService.SysTerm). 0 when it listens. */
__attribute__((visibility("default"))) int rhvmlaunch_start(const char *tw, const char *deb, const char *guest)
{
	static int started;
	if (__atomic_exchange_n(&started, 1, __ATOMIC_ACQ_REL)) return 0;
	const char *g = strdup(guest);
	int l = launcher_open(strdup(tw), strdup(deb), g);
	if (l < 0) return -1;
	logf_("threads of :sys_term, pid %d (ro.rh.term_proc=1)", (int)getpid());
	if (thread_start(watcher_thread, (void *)g, "RhVmDevices")) logf_("device watcher: no thread");
	return thread_start(launcher_thread, (void *)(intptr_t)l, "RhVmLaunch") ? -1 : 0;
}
#else
int main(int argc, char **argv)
{
	if (argc != 3 && argc != 4) {
		fprintf(stderr, "usage: rhvmlaunch TAWCROOT DEBDIR [GUESTROOT]\n");
		return 2;
	}
	signal(SIGPIPE, SIG_IGN);
	int l = launcher_open(argv[1], argv[2], argc == 4 ? argv[3] : NULL);
	if (l < 0) return 1;
	if (argc == 4 && fork() == 0) {
		close(l);
		device_watcher(argv[3]);
		_exit(0);
	}
	launcher_loop(l);
	return 1;
}
#endif
