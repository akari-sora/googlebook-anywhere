/* Android's shared storage behind a bind (owners.h, tawcroot_owners_shared): an app's uid reaches its own folder and
 * nothing of another app's, by either name of the storage; system uids and the media providers reach everything. */

#include <cleat/test.h>

#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef O_TMPFILE
# define O_TMPFILE (020000000 | O_DIRECTORY)
#endif
#ifndef RENAME_EXCHANGE
# define RENAME_EXCHANGE 2
#endif

#include "hosted.h"
#include "linkstore_fixture.h"
#include "../integration/rootfs_helpers.h"

#include "dispatch.h"
#include "errno_neg.h"
#include "identity.h"
#include "namespace.h"
#include "owners.h"
#include "path.h"
#include "sysnr.h"

#define APP_A 1010201u  /* user 10 */
#define APP_B 1010202u

static void as(uint32_t uid, uint32_t extra_group)
{
	tawc_identity id = { .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid,
			     .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
			     .ngroups = 1, .groups = { extra_group ? extra_group : uid } };
	tawcroot_identity_load(&id);
}

/* An app with access to all files; the storage provider can also enter other apps' folders. */
static void as_all_files(uint32_t uid, int other_apps)
{
	tawc_identity id = { .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid,
			     .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
			     .ngroups = other_apps ? 3 : 1, .groups = { 1077, 1078, 1079 } };
	tawcroot_identity_load(&id);
}

/* Opens and closes: 0 or the error. */
#define try_open(path, flags) try_open_impl(test_ctx, (path), (flags))
static long try_open_impl(TestCtx *test_ctx, const char *path, int flags)
{
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, path, flags, 0600, 0, 0);
	if (fd < 0) return fd;
	close((int)fd);
	return 0;
}
/* As in the guest: the files lie inside its own tree, and both names lead to them. Fills `src`, their place on the host. */
#define storage_binds(v, src, n) storage_binds_impl(test_ctx, (v), (src), (n))
static void storage_binds_impl(TestCtx *test_ctx, th_view *v, char *src, size_t n)
{
	snprintf(src, n, "%s/data/media", v->root);
	test_true(rh_mkdir_p(src, 0770));
	test_int_eq(tawcroot_path_add_bind(src, "/storage/emulated", 0), 0);
	test_int_eq(tawcroot_path_add_bind(src, "/data/media", 0), 0);
	test_int_eq(tawcroot_owners_setup(), 0);
}
#define try_mkdir(path) th_sys(TAWC_SYS_mkdirat, AT_FDCWD, (path), 0770, 0, 0, 0)

/* One line for each wrong answer: a run without the check it is for has to show it. */
#define want(what, got, wanted) do {                                            \
	long got_ = (got), wanted_ = (wanted);                                  \
	if (got_ != wanted_) fprintf(stderr, "%s: %ld, wanted %ld\n", what, got_, wanted_); \
	test_int_eq(got_, wanted_);                                             \
} while (0)

