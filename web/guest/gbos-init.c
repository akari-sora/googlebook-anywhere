// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 Aditya Salunkhe
// SPDX-FileCopyrightText: 2026 ImL1s
/*
 * gbos-init: PID 1 that boots an unmodified Googlebook OS (Quartz) system on unkernel's android kernel variant.
 * Derived from wasmdroid's kw-init.c: the first-stage steps after the root is up.
 *
 * It lives in our own small erofs (label kwroot, installed as /usr/local/sbin/kw-init), which the base initramfs mounts
 * and pivots into. The official image is never edited: its partitions are block devices, mounted read-only here:
 *
 *   gbos.disks=system:wdb,system_ext:wdc,product:wdd,vendor:wde[/vendor],odm:wde/odm,...   (kernel command line)
 *
 * NAME:DEV mounts /dev/DEV's root; NAME:DEV/DIR binds DIR of it (a vendor from another image). The new root is
 *   overlay( kw layer (guest tools) : /gbos/add of our erofs (rc files, scripts) : system, upper = tmpfs or /data disk )
 * then pivot_root into it, the first-stage mounts, and exec /system/bin/init selinux_setup.
 *
 *   gbos.enforce=status  (default) binds a file that reads "1" over /sys/fs/selinux/enforce, so a user build's init sees
 *                        "already enforcing" and never calls security_setenforce(1); the kernel stays permissive (its
 *                        status page, which libselinux's AVC reads, says so).  gbos.enforce=real: no bind.
 *   gbos.sh=1            stop before Android's init: run busybox sh on the console (debug)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/xattr.h>
#include <unistd.h>

#define OLD "/run/kw-lower"             /* the base initramfs's root */
#define ADD OLD "/kw/distro/gbos/add"   /* our files, on the erofs itself (no nested overlay) */
#define LAYER OLD "/kw/layer"
#define G "/run/gbos"
#define ROOT G "/root"
#define DATA "/data/distros/googlebook"
#define ROOT_LABEL "u:object_r:rootfs:s0"

static char cmdline[4096];

static void say(const char *fmt, ...)
{
	char buf[640];
	va_list ap;
	int n, fd;

	n = snprintf(buf, sizeof(buf), "gbos-init: ");
	va_start(ap, fmt);
	n += vsnprintf(buf + n, sizeof(buf) - n - 1, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof(buf) - 2)
		n = sizeof(buf) - 2;
	buf[n++] = '\n';
	fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		fd = 2;
	if (write(fd, buf, n) < 0)
		;
	if (fd != 2)
		close(fd);
}

static void fail(const char *step)
{
	say("%s: %s", step, strerror(errno));
	/* PID 1 must not exit silently: leave a shell if there is a console. */
	execl(OLD "/bin/busybox", "sh", "-i", (char *)NULL);
	exit(1);
}

static void must_mount(const char *src, const char *dst, const char *type, unsigned long flags, const char *data)
{
	char step[256];

	if (mount(src, dst, type, flags, data)) {
		snprintf(step, sizeof(step), "mount %s (%s) on %s", src, type ? type : "bind/move", dst);
		fail(step);
	}
}

static void must_mkdir(const char *p, mode_t m)
{
	char step[256];

	if (mkdir(p, m) && errno != EEXIST) {
		snprintf(step, sizeof(step), "mkdir %s", p);
		fail(step);
	}
}

static const char *arg(const char *key)
{
	static char v[1024];
	size_t k = strlen(key);
	char *p = cmdline;

	while ((p = strstr(p, key))) {
		if ((p == cmdline || p[-1] == ' ') && p[k] == '=') {
			size_t n = strcspn(p + k + 1, " \n");
			if (n >= sizeof(v))
				n = sizeof(v) - 1;
			memcpy(v, p + k + 1, n);
			v[n] = 0;
			return v;
		}
		p += k;
	}
	return NULL;
}

