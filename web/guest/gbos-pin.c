// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
/*
 * gbos-pin NAME=CPU[,NAME=CPU...] SECONDS: while Android boots, the main threads of the named processes (as in
 * /proc/PID/cmdline) each keep a virtual CPU to themselves, and everything else keeps off those CPUs. The emulated CPUs do
 * not share translated code: a thread that moves starts cold again, and one thread after another decides how long the boot
 * takes. After SECONDS (or at SIGTERM) every thread may run anywhere again.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct pin { char name[64]; int cpu; } pins[8];
static int npins;
static cpu_set_t rest, all;
static unsigned char done[1 << 22];	/* by tid: 1 placed */
static volatile sig_atomic_t stop;

static void end(int s) { (void)s; stop = 1; }

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static const char *cmdline(int pid)
{
	static char b[128];
	char p[64];
	int fd;
	ssize_t n;

	snprintf(p, sizeof(p), "/proc/%d/cmdline", pid);
	fd = open(p, O_RDONLY | O_CLOEXEC);
	n = fd < 0 ? 0 : read(fd, b, sizeof(b) - 1);
	if (fd >= 0)
		close(fd);
	b[n > 0 ? n : 0] = 0;
	return b;
}

/* Every thread of `pid`: the main one on `cpu` (>= 0), the others on `set`. */
static void place(int pid, int cpu, const cpu_set_t *set, int again)
{
	char p[64];
	struct dirent *e;
	DIR *d;

	snprintf(p, sizeof(p), "/proc/%d/task", pid);
	if (!(d = opendir(p)))
		return;
	while ((e = readdir(d))) {
		int t = atoi(e->d_name);
		cpu_set_t one;

		if (t <= 0 || t >= (int)sizeof(done) || (done[t] && !again))
			continue;
		done[t] = 1;
		CPU_ZERO(&one);
		if (cpu >= 0)
			CPU_SET(cpu, &one);
		sched_setaffinity(t, sizeof(one), t == pid && cpu >= 0 ? &one : set);
	}
	closedir(d);
}

int main(int argc, char **argv)
{
	static unsigned char named[1 << 22];	/* by pid: 1 + the pin, or 255 none */
	double t0 = now(), limit = argc > 2 ? atof(argv[2]) : 60;
	int i, ncpu = sysconf(_SC_NPROCESSORS_ONLN), self = getpid();
	char *s = argc > 1 ? argv[1] : "";

	CPU_ZERO(&all);
	for (i = 0; i < ncpu; i++)
		CPU_SET(i, &all);
	rest = all;
	for (s = strtok(s, ","); s && npins < 8; s = strtok(NULL, ",")) {
		char *c = strrchr(s, '=');

		if (!c || atoi(c + 1) >= ncpu)
			continue;
		*c = 0;
		snprintf(pins[npins].name, sizeof(pins[0].name), "%s", s);
		CPU_CLR(pins[npins].cpu = atoi(c + 1), &rest);
		npins++;
	}
	if (!npins || !CPU_COUNT(&rest))
		return 0;
	signal(SIGTERM, end);
	while (!stop && now() - t0 < limit) {
		DIR *d = opendir("/proc");
		struct dirent *e;

		while (d && (e = readdir(d))) {
			int pid = atoi(e->d_name), fresh;

			if (pid <= 0 || pid >= (int)sizeof(named))
				continue;
			fresh = !named[pid];
			/* a child of the zygote gets its name a little after the fork */
			if (fresh || (named[pid] >= 200 && named[pid] < 255)) {
				const char *c = cmdline(pid);

				for (i = 0; i < npins && strcmp(c, pins[i].name); i++)
					;
				if (i < npins)
					named[pid] = 1 + i;
				else
					named[pid] = !*c || !strncmp(c, "zygote", 6) || strstr(c, "app_process") || !strncmp(c, "<pre", 4) ? (fresh ? 200 : named[pid] + 1) : 255;
				if (i < npins)
					done[pid] = 0;
			}
			if (fresh || (named[pid] < 200) || pid == 1)
				place(pid, named[pid] < 200 ? pins[named[pid] - 1].cpu : -1, &rest, 0);
		}
		if (d)
			closedir(d);
		usleep(30000);
	}
	for (i = 1; i < (int)sizeof(named); i++)
		if (named[i] && i != self)
			place(i, -1, &all, 1);
	return 0;
}