test(shared_storage_by_owner)
{
	th_view v;
	th_setup(&v, "shared");
	store_setup(&v);
	char src[4300], p[4400], name[200];
	storage_binds(&v, src, sizeof src);

	/* Android's vold makes the folders and gives each to its app. */
	tawcroot_identity_reset();
	const char *dirs[] = { "10", "10/Download", "10/Android", "10/Android/data", "10/Android/data/a", "10/Android/data/b", "11" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		snprintf(name, sizeof name, "/data/media/%s", dirs[i]);
		test_int_eq(try_mkdir(name), 0);
	}
	test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, "/data/media/10/Android/data/a", APP_A, 1078, 0, 0), 0);
	test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, "/data/media/10/Android/data/b", APP_B, 1078, 0, 0), 0);
	test_int_eq(try_open("/storage/emulated/10/Download/f", O_WRONLY | O_CREAT), 0);
	test_int_eq(try_open("/storage/emulated/10/Android/data/b/f", O_WRONLY | O_CREAT), 0);
	test_int_eq(try_open("/storage/emulated/11/f", O_WRONLY | O_CREAT), 0);

	/* The system, and a provider of the same user in media_rw. */
	for (int i = 0; i < 2; i++) {
		if (i) as(1010214, 1023); else as(1000, 0);
		test_int_eq(try_open("/storage/emulated/10/Download/f", O_RDWR), 0);
		test_int_eq(try_open("/data/media/10/Android/data/b/f", O_RDONLY), 0);
	}

	as(APP_A, 0);
	for (int i = 0; i < 2; i++) {
		const char *root = i ? "/data/media" : "/storage/emulated";
		const struct { const char *path; int flags; long want; } t[] = {
			{ "", O_RDONLY, 0 }, { "/10", O_RDONLY, 0 }, { "/10/Android", O_RDONLY, 0 },
			{ "/10/Android/data", O_RDONLY, TAWC_EACCES },   /* a list of the installed apps */
			{ "/10/Android/data/a", O_RDONLY, 0 },
			{ "/10/Android/data/a/f", O_RDWR | O_CREAT, 0 },
			{ "/10/Android/data/a/../b/f", O_RDONLY, TAWC_EACCES },
			{ "/10/Android/data/b", O_RDONLY, TAWC_EACCES },
			{ "/10/Android/data/b/f", O_RDONLY, TAWC_EACCES },
			{ "/10/Android/data/b/new", O_WRONLY | O_CREAT, TAWC_EACCES },
			{ "/10/Android/data/none/f", O_RDONLY, TAWC_EACCES },
			{ "/10/Android/other/a/f", O_RDONLY, TAWC_EACCES },
			{ "/10/Androidx/data/a/f", O_RDONLY, TAWC_EACCES },
			{ "/10/Download", O_RDONLY, TAWC_EACCES },   /* there is no empty folder yet: shared_storage_lists_nothing */
			{ "/10/Download/f", O_RDONLY, TAWC_EACCES },
			{ "/10/Download/new", O_WRONLY | O_CREAT, TAWC_EACCES },
			{ "/10/new", O_WRONLY | O_CREAT, TAWC_EACCES },
			{ "/11", O_RDONLY, TAWC_EACCES }, { "/11/f", O_RDONLY, TAWC_EACCES },
		};
		for (size_t k = 0; k < sizeof t / sizeof *t; k++) {
			snprintf(name, sizeof name, "%s%s", root, t[k].path);
			long got = try_open(name, t[k].flags);
			if (got != t[k].want) fprintf(stderr, "%s: %ld, wanted %ld\n", name, got, t[k].want);
			test_int_eq(got, t[k].want);
		}
	}

	for (int other = 0; other < 2; other++) {
		as_all_files(1010081, other);
		long inside = other ? 0 : TAWC_EACCES;
		const struct { const char *path; int flags; long want; } t[] = {
			{ "", O_RDONLY, 0 }, { "/10", O_RDONLY, 0 }, { "/10/Download", O_RDONLY, 0 },
			{ "/10/Download/f", O_RDWR, 0 }, { "/10/Download/saved", O_WRONLY | O_CREAT, 0 }, { "/10/new", O_WRONLY | O_CREAT, 0 },
			{ "/10/Android/new", O_WRONLY | O_CREAT, 0 },
			{ "/10/Android/data", O_RDONLY, inside }, { "/10/Android/data/b/f", O_RDONLY, inside },
			{ "/10/Android/data/b/new", O_WRONLY | O_CREAT, inside },
			{ "/11", O_RDONLY, TAWC_EACCES }, { "/11/f", O_RDONLY, TAWC_EACCES },
			{ "/10/../11/f", O_RDONLY, TAWC_EACCES },
		};
		for (size_t k = 0; k < sizeof t / sizeof *t; k++) {
			snprintf(name, sizeof name, "/storage/emulated%s", t[k].path);
			long got = try_open(name, t[k].flags);
			if (got != t[k].want) fprintf(stderr, "all files (%d), %s: %ld, wanted %ld\n", other, name, got, t[k].want);
			test_int_eq(got, t[k].want);
		}
		test_int_eq(th_sys(TAWC_SYS_chroot, "/storage/emulated/10", 0, 0, 0, 0, 0), TAWC_EPERM);
		test_int_eq(th_sys(TAWC_SYS_renameat, AT_FDCWD, "/storage/emulated/10/Android", AT_FDCWD,
				   "/storage/emulated/10/other", 0, 0), TAWC_EACCES);
	}
	as(APP_A, 0);

	/* Every other call that takes a name goes through the same place. */
	struct stat st;
	test_int_eq(try_mkdir("/storage/emulated/10/Android/data/c"), TAWC_EACCES);
	test_int_eq(try_mkdir("/storage/emulated/10/Android/data/a/sub"), 0);
	test_int_eq(th_sys(TAWC_SYS_fstatat, AT_FDCWD, "/storage/emulated/10/Download/f", &st, 0, 0, 0), TAWC_EACCES);
	test_int_eq(th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/storage/emulated/10/Download/f", 0, 0, 0, 0), TAWC_EACCES);
	test_int_eq(th_sys(TAWC_SYS_renameat, AT_FDCWD, "/storage/emulated/10/Android/data/b/f", AT_FDCWD,
			   "/storage/emulated/10/Android/data/a/mine", 0, 0), TAWC_EACCES);
	test_int_eq(th_sys(TAWC_SYS_renameat, AT_FDCWD, "/storage/emulated/10/Android/data/a/f", AT_FDCWD,
			   "/storage/emulated/10/Download/out", 0, 0), TAWC_EACCES);

	/* A folder it has open does not lead out of its own one. */
	long dir = th_sys(TAWC_SYS_openat, AT_FDCWD, "/storage/emulated/10/Android", O_RDONLY | O_DIRECTORY, 0, 0, 0);
	test_true(dir >= 0);
	test_int_eq(th_sys(TAWC_SYS_openat, dir, "data/b/f", O_RDONLY, 0, 0, 0), TAWC_EACCES);
	test_int_eq(th_sys(TAWC_SYS_openat, dir, "../Download/f", O_RDONLY, 0, 0, 0), TAWC_EACCES);
	close((int)dir);

	/* The calls that would take an app out of the rule answer as Android's kernel does. */
	test_int_eq(th_sys(TAWC_SYS_chroot, "/storage/emulated/10", 0, 0, 0, 0, 0), TAWC_EPERM);
	test_int_eq(th_sys(TAWC_SYS_mount, "/storage/emulated/10", "/tmp", 0, MS_BIND, 0, 0), TAWC_EPERM);
	test_int_eq(th_sys(__NR_unshare, CLONE_NEWUSER, 0, 0, 0, 0, 0), TAWC_EPERM);
	long made = th_sys(__NR_clone, CLONE_NEWUSER | SIGCHLD, 0, 0, 0, 0, 0);
	if (made == 0) _exit(0);
	test_int_eq(made, TAWC_EPERM);
	if (made > 0) waitpid((pid_t)made, NULL, 0);
	uint32_t session = tawcroot_namespace.session;
	tawcroot_namespace.session |= TAWC_NS_INIT_SESSION;   /* else nobody may */
	test_int_eq(th_sys(TAWC_SYS_umount2, "/storage/emulated", 0, 0, 0, 0, 0), TAWC_EPERM);
	tawcroot_namespace.session = session;

	/* /proc's links to a folder or file, its own and another process's: the kernel would follow them past the rule. */
	test_int_eq(tawcroot_path_add_bind("/proc", "/proc", 0), 0);
	test_int_eq(chdir(src), 0);
	snprintf(p, sizeof p, "%s/10/Download/f", src);
	int ready[2];
	test_int_eq(pipe(ready), 0);
	pid_t child = fork();
	if (child == 0) {
		char num[16];
		int n = snprintf(num, sizeof num, "%d", open(p, O_RDWR));
		(void)!write(ready[1], num, (size_t)n + 1);
		for (;;) pause();
	}
	char num[16] = { 0 };
	test_true(read(ready[0], num, sizeof num - 1) > 0 && num[0] != '-');
	close(ready[0]);
	close(ready[1]);
	char via[4][4600];
	snprintf(via[0], sizeof via[0], "/proc/self/cwd/10/Download/f");
	snprintf(via[1], sizeof via[1], "/proc/%d/cwd/10/Download/f", child);
	snprintf(via[2], sizeof via[2], "/proc/%d/root%s", child, p);
	snprintf(via[3], sizeof via[3], "/proc/%d/fd/%s", child, num);
	for (int i = 0; i < 4; i++) {
		as(1010214, 1023);
		long open_to_provider = try_open(via[i], O_RDONLY);
		as(APP_A, 0);
		long got = try_open(via[i], O_RDONLY);
		if (open_to_provider || got != TAWC_EACCES)
			fprintf(stderr, "%s: provider %ld, app %ld\n", via[i], open_to_provider, got);
		test_int_eq(open_to_provider, 0);   /* else the refusal below would mean nothing */
		test_int_eq(got, TAWC_EACCES);
	}
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	test_int_eq(try_open("/proc/self/cwd/10/Android/data/a/f", O_RDWR), 0);

	/* A file handed over for reading can be opened again for reading, not for writing. */
	for (int write = 0; write < 2; write++) {
		as(1010214, 1023);
		long given = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/media/10/Download/f", write ? O_RDWR : O_RDONLY, 0, 0, 0);
		test_true(given >= 0);
		as(APP_A, 0);
		snprintf(name, sizeof name, "/proc/self/fd/%ld", given);
		test_int_eq(try_open(name, O_RDONLY), 0);
		test_int_eq(try_open(name, O_RDWR), write ? 0 : TAWC_EACCES);
		close((int)given);
	}

	/* Nor does it change the file in another way: with mode 0 nobody but the guest's root could open it again. */
	for (int own = 0; own < 2; own++) {
		as(1010214, 1023);
		long given = th_sys(TAWC_SYS_openat, AT_FDCWD, own ? "/data/media/10/Android/data/a/f" : "/data/media/10/Download/f",
				    O_RDONLY, 0, 0, 0);
		test_true(given >= 0);
		as(APP_A, 0);
		long wanted = own ? 0 : TAWC_EPERM;
		want(own ? "mode of its own file" : "mode of a lent file", th_sys(TAWC_SYS_fchmod, given, own ? 0600 : 0, 0, 0, 0, 0), wanted);
		want(own ? "the same, newer call" : "mode of a lent file, newer call",
		     th_sys(TAWC_SYS_fchmodat2, given, "", own ? 0600 : 0, AT_EMPTY_PATH, 0, 0), wanted);
		want(own ? "times of its own file" : "times of a lent file", th_sys(TAWC_SYS_utimensat, given, 0, 0, 0, 0, 0), wanted);
		want(own ? "the same, empty name" : "times of a lent file, empty name",
		     th_sys(TAWC_SYS_utimensat, given, "", 0, AT_EMPTY_PATH, 0, 0), wanted);
		if (!own) want("an attribute of a lent file", th_sys(TAWC_SYS_fsetxattr, given, "user.x", "1", 1, 0, 0), TAWC_EPERM);
		if (!own) want("an attribute taken from a lent file", th_sys(TAWC_SYS_fremovexattr, given, "user.x", 0, 0, 0, 0), TAWC_EPERM);
		close((int)given);
	}
	/* The newer calls that would take a host path past all this. */
	const int newer[] = { 428 /* open_tree */, 463, 464, 465, 466, 467 /* open_tree_attr */, 468, 469, 472 /* fchroot */ };
	int trap[512];
	size_t traps = tawcroot_dispatch_trap_list(trap, sizeof trap / sizeof *trap);
	test_true(traps > 0 && traps <= sizeof trap / sizeof *trap);
	for (size_t i = 0; i < sizeof newer / sizeof *newer; i++) {
		snprintf(name, sizeof name, "system call %d", newer[i]);
		want(name, th_sys(newer[i], AT_FDCWD, src, 0, 0, 0, 0), TAWC_ENOSYS);
		/* A kernel without the call gives the same answer: it must be ours. */
		int caught = 0;
		for (size_t k = 0; k < traps; k++) caught |= trap[k] == newer[i];
		snprintf(name, sizeof name, "system call %d is caught", newer[i]);
		want(name, caught, 1);
	}

	/* An open file keeps its name for the media provider: the one under /storage, not the store's. */
	as(1010214, 1023);
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/media/10/Download/f", O_RDONLY, 0, 0, 0);
	test_true(fd >= 0);
	test_true(tawcroot_fd_to_guest_abs((int)fd, p, sizeof p) > 0);
	test_str_eq(p, "/storage/emulated/10/Download/f");
	close((int)fd);

	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(&v);
}