static int mounted(const char *p)
{
	struct stat x, y;
	char parent[256];

	snprintf(parent, sizeof(parent), "%s/..", p);
	return !stat(p, &x) && !stat(parent, &y) && x.st_dev != y.st_dev;
}

/* Mount /dev/DEV read-only at G/dev/DEV once; the mount point's path. */
static const char *disk(const char *dev)
{
	static char at[128];
	char src[64];
	const char *types[] = { "erofs", "ext4", NULL };
	int i;

	snprintf(at, sizeof(at), G "/dev/%s", dev);
	if (mkdir(at, 0755) && errno == EEXIST && mounted(at))
		return at;
	snprintf(src, sizeof(src), "/dev/%s", dev);
	for (i = 0; types[i]; i++)
		if (!mount(src, at, types[i], MS_RDONLY, NULL))
			return at;
	fail(src);
	return NULL;
}

struct part { char name[32], dev[16], dir[64]; };

static int parse_disks(const char *s, struct part *p, int max)
{
	int n = 0;

	while (s && *s && n < max) {
		char item[128];
		size_t l = strcspn(s, ",");
		char *c, *d;

		snprintf(item, sizeof(item), "%.*s", (int)l, s);
		s += l + (s[l] == ',');
		if (!(c = strchr(item, ':')))
			continue;
		*c++ = 0;
		if ((d = strchr(c, '/')))
			*d++ = 0;
		snprintf(p[n].name, sizeof(p[n].name), "%s", item);
		snprintf(p[n].dev, sizeof(p[n].dev), "%s", c);
		snprintf(p[n].dir, sizeof(p[n].dir), "%s", d ? d : "");
		n++;
	}
	return n;
}

static void put(const char *path, const char *text, mode_t m)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, m);

	if (fd < 0 || write(fd, text, strlen(text)) != (ssize_t)strlen(text))
		fail(path);
	close(fd);
}

/*
 * cgroups.json: this kernel has no blkio, cpu or cpuset controller, and Android 17's SetupCgroups stops at the first v1
 * controller that does not mount, before the v2 root. A copy in the upper layer marks every v1 controller optional.
 */
static void optional_cgroups(const char *path)
{
	static char in[16384], out[20480];
	char *p, *v1, *v2, *o = out;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	ssize_t n = fd < 0 ? -1 : read(fd, in, sizeof(in) - 1);

	if (n <= 0)
		fail(path);
	close(fd);
	in[n] = 0;
	v1 = strstr(in, "\"Cgroups\"");
	v2 = strstr(in, "\"Cgroups2\"");
	for (p = in; *p;) {
		if (v1 && p > v1 && (!v2 || v2 < v1 || p < v2) && !strncmp(p, "\"Controller\"", 12))
			o += sprintf(o, "\"Optional\": true, ");
		*o++ = *p++;
		while (*p && *p != '"')
			*o++ = *p++;
	}
	*o = 0;
	fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);   /* overlayfs copies it up, with its label and mode */
	if (fd < 0 || write(fd, out, o - out) != o - out)
		fail(path);
	close(fd);
}

