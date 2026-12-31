// SPDX-License-Identifier: Apache-2.0
/*
 * rhcrosvm: rehost's stand-in for /apex/com.android.virt/bin/crosvm.
 *
 * The original virtmgr runs crosvm with the VM's --cid, disks, console fds and
 * a listening control socket, treats the VM as Running once the process
 * exists, and as stopped when it exits (0 = clean, 1 = failed to start). Rehost
 * has no hypervisor, so this stand-in asks the host-side launcher (outside the
 * Quartz tawcroot instance, abstract socket below) to start Debian as a native
 * tawcroot instance whose vsock CID is --cid. The Terminal's vsock channels
 * then meet in tawcroot's vsock emulation (Quartz is CID 2).
 *
 * Disks are not served: the Debian instance runs from the rootfs tree staged
 * in the rehost app (extracted from the same root_part). The control socket
 * answers every crosvm_control request "Ok", as Kernarium's gb-crosvm does.
 * `crosvm device fs|snd --socket-path=P` (crosvm_vu_fs / crosvm_vu_snd)
 * listens at P and exits when the frontend goes; with ro.rh.term_helpers=1 the
 * frontend goes at once.
 *
 * Derived from gb-crosvm of our own older project Kernarium.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
#include <time.h>
#include <unistd.h>

#define LAUNCHER_NAME "dev.iml1s.googlebook.rehost.vmlaunch"
#define RHDISPLAY_PATH "/apex/com.android.virt/bin/rhdisplay"   /* bound by the guest slot script */

static void logf_(const char *fmt, ...)
{
	char line[1024];
	int n = snprintf(line, sizeof line, "rhcrosvm[%d]: ", (int)getpid());
	va_list ap;
	va_start(ap, fmt);
	n += vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
	va_end(ap);
	if (n >= (int)sizeof line - 1) n = (int)sizeof line - 2;
	line[n++] = '\n';
	(void)!write(2, line, (size_t)n);
	/* virtmgr does not keep the stderr of its crosvm_vu_* children: also keep
	 * a guest-side log (/data/local/tmp is 0777 in rehost guests). */
	int lf = open("/data/local/tmp/rhcrosvm.log", O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC, 0666);
	if (lf >= 0) {
		(void)!write(lf, line, (size_t)n);
		close(lf);
	}
}