static long owner(TestCtx *test_ctx, const char *path)
{
	struct stat st;
	long e = th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, AT_SYMLINK_NOFOLLOW, 0, 0);
	return e ? e : (long)st.st_uid;
}

/* The rule is about paths, and a link gives a file a second one. So shared storage has none, for nobody: an app's link in its
 * own folder would send the media provider, for whom every place is open, to a file of the app's choice. */
test(shared_storage_has_no_links)
{
	th_view v;
	th_setup(&v, "shared-links");
	store_setup(&v);
	char src[4300], p[4400], q[4400];
	storage_binds(&v, src, sizeof src);
	tawcroot_identity_reset();
	const char *dirs[] = { "10", "10/Download", "10/Android", "10/Android/data", "10/Android/data/a" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
		snprintf(p, sizeof p, "/data/media/%s", dirs[i]);
		test_int_eq(try_mkdir(p), 0);
	}
#define A "/storage/emulated/10/Android/data/a"
	test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, A, APP_A, 1078, 0, 0), 0);
	test_int_eq(try_open("/storage/emulated/10/Download/f", O_WRONLY | O_CREAT), 0);
	test_int_eq(try_open("/run/secret", O_WRONLY | O_CREAT), 0);
	as(APP_A, 0);
	test_int_eq(try_open(A "/f", O_WRONLY | O_CREAT), 0);
	test_int_eq(try_open("/run/mine", O_WRONLY | O_CREAT), 0);

	/* Links that are there all the same, made behind the back of the path layer: to a file, to a folder, out of the storage. */
	const struct { const char *name, *to; } made[] = {
		{ "file", "/storage/emulated/10/Download/f" }, { "dir", "/storage/emulated/10/Download" }, { "out", "/run/secret" },
	};
	for (int i = 0; i < 3; i++) {
		snprintf(p, sizeof p, "%s/10/Android/data/a/%s", src, made[i].name);
		test_int_eq(symlink(made[i].to, p), 0);
	}
	for (int who = 0; who < 4; who++) {
		const char *name[] = { "the system", "the media provider", "an app with all files", "the app itself" };
		if (who == 0) as(1000, 0);
		else if (who == 1) as(1010214, 1023);
		else if (who == 2) as_all_files(1010081, 1);
		else as(APP_A, 0);
		const char *path[] = { A "/file", A "/dir/f", A "/out", "/data/media/10/Android/data/a/dir/new" };
		for (int k = 0; k < 4; k++) {
			snprintf(q, sizeof q, "%s opens %s", name[who], path[k]);
			want(q, try_open(path[k], k == 3 ? O_WRONLY | O_CREAT : O_RDONLY), TAWC_ELOOP);
		}
	}
	/* Android gives an app's folder to the app: never the place a link there leads to. */
	tawcroot_identity_reset();
	want("a new owner through a link", th_sys(TAWC_SYS_fchownat, AT_FDCWD, A "/dir", APP_A, 1078, 0, 0), TAWC_ELOOP);
	want("the owner of what it leads to", owner(test_ctx, "/storage/emulated/10/Download"), 0);

	for (int who = 0; who < 2; who++) {
		if (who) as(APP_A, 0);
		want("a new link", th_sys(TAWC_SYS_symlinkat, "/run/secret", AT_FDCWD, A "/new", 0, 0, 0), TAWC_EPERM);
		want("a new pipe", th_sys(TAWC_SYS_mknodat, AT_FDCWD, A "/pipe", S_IFIFO | 0600, 0, 0, 0), TAWC_EPERM);
		snprintf(p, sizeof p, A "/plain%d", who);
		want("a new plain file", th_sys(TAWC_SYS_mknodat, AT_FDCWD, p, S_IFREG | 0600, 0, 0, 0), 0);
	}
	/* The app: from its private folder into its shared one, and back. */
	want("a link in the private folder", th_sys(TAWC_SYS_symlinkat, "/run/secret", AT_FDCWD, "/run/l", 0, 0, 0), 0);
	want("the link moved in", th_sys(TAWC_SYS_renameat, AT_FDCWD, "/run/l", AT_FDCWD, A "/l", 0, 0), TAWC_EXDEV);
	want("the link swapped in", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/run/l", AT_FDCWD, A "/f", RENAME_EXCHANGE, 0), TAWC_EXDEV);
	want("a file moved in", th_sys(TAWC_SYS_renameat, AT_FDCWD, "/run/mine", AT_FDCWD, A "/mine", 0, 0), TAWC_EXDEV);
	want("a file moved out", th_sys(TAWC_SYS_renameat, AT_FDCWD, A "/f", AT_FDCWD, "/run/f", 0, 0), TAWC_EXDEV);
	want("a file moved inside", th_sys(TAWC_SYS_renameat, AT_FDCWD, A "/f", AT_FDCWD,
					   "/data/media/10/Android/data/a/g", 0, 0), 0);
	/* What is there can go. */
	want("an old link removed", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, A "/file", 0, 0, 0, 0), 0);
	want("the file it led to", try_open("/run/secret", O_RDONLY), 0);

	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(&v);
}