int main(int argc, char **argv)
{
	struct part parts[16];
	struct stat st;
	char opts[1024], sys[128] = "", up[128], wk[128], a[256], b[256];
	const char *v;
	int n, i, fd, data = 0;

	if (argc > 1 && !strcmp(argv[1], "--check"))
		return 0;
	fd = open("/proc/cmdline", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		ssize_t r = read(fd, cmdline, sizeof(cmdline) - 1);
		if (r > 0)
			cmdline[r] = 0;
		close(fd);
	}
	umask(0);
	v = arg("gbos.disks");
	n = parse_disks(v ? v : "system:wdb,system_ext:wdc,product:wdd,vendor:wde", parts, 16);
	must_mkdir(G, 0755);
	must_mkdir(G "/dev", 0755);
	must_mkdir(ROOT, 0755);
	for (i = 0; i < n; i++)
		if (!strcmp(parts[i].name, "system"))
			snprintf(sys, sizeof(sys), "%s", disk(parts[i].dev));
	if (!sys[0]) {
		errno = ENODEV;
		fail("gbos.disks names no system");
	}

	/* The upper layer: the data disk when there is one, else memory. */
	if (!stat("/data/distros", &st) || mounted("/data")) {
		data = 1;
		must_mkdir("/data/distros", 0755);
		must_mkdir(DATA, 0755);
		snprintf(up, sizeof(up), DATA "/upper");
		snprintf(wk, sizeof(wk), DATA "/work");
	} else {
		must_mkdir(G "/rw", 0755);
		must_mount("tmpfs", G "/rw", "tmpfs", 0, "mode=0755,size=75%");
		snprintf(up, sizeof(up), G "/rw/upper");
		snprintf(wk, sizeof(wk), G "/rw/work");
	}
	must_mkdir(up, 0755);
	must_mkdir(wk, 0755);
	snprintf(opts, sizeof(opts), "lowerdir=" LAYER ":" ADD ":%s,upperdir=%s,workdir=%s,redirect_dir=off,index=off,xino=off,metacopy=off", sys, up, wk);
	must_mount("overlay", ROOT, "overlay", 0, opts);

	for (i = 0; i < n; i++) {
		if (!strcmp(parts[i].name, "system"))
			continue;
		snprintf(b, sizeof(b), ROOT "/%s", parts[i].name);
		if (!lstat(b, &st) && !S_ISDIR(st.st_mode) && unlink(b))
			fail(b);
		must_mkdir(b, 0755);
		snprintf(a, sizeof(a), "%s/%s", disk(parts[i].dev), parts[i].dir);
		must_mount(a, b, NULL, MS_BIND, NULL);
	}
	say("root: system on %s, %d partitions, upper %s", sys, n, up);

	optional_cgroups(ROOT "/system/etc/cgroups.json");
	/* gbos.setup=skip: no setup wizard, straight to the desktop (the wizard's own switch, as emulator images set it). */
	if ((v = arg("gbos.setup")) && !strcmp(v, "skip"))
		put(ROOT "/system/etc/init/zzz-setup.rc", "on early-init\n    setprop ro.setupwizard.mode DISABLED\n", 0644);

	/* gbos.hold=SERVICE: a debugging aid, the boot waits at SERVICE (init execs it and waits for its end). */
	if ((v = arg("gbos.hold"))) {
		snprintf(b, sizeof(b), "service %.64s /system/bin/sleep 1000000\n    user root\n    seclabel u:r:toolbox:s0\n    override\n    oneshot\n    disabled\n", v);
		put(ROOT "/system/etc/init/zzz-hold.rc", b, 0644);
	}

	/* Into the new root. */
	{
		const char *mv[] = { "dev", "proc", "sys", NULL };
		for (i = 0; mv[i]; i++) {
			snprintf(a, sizeof(a), "/%s", mv[i]);
			snprintf(b, sizeof(b), ROOT "/%s", mv[i]);
			must_mkdir(b, 0755);
			must_mount(a, b, NULL, MS_MOVE, NULL);
		}
	}
	must_mkdir(ROOT "/data", 0771);
	if (data) {
		must_mkdir(DATA "/data", 0771);
		if (chown(DATA "/data", 1000, 1000))
			fail("chown data");
		must_mount(DATA "/data", ROOT "/data", NULL, MS_BIND, NULL);
	} else {
		must_mount("tmpfs", ROOT "/data", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0771,uid=1000,gid=1000,size=75%");
	}
	/* init.rc remounts / read-only at post-fs, so what it writes afterwards needs mounts of its own. */
	if (!lstat(ROOT "/cache", &st) && !S_ISDIR(st.st_mode))
		unlink(ROOT "/cache");
	must_mkdir(ROOT "/cache", 0770);
	must_mount("tmpfs", ROOT "/cache", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0770,uid=1000,gid=2001,size=64m");
	must_mkdir(ROOT "/metadata", 0755);
	must_mount("tmpfs", ROOT "/metadata", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755,size=64m");
	/* /run (with the old roots and the disks' mounts under it) stays reachable at /run, as the kw layer's tools expect. */
	must_mkdir(ROOT "/run", 0755);
	must_mkdir(ROOT "/tmp", 0755);
	must_mount("tmpfs", ROOT "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
	must_mkdir(ROOT "/debug_ramdisk", 0755);
	must_mkdir(ROOT "/second_stage_resources", 0755);
	must_mkdir(ROOT "/mnt", 0755);
	must_mkdir(ROOT "/etc", 0755);
	if (chdir(ROOT))
		fail("chdir new root");
	must_mount("tmpfs", ROOT "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
	must_mkdir(ROOT "/run/old", 0755);
	if (syscall(SYS_pivot_root, ".", "run/old"))
		fail("pivot_root");
	if (chroot(".") || chdir("/"))
		fail("chroot");
	/* The kw layer's scripts find busybox at /run/kw-lower/bin. */
	if (symlink("/run/old/run/kw-lower", "/run/kw-lower"))
		say("link /run/kw-lower: %s", strerror(errno));

	/* From here on: wasmdroid's kw-init (LineageOS's first_stage_init.cpp). The kw layer's /etc hides /system/etc. */
	must_mount("/system/etc", "/etc", NULL, MS_BIND, NULL);
	must_mkdir("/dev/pts", 0755);
	must_mkdir("/dev/socket", 0755);
	must_mkdir("/dev/dm-user", 0755);
	if (!mounted("/dev/pts"))
		must_mount("devpts", "/dev/pts", "devpts", 0, NULL);
	if (!mounted("/sys/fs/selinux"))
		must_mount("selinuxfs", "/sys/fs/selinux", "selinuxfs", 0, NULL);
	must_mount("tmpfs", "/mnt", "tmpfs", MS_NOEXEC | MS_NOSUID | MS_NODEV, "mode=0755,uid=0,gid=1000");
	must_mkdir("/mnt/vendor", 0755);
	must_mkdir("/mnt/product", 0755);
	must_mount("tmpfs", "/debug_ramdisk", "tmpfs", MS_NOEXEC | MS_NOSUID | MS_NODEV, "mode=0755,uid=0,gid=0");
	must_mount("tmpfs", "/second_stage_resources", "tmpfs", MS_NOEXEC | MS_NOSUID | MS_NODEV, "mode=0755,uid=0,gid=0");
	if (setxattr("/", "security.selinux", ROOT_LABEL, sizeof(ROOT_LABEL), 0))
		say("label /: %s", strerror(errno));
	v = arg("gbos.enforce");
	if (!v || strcmp(v, "real")) {
		put("/run/enforce", "1", 0644);
		must_mount("/run/enforce", "/sys/fs/selinux/enforce", NULL, MS_BIND, NULL);
	}

	/* kw-init.c: Linux 7.3 resets the root of PID 1's first fs_struct to nullfs when PID 1 stops sharing it. */
	if (unshare(CLONE_FS))
		fail("unshare(CLONE_FS)");
	clearenv();
	setenv("PATH", "/product/bin:/apex/com.android.runtime/bin:/apex/com.android.art/bin:/system_ext/bin:/system/bin:/system/xbin:/odm/bin:/vendor/bin:/vendor/xbin", 1);
	if ((v = arg("gbos.sh")) && *v == '1') {
		say("gbos.sh=1: shell instead of Android's init");
		execl("/run/kw-lower/bin/busybox", "init", (char *)NULL);
	}
	say("exec /system/bin/init selinux_setup");
	execl("/system/bin/init", "/system/bin/init", "selinux_setup", (char *)NULL);
	fail("exec /system/bin/init selinux_setup");
	return 127;
}