static int write_full(int fd, const void *buf, size_t n)
{
	const char *p = buf;
	while (n) {
		ssize_t w = write(fd, p, n);
		if (w < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		p += w;
		n -= (size_t)w;
	}
	return 0;
}

static void *control_loop(void *arg)
{
	int lfd = (int)(intptr_t)arg;
	for (;;) {
		int fd = accept4(lfd, NULL, NULL, SOCK_CLOEXEC);
		if (fd < 0) {
			if (errno == EINTR) continue;
			return NULL;
		}
		char req[4096];
		ssize_t n = recv(fd, req, sizeof req - 1, 0);
		if (n > 0) {
			req[n] = 0;
			logf_("control request: %.200s", req);
			static const char ok[] = "\"Ok\"";
			(void)!send(fd, ok, sizeof ok - 1, 0);
		}
		close(fd);
	}
}

/* ro.rh.term_helpers=1: the two device helpers are done when their machine has
 * called once. They serve nothing here, virtmgr only waits for their sockets
 * before it starts the machine and for their end when it has gone. Held, they
 * are two more programs of the app as long as the Terminal is open. */
static int helpers_end(void)
{
	const char *e = getenv("RHCROSVM_HELPERS");     /* tests */
	if (e) return *e == '1';
#ifdef __ANDROID__
	char v[PROP_VALUE_MAX] = "";
	__system_property_get("ro.rh.term_helpers", v);
	return v[0] == '1';
#else
	return 0;
#endif
}

static int device_mode(int argc, char **argv)
{
	const char *path = NULL;
	for (int i = 1; i < argc; i++)
		if (!strncmp(argv[i], "--socket-path=", 14)) path = argv[i] + 14;
		else if (!strcmp(argv[i], "--socket-path") && i + 1 < argc) path = argv[++i];
	logf_("device %s: socket %s (uid %d)", argc > 1 ? argv[1] : "?", path ? path : "(none)", (int)getuid());
	if (!path) return 1;
	int lfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	unlink(path);
	if (bind(lfd, (struct sockaddr *)&a, sizeof a) || listen(lfd, 4)) {
		logf_("device listen %s: %s", path, strerror(errno));
		return 1;
	}
	struct pollfd p = { .fd = lfd, .events = POLLIN };
	if (poll(&p, 1, 60000) <= 0) {
		logf_("device %s: no frontend in 60 s", path);
		return 0;
	}
	int fd = accept(lfd, NULL, NULL);
	char b[256];
	while (fd >= 0 && read(fd, b, sizeof b) > 0) {}
	if (!helpers_end()) unlink(path);     /* else the name stays for the launcher's look (rhvmlaunch.c, device_sockets); virtmgr clears the folder */
	return 0;
}

static int connect_launcher(void)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	size_t n = strlen(LAUNCHER_NAME);
	memcpy(a.sun_path + 1, LAUNCHER_NAME, n);
	socklen_t len = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
	for (int tries = 0; tries < 50; tries++) {
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		if (fd >= 0 && connect(fd, (struct sockaddr *)&a, len) == 0) return fd;
		int e = errno;
		if (fd >= 0) close(fd);
		errno = e;
		usleep(100000);
	}
	return -1;
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);
	for (int i = 1; i < argc; i++)
		if (!strcmp(argv[i], "device"))
			return device_mode(argc - i, argv + i);

	char cmdline[8192];
	size_t o = 0;
	for (int i = 0; i < argc && o < sizeof cmdline - 2; i++)
		o += (size_t)snprintf(cmdline + o, sizeof cmdline - o, "%s ", argv[i]);
	logf_("argv: %.900s", cmdline);

	unsigned cid = 0;
	const char *name = "", *serial_out = NULL;
	int control_fd = -1;
	for (int i = 1; i < argc; i++) {
		const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
		if (!strcmp(a, "--cid")) cid = (unsigned)atoi(v), i++;
		else if (!strcmp(a, "--name")) name = v, i++;
		else if (!strcmp(a, "--socket")) {
			const char *s = strrchr(v, '/');
			control_fd = atoi(s ? s + 1 : v);
			i++;
		} else if (!strcmp(a, "--vhost-user")) {
			/* virtmgr's `crosvm device fs|snd` children wait for a frontend
			 * and live as long as it stays connected. Connect and hold;
			 * with helpers_end() connect and hang up. */
			const char *s = strstr(v, "socket=");
			if (s) {
				char path[108];
				size_t n = strcspn(s + 7, ",");
				if (n >= sizeof path) n = sizeof path - 1;
				memcpy(path, s + 7, n);
				path[n] = 0;
				for (int tries = 0; tries < 50; tries++) {
					int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
					struct sockaddr_un u = { .sun_family = AF_UNIX };
					snprintf(u.sun_path, sizeof u.sun_path, "%s", path);
					int up = fd >= 0 && connect(fd, (struct sockaddr *)&u, sizeof u) == 0;
					if (up && !helpers_end()) break;
					if (fd >= 0) close(fd);
					if (up) break;
					usleep(20000);
				}
			}
			i++;
		} else if (!strncmp(a, "--serial=", 9) && strstr(a, "hardware=serial") &&
			   strstr(a, "num=1")) {
			const char *s = strstr(a, "path=");
			if (s) {
				static char p[64];
				size_t n = strcspn(s + 5, ",");
				if (n >= sizeof p) n = sizeof p - 1;
				memcpy(p, s + 5, n);
				p[n] = 0;
				serial_out = p;
			}
		}
	}
	if (!cid) {
		logf_("no --cid: not a VM this stand-in runs");
		return 1;
	}
	/* vm.supported=1 lets other AVF users ask for VMs too (early VMs,
	 * microdroid payloads). Only the Terminal's Debian has a native
	 * counterpart; anything else fails to start as it would without a
	 * hypervisor. RHCROSVM_ANY=1 lifts this for tests. */
	if (strcmp(name, "crosvm_debian") && !getenv("RHCROSVM_ANY")) {
		logf_("--name %s: only crosvm_debian (the Terminal's Debian) runs natively", name);
		return 1;
	}
	if (control_fd >= 0) {
		pthread_t t;
		pthread_create(&t, NULL, control_loop, (void *)(intptr_t)control_fd);
		pthread_detach(t);
	}

	/* The VM's display (terminal/gui): crosvm would serve the Terminal's
	 * display service itself; here a separate dynamic helper does (binder and
	 * ANativeWindow need the guest's libraries, this stand-in is static). It
	 * gets crosvm's own arguments (--android-display-service, --gpu,
	 * --input ...[path=/proc/self/fd/N]) and lives as long as we do. */
	for (int i = 1; i < argc; i++) {
		if (strncmp(argv[i], "--android-display-service=", 26)) continue;
		pid_t d = fork();
		if (d == 0) {
			prctl(PR_SET_PDEATHSIG, SIGTERM);
			argv[0] = "rhdisplay";
			execv(RHDISPLAY_PATH, argv);
			logf_("display helper %s: %s", RHDISPLAY_PATH, strerror(errno));
			_exit(127);
		}
		logf_("display helper pid %d", (int)d);
		break;
	}

	int host = connect_launcher();
	if (host < 0) {
		logf_("host launcher @%s: %s", LAUNCHER_NAME, strerror(errno));
		return 1;
	}
	/* The VM's kernel command line (every --params, in order) goes along: the
	 * launcher serves it as the instance's /proc/cmdline, which the image's
	 * login scripts read (activate_display, enable_display). */
	char params[1536] = "";
	size_t pl = 0;
	for (int i = 1; i + 1 < argc; i++)
		if (!strcmp(argv[i], "--params") && pl + strlen(argv[i + 1]) + 2 < sizeof params)
			pl += (size_t)snprintf(params + pl, sizeof params - pl, "%s%s", pl ? " " : "", argv[++i]);
	char req[2048];
	unsigned user = (unsigned)getuid() / 100000;     /* whose Terminal asks: Android numbers an app user*100000 + app */
	int rl = snprintf(req, sizeof req, "START %u %s user=%u %s\n", cid, name[0] ? name : "debian", user, params);
	if (rl >= (int)sizeof req) rl = (int)sizeof req - 1;
	write_full(host, req, (size_t)rl);
	logf_("launch request: START %u %s user=%u", cid, name, user);

	int serial = serial_out ? open(serial_out, O_WRONLY | O_CLOEXEC) : -1;
	/* Launcher lines: "OK ...", console "C <bytes>", "EXIT <status>", "ERR ...". */
	FILE *in = fdopen(host, "r");
	char *line = NULL;
	size_t cap = 0;
	int status = 1, started = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, in)) > 0) {
		if (!strncmp(line, "C ", 2)) {
			if (serial >= 0) write_full(serial, line + 2, (size_t)n - 2);
		} else if (!strncmp(line, "OK", 2)) {
			started = 1;
			logf_("debian started: %.200s", line);
		} else if (!strncmp(line, "EXIT ", 5)) {
			status = atoi(line + 5) == 0 ? 0 : 1;
			logf_("debian exited: %.100s", line);
			break;
		} else if (!strncmp(line, "ERR", 3)) {
			logf_("launcher error: %.300s", line);
			break;
		}
	}
	if (!started) status = 1;
	logf_("stand-in exits with %d", status);
	return status;
}