/* How many names a folder shows, or the error. */
#define names_in(path) names_in_impl(test_ctx, (path))
static long names_in_impl(TestCtx *test_ctx, const char *path)
{
	char buf[2048];
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, path, O_RDONLY | O_DIRECTORY, 0, 0, 0), got, n = 0;
	if (fd < 0) return fd;
	while ((got = syscall(__NR_getdents64, (int)fd, buf, sizeof buf)) > 0)
		for (long at = 0; at < got; at += *(unsigned short *)(buf + at + 16)) {
			const char *name = buf + at + 19;
			n += strcmp(name, ".") && strcmp(name, "..");
		}
	close((int)fd);
	return got < 0 ? -1000 : n;
}

/* User 0 has a volume as well; its apps are the numbers below 100000. The same wall stands between it and a desktop user, both ways,
 * also for an app with access to all files and for one that may enter other apps' folders. */
test(shared_storage_of_user_zero)
{
	th_view v;
	th_setup(&v, "shared-zero");
	store_setup(&v);
	char src[4300], name[200];
	storage_binds(&v, src, sizeof src);
	tawcroot_identity_reset();
	const char *users[] = { "0", "10" };
	const uint32_t apps[] = { 10081, 1010081 };
	for (int u = 0; u < 2; u++) {
		const char *dirs[] = { "", "/Download", "/Android", "/Android/data", "/Android/data/a" };
		for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) {
			snprintf(name, sizeof name, "/data/media/%s%s", users[u], dirs[i]);
			test_int_eq(try_mkdir(name), 0);
		}
		test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, name, apps[u], 1078, 0, 0), 0);
		const char *files[] = { "/f", "/Download/f", "/Android/data/a/f" };
		for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
			snprintf(name, sizeof name, "/data/media/%s%s", users[u], files[i]);
			test_int_eq(try_open(name, O_WRONLY | O_CREAT), 0);
		}
	}
	int asked = 0;
	for (int u = 0; u < 2; u++) for (int kind = 0; kind < 3; kind++) for (int n = 0; n < 2; n++) {
		if (kind) as_all_files(apps[u], kind == 2); else as(apps[u], 0);
		const char *root = n ? "/data/media" : "/storage/emulated";
		const struct { const char *path; int flags; int all_files; } t[] = {
			{ "", O_RDONLY, 0 }, { "/Android/data/a", O_RDONLY, 0 }, { "/Android/data/a/f", O_RDONLY, 0 }, { "/Android/data/a/f", O_RDWR, 0 },
			{ "/Android/data/a/new", O_WRONLY | O_CREAT, 0 }, { "/f", O_RDWR, 1 }, { "/Download", O_RDONLY, 1 }, { "/Download/f", O_RDONLY, 1 },
			{ "/Download/f", O_WRONLY, 1 }, { "/Download/new", O_WRONLY | O_CREAT, 1 }, { "/new", O_WRONLY | O_CREAT, 1 },
		};
		for (size_t k = 0; k < sizeof t / sizeof *t; k++) for (int other = 0; other < 2; other++) {
			if (!other && !kind && t[k].all_files) continue;   /* an ordinary app and the public files: shared_storage_by_owner */
			snprintf(name, sizeof name, "%s/%s%s", root, users[u ^ other], t[k].path);
			long got = try_open(name, t[k].flags), wanted = other ? TAWC_EACCES : 0;
			if (got != wanted) fprintf(stderr, "%u (%d), %s, %d: %ld, wanted %ld\n", apps[u], kind, name, t[k].flags, got, wanted);
			test_int_eq(got, wanted);
			asked++;
		}
		snprintf(name, sizeof name, "%s/%s/../%s/f", root, users[u], users[u ^ 1]);
		want("past its own folder", try_open(name, O_RDONLY), TAWC_EACCES);
	}
	want("questions", asked, 2 * 2 * (3 * 22 - 6));   /* an own public file is not asked for by an ordinary app */
	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(&v);
}

