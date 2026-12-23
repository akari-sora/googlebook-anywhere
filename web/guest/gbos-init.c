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
 * NAME "other" is the image's system_b ("system_other"): the apps' own precompiled code (oat/ directories of system,
 * system_ext and product), which a device copies to /data on its first boot. Here its app and priv-app directories are laid
 * over those of the partitions, read-only, so ART finds each file beside its APK, and checks it as always. Only these six:
 * all else of system_ext and product is the partition itself, without an overlay in between.
 *
 *   gbos.prep=DEV        the SELinux policy compiled beforehand, see prepared_policy(); gbos.prepare=1 makes it, see secilc()
 *   gbos.setup=skip      no setup wizard: its end state is set through Android's services (provision.sh); wizard: by the wizard
 *   gbos.prop=NAME:VALUE,...         Android properties at early-init. The kernel cuts a command line that is too long.
 *   gbos.enforce=status  (default) binds a file that reads "1" over /sys/fs/selinux/enforce, so a user build's init sees
 *                        "already enforcing" and never calls security_setenforce(1); the kernel stays permissive (its
 *                        status page, which libselinux's AVC reads, says so).  gbos.enforce=real: no bind.
 *   gbos.exec=1          a root console for the host (the exec service of the tests); without it no such service is defined
 *   gbos.sh=1            stop before Android's init: run busybox sh on the console (debug)
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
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

/* The precompiled code in OTHER over the apps of PART, whose files are in FROM (see "other" above). */
static void code_over(const char *other, const char *from, const char *part)
{
	static const char *const apps[] = { "app", "priv-app", NULL };
	char a[384], b[384], opts[1024];
	struct stat st;
	int i;

	for (i = 0; apps[i]; i++) {
		snprintf(a, sizeof(a), "%s/%s/%s", other, part, apps[i]);
		snprintf(b, sizeof(b), "%s/%s", from, apps[i]);
		if (stat(a, &st) || stat(b, &st))
			continue;
		snprintf(opts, sizeof(opts), "lowerdir=%s:%s,redirect_dir=off,index=off,xino=off,metacopy=off", a, b);
		snprintf(b, sizeof(b), ROOT "/%s/%s", part, apps[i]);
		must_mount("overlay", b, "overlay", MS_RDONLY, opts);
	}
}

/*
 * overlayfs opens a file with the rights of the one who mounted it: root, in the SELinux domain `kernel`, to which Android's
 * policy denies ignoring a file's mode. A program that only another owner may read (logd, 0550) would not start: such files of
 * DIR are bound over the overlay from the system partition itself. So are the programs that Android's policy lets nobody start
 * but the domains it names: bound like this, the mounter needs no right to them.
 */
static void past_overlay(const char *sys, const char *dir)
{
	static const char *const own[] = { "bpfloader", "incident", "incident_helper", "linkerconfig", NULL };
	int i;
	char a[384], b[384];
	struct dirent *e;
	struct stat st;
	DIR *d;

	snprintf(a, sizeof(a), "%s%s", sys, dir);
	if (!(d = opendir(a)))
		return;
	while ((e = readdir(d))) {
		snprintf(a, sizeof(a), "%s%s/%s", sys, dir, e->d_name);
		snprintf(b, sizeof(b), ROOT "%s/%s", dir, e->d_name);
		for (i = 0; own[i] && strcmp(own[i], e->d_name); i++)
			;
		if (!lstat(a, &st) && S_ISREG(st.st_mode) && (own[i] || (st.st_uid && !(st.st_mode & 0004)))) {
			must_mount(a, b, NULL, MS_BIND, NULL);
			say("not through the overlay: %s/%s", dir, e->d_name);
		}
	}
	closedir(d);
}

/*
 * gbos.prep=DEV: the SELinux policy, compiled beforehand from this very image by its own secilc (page/prepare.ts), on a raw
 * disk: "GBOSPOL1", the length (u32), the three *_and_mapping.sha256 texts of that image (72 bytes each, from byte 16), and
 * from byte 4096 the policy. It is laid over the vendor's precompiled policy, which belongs to another system image; init
 * compares those hashes with the system's as on any device, and compiles when they differ.
 */
static const char *const pol[] = { "", ".plat_sepolicy_and_mapping.sha256", ".system_ext_sepolicy_and_mapping.sha256", ".product_sepolicy_and_mapping.sha256", NULL };

static void prepared_policy(const char *dev)
{
	static char buf[1 << 16];
	char src[64], dst[256];
	uint32_t len = 0;
	int in, out, i;

	snprintf(src, sizeof(src), "/dev/%s", dev);
	in = open(src, O_RDONLY | O_CLOEXEC);
	if (in < 0 || read(in, buf, 4096) != 4096 || memcmp(buf, "GBOSPOL1", 8) || (memcpy(&len, buf + 8, 4), !len) || len > 16u << 20) {
		say("prepared policy on %s: not used (%s)", dev, in < 0 ? strerror(errno) : "no policy there");
		if (in >= 0)
			close(in);
		return;
	}
	must_mkdir(G "/prep", 0755);
	for (i = 1; pol[i]; i++) {
		char text[73];

		memcpy(text, buf + 16 + 72 * (i - 1), 72);
		text[72] = 0;
		snprintf(dst, sizeof(dst), G "/prep/policy%s", pol[i]);
		put(dst, text, 0644);
	}
	out = open(G "/prep/policy", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	while (out >= 0 && len) {
		ssize_t n = read(in, buf, len < sizeof(buf) ? len : sizeof(buf));

		if (n <= 0 || write(out, buf, n) != n)
			break;
		len -= n;
	}
	close(in);
	if (out < 0 || close(out) || len) {
		say("prepared policy on %s: not used (short)", dev);
		return;
	}
	for (i = 0; pol[i]; i++) {
		snprintf(src, sizeof(src), G "/prep/policy%s", pol[i]);
		snprintf(dst, sizeof(dst), ROOT "/odm/etc/selinux/precompiled_sepolicy%s", pol[i]);
		if (mount(src, dst, NULL, MS_BIND, NULL)) {
			say("prepared policy on %s: %s", dst, strerror(errno));
			while (i-- > 0) {	/* all four files or none */
				snprintf(dst, sizeof(dst), ROOT "/odm/etc/selinux/precompiled_sepolicy%s", pol[i]);
				umount(dst);
			}
			return;
		}
	}
	say("prepared policy from %s", dev);
}

/*
 * gbos.prepare=1: this program stands in for /system/bin/secilc. init calls it with its own arguments; the real one runs,
 * its output is kept as /run/prep/policy, and then, instead of going on to Android, this becomes the exec service, through
 * which the page fetches the file (page/prepare.ts). $GBOS_SECILC: the real one.
 */
static int secilc(int argc, char **argv)
{
	static char buf[1 << 16];
	const char *real = getenv("GBOS_SECILC"), *from = NULL;
	int st = -1, i, in, out;
	ssize_t n = -1;
	pid_t p = fork();

	if (!p) {
		execv(real ? real : "", argv);
		_exit(127);
	}
	if (p > 0)
		waitpid(p, &st, 0);
	for (i = 1; i + 1 < argc; i++)
		if (!strcmp(argv[i], "-o"))
			from = argv[i + 1];
	mkdir("/run/prep", 0755);
	in = from && !st ? open(from, O_RDONLY | O_CLOEXEC) : -1;
	out = in < 0 ? -1 : open("/run/prep/part", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	while (out >= 0 && (n = read(in, buf, sizeof(buf))) > 0)
		if (write(out, buf, n) != n)
			break;
	if (out < 0 || n || close(out) || rename("/run/prep/part", "/run/prep/policy"))
		say("prepare: no policy (secilc status %d)", st);
	execl("/usr/bin/kwbox", "kwbox", "tty", "serve", (char *)NULL);
	return 1;
}

int main(int argc, char **argv)
{
	struct part parts[16];
	struct stat st;
	char opts[1024], sys[128] = "", other[160] = "", up[128], wk[128], a[256], b[256];
	const char *v;
	int n, i, fd, data = 0;

	if (argc > 1 && !strcmp(argv[1], "--check"))
		return 0;
	if (strstr(argv[0], "secilc"))
		return secilc(argc, argv);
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
	for (i = 0; i < n; i++)
		if (!strcmp(parts[i].name, "other"))
			snprintf(other, sizeof(other), "%s", disk(parts[i].dev));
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
		if (!strcmp(parts[i].name, "system") || !strcmp(parts[i].name, "other"))
			continue;
		snprintf(b, sizeof(b), ROOT "/%s", parts[i].name);
		if (!lstat(b, &st) && !S_ISDIR(st.st_mode) && unlink(b))
			fail(b);
		must_mkdir(b, 0755);
		snprintf(a, sizeof(a), "%s/%s", disk(parts[i].dev), parts[i].dir);
		must_mount(a, b, NULL, MS_BIND, NULL);
		if (other[0])
			code_over(other, a, parts[i].name);
	}
	if (other[0]) {
		snprintf(a, sizeof(a), "%s/system", sys);
		code_over(other, a, "system");
	}
	say("root: system on %s, %d partitions, upper %s, precompiled code %s", sys, n, up, other[0] ? other : "of the system partitions only");

	optional_cgroups(ROOT "/system/etc/cgroups.json");
	past_overlay(sys, "/system/bin");
	past_overlay(sys, "/system/bin/bootstrap");
	/* Our own SELinux rules take the place of the vendor's empty odm_sepolicy.cil: init and secilc read them with the rest. */
	must_mount(ROOT "/usr/lib/gbos/gbos.cil", ROOT "/odm/etc/selinux/odm_sepolicy.cil", NULL, MS_BIND, NULL);
	must_mount(ROOT "/usr/lib/gbos/service_contexts", ROOT "/odm/etc/selinux/odm_service_contexts", NULL, MS_BIND, NULL);
	if ((v = arg("gbos.prep")))
		prepared_policy(v);
	/*
	 * gbos.setup=skip: no setup wizard, straight to the desktop: the wizard's own switch, as emulator images set it. The
	 * wizard would still start, mark the device as set up, switch its HOME activity off and leave; provision.sh does these
	 * steps through Android's own services before the first HOME (gbos.setup=wizard: leave them to the wizard).
	 */
	if ((v = arg("gbos.setup")) && (!strcmp(v, "skip") || !strcmp(v, "wizard"))) {
		snprintf(opts, sizeof(opts), "on early-init\n    setprop ro.setupwizard.mode DISABLED\n%s", strcmp(v, "skip") ? "" :
			"service gbos_provision /system/bin/sh /usr/lib/gbos/provision.sh\n    seclabel u:r:gbos:s0\n    user root\n    group root\n    oneshot\n    disabled\n"
			"on property:init.svc.zygote=running\n    start gbos_provision\n");
		put(ROOT "/system/etc/init/zzz-setup.rc", opts, 0644);
	}

	/* gbos.prop=NAME:VALUE,NAME:VALUE: Android properties set at early-init, to compare one setting without a new boot image. */
	if ((v = arg("gbos.prop"))) {
		size_t k = (size_t)snprintf(opts, sizeof(opts), "on early-init\n");
		const char *p = v;

		while (*p && k < sizeof(opts)) {
			size_t nm = strcspn(p, ":,"), val = p[nm] == ':' ? strcspn(p + nm + 1, ",") : 0;

			if (val)
				k += (size_t)snprintf(opts + k, sizeof(opts) - k, "    setprop %.*s %.*s\n", (int)nm, p, (int)val, p + nm + 1);
			p += nm + (p[nm] == ':') + val;
			p += *p == ',';
		}
		if (k >= sizeof(opts)) {
			errno = E2BIG;
			fail("gbos.prop");
		}
		put(ROOT "/system/etc/init/zzz-prop.rc", opts, 0644);
		say("gbos.prop: %s", v);
	}

	/* gbos.exec=1: the host's exec service (unkernel's kwbox, from the base initramfs), a root console for the tests. Without it there is none. */
	if ((v = arg("gbos.exec")) && *v == '1')
		put(ROOT "/system/etc/init/zzz-exec.rc", "service kwtty /usr/bin/kwbox tty serve\n    seclabel u:r:gbos_console:s0\n    user root\n    group root\n    disabled\n"
			"on early-init\n    start kwtty\n", 0644);

	/* gbos.hold=SERVICE: a debugging aid, the boot waits at SERVICE (init execs it and waits for its end). */
	if ((v = arg("gbos.hold"))) {
		snprintf(b, sizeof(b), "service %.64s /system/bin/sleep 1000000\n    user root\n    seclabel u:r:toolbox:s0\n    override\n    oneshot\n    disabled\n", v);
		put(ROOT "/system/etc/init/zzz-hold.rc", b, 0644);
	}

	/* Into the new root. */
	{
		const char *mv[] = { "dev", "proc", "sys", NULL };
		/*
		 * /dev as Android's first stage makes it: a tmpfs with a few nodes, on which its SELinux rules are written; ueventd
		 * adds the others, labelled. (The kernel's own devtmpfs has them all, without labels.) gbos.prepare=1 stops before ueventd.
		 */
		static const struct { const char *name; mode_t mode; int minor; } node[] = { { "kmsg", 0600, 11 }, { "random", 0666, 8 }, { "urandom", 0666, 9 }, { "null", 0666, 3 }, { NULL, 0, 0 } };
		int own_dev = !((v = arg("gbos.prepare")) && *v == '1') && !((v = arg("gbos.sh")) && *v == '1');

		if (own_dev) {
			must_mkdir(ROOT "/dev", 0755);
			must_mount("tmpfs", ROOT "/dev", "tmpfs", MS_NOSUID, "mode=0755");
			for (i = 0; node[i].name; i++) {
				snprintf(b, sizeof(b), ROOT "/dev/%s", node[i].name);
				if (mknod(b, S_IFCHR | node[i].mode, makedev(1, node[i].minor)))
					fail(b);
			}
			if (mknod(ROOT "/dev/ptmx", S_IFCHR | 0666, makedev(5, 2)))
				fail("ptmx");
		}
		for (i = own_dev; mv[i]; i++) {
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
	/* gbos.prepare=1: up to init's SELinux policy and no further, see secilc(). */
	if ((v = arg("gbos.prepare")) && *v == '1') {
		snprintf(a, sizeof(a), "/run/old%s/system/bin/secilc", sys);
		setenv("GBOS_SECILC", a, 1);
		must_mount("/proc/self/exe", "/system/bin/secilc", NULL, MS_BIND, NULL);
		say("prepare: %s", a);
	}
	if ((v = arg("gbos.sh")) && *v == '1') {
		say("gbos.sh=1: shell instead of Android's init");
		execl("/run/kw-lower/bin/busybox", "init", (char *)NULL);
	}
	say("exec /system/bin/init selinux_setup");
	execl("/system/bin/init", "/system/bin/init", "selinux_setup", (char *)NULL);
	fail("exec /system/bin/init selinux_setup");
	return 127;
}