/* Beside the users' folders lies the socket at which the media provider asks for files through its own mount (StorageMount.java).
 * No app reaches it by either name, not to ask and not to put its own in that place: the rule is that the folder is no user's. */
test(shared_storage_keeps_the_mounts_socket_from_apps)
{
#if defined(__ANDROID__)
	printf("    skipping (host-only: Android's shell may not make a socket in a folder of the test)\n");
	return;
#endif
	th_view v;
	th_setup(&v, "shared-mount");
	store_setup(&v);
	char src[4300];
	storage_binds(&v, src, sizeof src);
	tawcroot_identity_reset();
	test_int_eq(try_mkdir("/data/media/10"), 0);
	test_int_eq(try_mkdir("/data/media/mount"), 0);
	test_int_eq(try_open("/data/media/mount/process", O_WRONLY | O_CREAT), 0);
	struct sockaddr_un at = { .sun_family = AF_UNIX, .sun_path = "/data/media/mount/socket" }, other = { .sun_family = AF_UNIX };
	int server = socket(AF_UNIX, SOCK_SEQPACKET, 0);
	test_true(server >= 0);
	want("our own part makes it", th_sys(TAWC_SYS_bind, server, &at, sizeof at, 0, 0, 0), 0);
	test_int_eq(listen(server, 8), 0);

	for (int who = 0; who < 4; who++) {   /* the media provider, an app, one with access to all files, the storage provider */
		if (who < 2) as(who ? APP_A : 1010214, who ? 0 : 1023); else as_all_files(1010081, who == 3);
		int c = socket(AF_UNIX, SOCK_SEQPACKET, 0);
		want("it asks", th_sys(TAWC_SYS_connect, c, &at, sizeof at, 0, 0, 0), who ? TAWC_EACCES : 0);
		close(c);
		if (!who) continue;
		for (int k = 0; k < 2; k++) {
			const char *root = k ? "/data/media" : "/storage/emulated";
			char name[120], to[120];
			snprintf(other.sun_path, sizeof other.sun_path, "%s/mount/socket", root);
			c = socket(AF_UNIX, SOCK_SEQPACKET, 0);
			want("by this name", th_sys(TAWC_SYS_connect, c, &other, sizeof other, 0, 0, 0), TAWC_EACCES);
			snprintf(other.sun_path, sizeof other.sun_path, "%s/mount/mine", root);
			want("a socket of its own there", th_sys(TAWC_SYS_bind, c, &other, sizeof other, 0, 0, 0), TAWC_EACCES);
			close(c);
			snprintf(name, sizeof name, "%s/mount/process", root);
			want("reading the number", try_open(name, O_RDONLY), TAWC_EACCES);
			want("writing the number", try_open(name, O_WRONLY), TAWC_EACCES);
			want("taking it away", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, name, 0, 0, 0, 0), TAWC_EACCES);
			snprintf(name, sizeof name, "%s/mount", root);
			snprintf(to, sizeof to, "%s/10/x", root);
			want("the folder to another place", th_sys(TAWC_SYS_renameat, AT_FDCWD, name, AT_FDCWD, to, 0, 0), TAWC_EACCES);
			want("a list of it", try_open(name, O_RDONLY | O_DIRECTORY), TAWC_EACCES);
		}
	}
	as(0, 0);
	want("it is all still there", try_open("/data/media/mount/process", O_RDONLY), 0);
	close(server);
	th_teardown(&v);
}

/* An app that looks into a public folder finds it empty, as on a phone where nothing in it is its own: a refusal ends apps
 * that do not expect one (a picture opened from the file manager). No name of a file gets out that way, and no way in. */
test(shared_storage_lists_nothing)
{
	th_view v;
	th_setup(&v, "shared-lists");
	store_setup(&v);
	char src[4300];
	storage_binds(&v, src, sizeof src);
	tawcroot_identity_reset();
	const char *dirs[] = { "/data/media/empty", "/data/media/10", "/data/media/10/Download", "/data/media/10/Download/sub", "/data/media/10/Android",
			       "/data/media/10/Android/data", A, "/data/media/11", "/data/media/11/Download" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) test_int_eq(try_mkdir(dirs[i]), 0);
	test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, A, APP_A, 1078, 0, 0), 0);
	test_int_eq(try_open("/data/media/10/Download/f", O_WRONLY | O_CREAT), 0);
	test_int_eq(try_open("/data/media/10/Download/sub/g", O_WRONLY | O_CREAT), 0);

	as(1010214, 1023);
	want("the media provider looks into Download", names_in("/storage/emulated/10/Download"), 2);
	as_all_files(1010081, 0);
	want("an app with all files does", names_in("/storage/emulated/10/Download"), 2);
	as(APP_A, 0);
	want("an app looks into Download", names_in("/storage/emulated/10/Download"), 0);
	want("by the other name", names_in("/data/media/10/Download/"), 0);
	want("into a folder below", names_in("/storage/emulated/10/Download/sub"), 0);
	want("into its own folder", names_in(A), 0);
	want("into the folder of the apps", names_in("/storage/emulated/10/Android/data"), TAWC_EACCES);
	want("into another user's folder", names_in("/storage/emulated/11/Download"), TAWC_EACCES);
	want("a folder that is not there", names_in("/storage/emulated/10/Pictures"), TAWC_EACCES);
	want("a file as a folder", names_in("/storage/emulated/10/Download/f"), TAWC_EACCES);
	want("the empty folder by its own name", names_in("/storage/emulated/empty"), TAWC_EACCES);
	long dir = th_sys(TAWC_SYS_openat, AT_FDCWD, "/storage/emulated/10", O_RDONLY | O_DIRECTORY, 0, 0, 0), sub;
	test_true(dir >= 0);
	sub = th_sys(TAWC_SYS_openat, dir, "Download", O_RDONLY | O_DIRECTORY, 0, 0, 0);
	test_true(sub >= 0);
	struct stat st = { 0 }, real = { 0 };
	want("Download is a folder", th_sys(TAWC_SYS_fstatat, AT_FDCWD, "/storage/emulated/10/Download", &st, 0, 0, 0), 0);
	want("to look at, too", S_ISDIR(st.st_mode), 1);
	want("a file in it is not to be looked at", th_sys(TAWC_SYS_fstatat, AT_FDCWD, "/storage/emulated/10/Download/f", &st, 0, 0, 0), TAWC_EACCES);
	want("nor a file that is not there", th_sys(TAWC_SYS_fstatat, AT_FDCWD, "/storage/emulated/10/Download/x", &st, 0, 0, 0), TAWC_EACCES);

	/* What it holds is the empty folder: nothing comes out of it, nothing goes in. */
	char path[4400];
	snprintf(path, sizeof path, "%s/10/Download", src);
	test_int_eq(lstat(path, &real), 0);
	test_int_eq(fstat((int)sub, &st), 0);
	want("it is not the real folder", st.st_ino == real.st_ino, 0);
	want("a file by the open folder", th_sys(TAWC_SYS_openat, sub, "f", O_RDONLY, 0, 0, 0), TAWC_EACCES);
	want("a way out of it", th_sys(TAWC_SYS_openat, sub, "../10/Download/f", O_RDONLY, 0, 0, 0), TAWC_EACCES);
	want("a new file by the open folder", th_sys(TAWC_SYS_openat, sub, "new", O_WRONLY | O_CREAT, 0600, 0, 0), TAWC_EACCES);
	want("a new folder by the open folder", th_sys(TAWC_SYS_mkdirat, sub, "new", 0700, 0, 0, 0), TAWC_EACCES);
	want("a file without a name in it", th_sys(TAWC_SYS_openat, AT_FDCWD, "/storage/emulated/10/Download", O_TMPFILE | O_RDWR, 0600, 0, 0), TAWC_EACCES);
	want("its mode by the open folder", th_sys(TAWC_SYS_fchmod, sub, 0777, 0, 0, 0, 0), TAWC_EPERM);
	want("its mode by the path", th_sys(TAWC_SYS_fchmodat, AT_FDCWD, "/storage/emulated/10/Download", 0777, 0, 0, 0), TAWC_EACCES);
	want("a new folder by the path", try_mkdir("/storage/emulated/10/Download/new"), TAWC_EACCES);
	want("the folder removed", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/storage/emulated/10/Download/sub", AT_REMOVEDIR, 0, 0, 0), TAWC_EACCES);
	want("into it and on", th_sys(TAWC_SYS_fchdir, sub, 0, 0, 0, 0, 0), 0);
	want("a file from there", try_open("f", O_RDONLY), TAWC_EACCES);
	want("a new file from there", try_open("new", O_WRONLY | O_CREAT), TAWC_EACCES);
	close((int)sub);
	close((int)dir);
	snprintf(path, sizeof path, "%s/empty", src);
	test_int_eq(chdir("/"), 0);
	want("the empty folder has stayed empty", rmdir(path), 0);
	want("without it", names_in("/storage/emulated/10/Download"), TAWC_EACCES);

	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(&v);
}

static bool no_host_link(long nr, const long args[6], long *ret)
{
	(void)args;
	if (nr != TAWC_SYS_linkat) return false;
	*ret = TAWC_EPERM;   /* as Android's kernel answers apps */
	return true;
}

/* In the app the storage lies inside the guest's own tree, next to the store that stands in for hard links. A file handed over
 * for reading must not get a second name through it, one without a rule, and no name of the store may land in the storage. */
test(shared_storage_stays_out_of_the_link_store)
{
	th_view v;
	th_setup(&v, "shared-store");
	char src[4300], fdlink[64];
	snprintf(g_store, sizeof g_store, "%s/tawcroot", v.root);
	tawcroot_linkstore_configure(g_store);
	storage_binds(&v, src, sizeof src);
	test_int_eq(tawcroot_path_add_bind("/proc", "/proc", 0), 0);
	tawcroot_identity_reset();
	const char *dirs[] = { "/data/media/10", "/data/media/10/Download", "/data/media/10/Android", "/data/media/10/Android/data", A };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) test_int_eq(try_mkdir(dirs[i]), 0);
	test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, A, APP_A, 1078, 0, 0), 0);
	test_int_eq(try_open("/data/media/10/Download/f", O_WRONLY | O_CREAT), 0);

	as(1010214, 1023);
	long given = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/media/10/Download/f", O_RDONLY, 0, 0, 0);
	test_true(given >= 0);
	as(APP_A, 0);
	test_int_eq(try_open(A "/f", O_WRONLY | O_CREAT), 0);
	test_int_eq(try_open("/run/mine", O_WRONLY | O_CREAT), 0);
	snprintf(fdlink, sizeof fdlink, "/proc/self/fd/%ld", given);

	for (int host_links = 0; host_links < 2; host_links++) {
		/* first as on a device, where the kernel refuses hard links and the store takes over, then on a kernel that makes them */
		tawcroot_test_raw_hook = host_links ? NULL : no_host_link;
		want("a second name by the open file", th_sys(TAWC_SYS_linkat, given, "", AT_FDCWD, "/run/x", AT_EMPTY_PATH, 0), TAWC_EXDEV);
		want("a second name by /proc", th_sys(TAWC_SYS_linkat, AT_FDCWD, fdlink, AT_FDCWD, "/run/y", AT_SYMLINK_FOLLOW, 0), TAWC_EXDEV);
		want("a second name of the own file", th_sys(TAWC_SYS_linkat, AT_FDCWD, A "/f", AT_FDCWD, "/run/z", 0, 0), TAWC_EXDEV);
		want("a private file's name in the storage", th_sys(TAWC_SYS_linkat, AT_FDCWD, "/run/mine", AT_FDCWD, A "/in", 0, 0), TAWC_EXDEV);
		long own = th_sys(TAWC_SYS_openat, AT_FDCWD, "/run/mine", O_RDONLY, 0, 0, 0);
		want("the same by the open file", th_sys(TAWC_SYS_linkat, own, "", AT_FDCWD, A "/in", AT_EMPTY_PATH, 0), TAWC_EXDEV);
		close((int)own);
		/* For the media provider the kernel follows the link in /proc: the store would put a link where the file was. */
		as(1010214, 1023);
		want("the provider's second name by /proc", th_sys(TAWC_SYS_linkat, AT_FDCWD, fdlink, AT_FDCWD, "/run/p", AT_SYMLINK_FOLLOW, 0), TAWC_EXDEV);
		as(APP_A, 0);
		tawcroot_test_raw_hook = NULL;
		const char *gone[] = { "/run/x", "/run/y", "/run/z", A "/in", "/run/p" };
		for (int i = 0; i < 5; i++) want(gone[i], owner(test_ctx, gone[i]), TAWC_ENOENT);
	}
	/* A private file that has two names already, through the store. */
	tawcroot_test_raw_hook = no_host_link;
	want("a pair in private folders", th_sys(TAWC_SYS_linkat, AT_FDCWD, "/run/mine", AT_FDCWD, "/run/two", 0, 0), 0);
	want("a third name in the storage", th_sys(TAWC_SYS_linkat, AT_FDCWD, "/run/two", AT_FDCWD, A "/three", 0, 0), TAWC_EXDEV);
	tawcroot_test_raw_hook = NULL;
	want("a name of the pair moved in", th_sys(TAWC_SYS_renameat, AT_FDCWD, "/run/two", AT_FDCWD, A "/three", 0, 0), TAWC_EXDEV);

	/* The files are still plain ones in their own place. */
	const char *plain[] = { "10/Download/f", "10/Android/data/a/f" };
	for (int i = 0; i < 2; i++) {
		char host[4400];
		struct stat st = { 0 };
		snprintf(host, sizeof host, "%s/%s", src, plain[i]);
		test_int_eq(lstat(host, &st), 0);
		want(plain[i], S_ISREG(st.st_mode) ? (long)st.st_nlink : -1, 1);
	}
	close((int)given);

	/* A file without a name still gets its first one there: that is how a finished download appears. */
	as(1010214, 1023);
	long unnamed = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/media/10/Download", O_TMPFILE | O_RDWR, 0600, 0, 0);
	test_true(unnamed >= 0);
	tawcroot_test_raw_hook = no_host_link;
	want("a file without a name", th_sys(TAWC_SYS_linkat, unnamed, "", AT_FDCWD, "/data/media/10/Download/done", AT_EMPTY_PATH, 0), 0);
	tawcroot_test_raw_hook = NULL;
	want("its new name", try_open("/storage/emulated/10/Download/done", O_RDWR), 0);
	close((int)unnamed);

	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(&v);
}
