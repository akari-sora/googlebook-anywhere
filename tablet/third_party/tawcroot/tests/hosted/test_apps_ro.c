/* The programs of installed apps (owners.h, tawcroot_owners_apps; switch apps_ro): root, the system server and artd change
 * them, an app does not, by whatever path or descriptor; reading stays open to all. Without the switch nothing is refused. */

#include <cleat/test.h>

#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include "hosted.h"
#include "linkstore_fixture.h"
#include "../integration/rootfs_helpers.h"

#include "errno_neg.h"
#include "identity.h"
#include "namespace.h"
#include "owners.h"
#include "path.h"
#include "sysnr.h"
#include "tune.h"

#ifndef O_TMPFILE
# define O_TMPFILE (020000000 | O_DIRECTORY)
#endif

#define APP 1010201u        /* user 10 */
#define DIR_ "/data/app/~~x==/com.a-y=="
#define APK DIR_ "/base.apk"

static void as(uint32_t uid)
{
	tawc_identity id = { .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid, .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
			     .ngroups = 1, .groups = { uid } };
	tawcroot_identity_load(&id);
}

/* One line for each wrong answer: a run without the check it is for has to show it. */
#define want(what, got, wanted) do {                                            \
	long got_ = (got), wanted_ = (wanted);                                  \
	if (got_ != wanted_) fprintf(stderr, "%s: %ld, wanted %ld\n", what, got_, wanted_); \
	test_int_eq(got_, wanted_);                                             \
} while (0)

#define try_open(path, flags) try_open_impl(test_ctx, (path), (flags))
static long try_open_impl(TestCtx *test_ctx, const char *path, int flags)
{
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, path, flags, 0600, 0, 0);
	if (fd < 0) return fd;
	close((int)fd);
	return 0;
}
#define try_mkdir(path) th_sys(TAWC_SYS_mkdirat, AT_FDCWD, (path), 0755, 0, 0, 0)

static bool no_host_link(long nr, const long args[6], long *ret)
{
	(void)args;
	if (nr != TAWC_SYS_linkat) return false;
	*ret = TAWC_EPERM;   /* as Android's kernel answers apps */
	return true;
}

static void setup(TestCtx *test_ctx, th_view *v, const char *tag)
{
	th_setup(v, tag);
	snprintf(g_store, sizeof g_store, "%s/tawcroot", v->root);
	tawcroot_linkstore_configure(g_store);
	test_int_eq(tawcroot_path_add_bind("/proc", "/proc", 0), 0);
	test_int_eq(tawcroot_owners_setup(), 0);
	tawcroot_identity_reset();
	const char *dirs[] = { "/data", "/data/app", "/data/app/~~x==", DIR_, DIR_ "/oat", "/data/apps", "/data/user", "/data/user/com.a" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) test_int_eq(try_mkdir(dirs[i]), 0);
	test_int_eq(try_open(APK, O_WRONLY | O_CREAT), 0);
	test_int_eq(th_sys(TAWC_SYS_fchownat, AT_FDCWD, "/data/user/com.a", APP, APP, 0, 0), 0);
	tawcroot_tune |= TAWC_TUNE_APPS_RO;
}

static void teardown(TestCtx *test_ctx, th_view *v)
{
	tawcroot_test_raw_hook = NULL;
	tawcroot_tune &= ~TAWC_TUNE_APPS_RO;
	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(v);
}

test(apps_ro_who_may_write)
{
	th_view v;
	setup(test_ctx, &v, "apps-who");
	const struct { const char *name; uint32_t uid; int may; } who[] = {
		{ "root", 0, 1 }, { "the system server", 1000, 1 }, { "artd", 1082, 1 },
		{ "an app", APP, 0 }, { "an app of user 0", 10201, 0 }, { "an isolated process", 1099001, 0 },
		{ "the system uid of another user", 1001000, 0 }, { "adb's shell", 2000, 0 },
	};
	char what[200], path[200];
	for (size_t i = 0; i < sizeof who / sizeof *who; i++) {
		as(who[i].uid);
		long wanted = who[i].may ? 0 : TAWC_EACCES;
		snprintf(what, sizeof what, "%s opens it for writing", who[i].name);
		want(what, try_open(APK, O_RDWR), wanted);
		snprintf(what, sizeof what, "%s asks whether it may write", who[i].name);
		want(what, th_sys(TAWC_SYS_faccessat, AT_FDCWD, APK, W_OK, 0, 0, 0), wanted);
		snprintf(what, sizeof what, "%s makes a file beside it", who[i].name);
		snprintf(path, sizeof path, DIR_ "/oat/%zu", i);
		want(what, try_open(path, O_WRONLY | O_CREAT), wanted);
		snprintf(what, sizeof what, "%s reads it", who[i].name);
		want(what, try_open(APK, O_RDONLY), 0);
	}
	/* The switch is off: today's answers. */
	tawcroot_tune &= ~TAWC_TUNE_APPS_RO;
	as(APP);
	want("an app, switch off", try_open(APK, O_RDWR), 0);
	teardown(test_ctx, &v);
}

test(apps_ro_no_way_to_change_it)
{
	th_view v;
	setup(test_ctx, &v, "apps-ways");
	as(APP);
	const char *mine = "/data/user/com.a/mine";
	want("a file of its own", try_open(mine, O_RDWR | O_CREAT), 0);
	want("a file in a folder with a like name", try_open("/data/apps/x", O_WRONLY | O_CREAT), 0);

	const int flags[] = { O_WRONLY, O_RDWR, O_RDONLY | O_TRUNC, O_WRONLY | O_APPEND, O_RDWR | O_NOFOLLOW, O_WRONLY | O_CREAT };
	char what[200], path[4600];
	for (size_t i = 0; i < sizeof flags / sizeof *flags; i++) {
		snprintf(what, sizeof what, "open with 0%o", flags[i]);
		want(what, try_open(APK, flags[i]), TAWC_EACCES);
	}
	/* A file that is there needs no making: such a call only reads. */
	want("open or make, for reading, a program that is there", try_open(APK, O_RDONLY | O_CREAT), 0);
	want("open or make, for reading, one that is not there", try_open(DIR_ "/new", O_RDONLY | O_CREAT), TAWC_EACCES);
	want("make for reading a program that is there", try_open(APK, O_RDONLY | O_CREAT | O_EXCL), TAWC_EACCES);
	const char *other[] = { "/data/user/../app/~~x==/com.a-y==/base.apk", "/data//app/./~~x==/com.a-y==/base.apk" };
	for (int i = 0; i < 2; i++) want(other[i], try_open(other[i], O_RDWR), TAWC_EACCES);
	long dir = th_sys(TAWC_SYS_openat, AT_FDCWD, DIR_, O_RDONLY | O_DIRECTORY, 0, 0, 0);
	test_true(dir >= 0);
	want("open below an open folder", th_sys(TAWC_SYS_openat, dir, "base.apk", O_RDWR, 0, 0, 0), TAWC_EACCES);
	close((int)dir);
	want("a link of its own to it", th_sys(TAWC_SYS_symlinkat, APK, AT_FDCWD, "/data/user/com.a/l", 0, 0, 0), 0);
	want("open by that link", try_open("/data/user/com.a/l", O_RDWR), TAWC_EACCES);

	want("a new app", try_mkdir("/data/app/evil"), TAWC_EACCES);
	want("a new link", th_sys(TAWC_SYS_symlinkat, "/x", AT_FDCWD, DIR_ "/s", 0, 0, 0), TAWC_EACCES);
	want("a new pipe", th_sys(TAWC_SYS_mknodat, AT_FDCWD, DIR_ "/p", S_IFIFO | 0600, 0, 0, 0), TAWC_EACCES);
	want("a file without a name", try_open(DIR_, O_TMPFILE | O_RDWR), TAWC_EACCES);
	/* `mkdir -p` goes on when a folder is there, and only then. */
	const uint32_t callers[] = { 2000, APP };
	for (int i = 0; i < 2; i++) {
		as(callers[i]);
		const char *there[] = { "/data", "/data/app", DIR_, DIR_ "/oat" };
		for (int k = 0; k < 4; k++) {
			snprintf(what, sizeof what, "%u makes %s, which is there", callers[i], there[k]);
			want(what, try_mkdir(there[k]), TAWC_EEXIST);
		}
		want("a new folder", try_mkdir(DIR_ "/d"), TAWC_EACCES);
		want("a new folder in one that is not there", try_mkdir(DIR_ "/d/d"), TAWC_ENOENT);
		want("a new folder in one that is not there, further down", try_mkdir(DIR_ "/d/d/d/"), TAWC_ENOENT);
		want("a new folder in a file", try_mkdir(APK "/d"), TAWC_ENOTDIR);
	}
	want("delete", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, APK, 0, 0, 0, 0), TAWC_EACCES);
	want("delete a folder", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, DIR_ "/oat", AT_REMOVEDIR, 0, 0, 0), TAWC_EACCES);
	want("another name", th_sys(TAWC_SYS_renameat, AT_FDCWD, APK, AT_FDCWD, "/data/user/com.a/out", 0, 0), TAWC_EACCES);
	want("its own file in its place", th_sys(TAWC_SYS_renameat, AT_FDCWD, mine, AT_FDCWD, APK, 0, 0), TAWC_EACCES);
	want("the folder under another name", th_sys(TAWC_SYS_renameat, AT_FDCWD, "/data/app", AT_FDCWD, "/data/app2", 0, 0), TAWC_EACCES);
	want("/data under another name", th_sys(TAWC_SYS_renameat, AT_FDCWD, "/data", AT_FDCWD, "/data2", 0, 0), TAWC_EACCES);
	want("another mode", th_sys(TAWC_SYS_fchmodat, AT_FDCWD, APK, 0777, 0, 0, 0), TAWC_EACCES);
	want("another length", th_sys(TAWC_SYS_truncate, APK, 0, 0, 0, 0, 0), TAWC_EACCES);
	want("another time", th_sys(TAWC_SYS_utimensat, AT_FDCWD, APK, 0, 0, 0, 0), TAWC_EACCES);
	want("an attribute", th_sys(TAWC_SYS_setxattr, APK, "user.x", "1", 1, 0, 0), TAWC_EACCES);

	/* A second name, by which it could write. */
	for (int host_links = 0; host_links < 2; host_links++) {
		tawcroot_test_raw_hook = host_links ? NULL : no_host_link;
		want("a second name", th_sys(TAWC_SYS_linkat, AT_FDCWD, APK, AT_FDCWD, "/data/user/com.a/two", 0, 0), TAWC_EPERM);
		long r = th_sys(TAWC_SYS_openat, AT_FDCWD, APK, O_RDONLY, 0, 0, 0);
		test_true(r >= 0);
		want("a second name by the open file", th_sys(TAWC_SYS_linkat, r, "", AT_FDCWD, "/data/user/com.a/two", AT_EMPTY_PATH, 0), TAWC_EPERM);
		snprintf(path, sizeof path, "/proc/self/fd/%ld", r);
		want("a second name by /proc", th_sys(TAWC_SYS_linkat, AT_FDCWD, path, AT_FDCWD, "/data/user/com.a/two", AT_SYMLINK_FOLLOW, 0), TAWC_EPERM);
		tawcroot_test_raw_hook = NULL;
		want("the open file again, for writing", try_open(path, O_RDWR), TAWC_EACCES);
		want("the open file again, for reading", try_open(path, O_RDONLY), 0);
		want("another mode by the open file", th_sys(TAWC_SYS_fchmod, r, 0777, 0, 0, 0, 0), TAWC_EPERM);
		want("another mode by the open file, newer call", th_sys(TAWC_SYS_fchmodat2, r, "", 0777, AT_EMPTY_PATH, 0, 0), TAWC_EPERM);
		want("another time by the open file", th_sys(TAWC_SYS_utimensat, r, 0, 0, 0, 0, 0), TAWC_EPERM);
		want("another time by the open file and no path", th_sys(TAWC_SYS_utimensat, r, "", 0, AT_EMPTY_PATH, 0, 0), TAWC_EPERM);
		want("another time, no path and no word that this is meant", th_sys(TAWC_SYS_utimensat, r, "", 0, 0, 0, 0), TAWC_ENOENT);
		want("an attribute by the open file", th_sys(TAWC_SYS_fsetxattr, r, "user.x", "1", 1, 0, 0), TAWC_EPERM);
		close((int)r);
	}
	/* The same for its own file stays possible. */
	tawcroot_test_raw_hook = no_host_link;
	want("a second name of its own file", th_sys(TAWC_SYS_linkat, AT_FDCWD, mine, AT_FDCWD, "/data/user/com.a/mine2", 0, 0), 0);
	/* A file of the system image, where link_copy makes a copy for Android: none for an app, by path or by the open file. */
	tawcroot_tune |= TAWC_TUNE_LINK_COPY;
	as(0);
	want("/system", try_mkdir("/system"), 0);
	want("a program of the image", try_open("/system/b.apk", O_WRONLY | O_CREAT), 0);
	as(APP);
	want("a second name of a program of the image", th_sys(TAWC_SYS_linkat, AT_FDCWD, "/system/b.apk", AT_FDCWD, "/data/user/com.a/three", 0, 0), TAWC_EPERM);
	long b = th_sys(TAWC_SYS_openat, AT_FDCWD, "/system/b.apk", O_RDONLY, 0, 0, 0);
	want("the same by the open file", th_sys(TAWC_SYS_linkat, b, "", AT_FDCWD, "/data/user/com.a/three", AT_EMPTY_PATH, 0), TAWC_EPERM);
	close((int)b);
	want("no copy was made", try_open("/data/user/com.a/three", O_RDONLY), TAWC_ENOENT);
	as(1000);
	want("a second name for the system server", th_sys(TAWC_SYS_linkat, AT_FDCWD, "/system/b.apk", AT_FDCWD, "/data/three", 0, 0), 0);
	as(APP);
	tawcroot_tune &= ~TAWC_TUNE_LINK_COPY;
	tawcroot_test_raw_hook = NULL;
	long r = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/user/com.a/mine2", O_RDONLY, 0, 0, 0);
	test_true(r >= 0);
	snprintf(path, sizeof path, "/proc/self/fd/%ld", r);
	want("its own file again, for writing", try_open(path, O_RDWR), 0);
	close((int)r);

	/* Out of the rule: as on a phone. */
	want("chroot", th_sys(TAWC_SYS_chroot, "/data", 0, 0, 0, 0, 0), TAWC_EPERM);
	want("mount", th_sys(TAWC_SYS_mount, "/data", "/tmp", 0, MS_BIND, 0, 0), TAWC_EPERM);
	want("a user namespace", th_sys(__NR_unshare, CLONE_NEWUSER, 0, 0, 0, 0, 0), TAWC_EPERM);
	long made = th_sys(__NR_clone, CLONE_NEWUSER | SIGCHLD, 0, 0, 0, 0, 0);
	if (made == 0) _exit(0);
	want("a process in a user namespace", made, TAWC_EPERM);
	if (made > 0) waitpid((pid_t)made, NULL, 0);
	uint32_t session = tawcroot_namespace.session;
	tawcroot_namespace.session |= TAWC_NS_INIT_SESSION;   /* else nobody may */
	want("umount", th_sys(TAWC_SYS_umount2, "/data", 0, 0, 0, 0, 0), TAWC_EPERM);
	tawcroot_namespace.session = session;

	/* /proc's links, its own and another process's: root gets through, so the refusal means something. */
	test_int_eq(chdir(v.root), 0);
	snprintf(path, sizeof path, "%s%s", v.root, APK);
	int ready[2];
	test_int_eq(pipe(ready), 0);
	pid_t child = fork();
	if (child == 0) {
		char num[16];
		int n = snprintf(num, sizeof num, "%d", open(path, O_RDONLY));
		(void)!write(ready[1], num, (size_t)n + 1);
		for (;;) pause();
	}
	char num[16] = { 0 }, via[4][4700];
	test_true(read(ready[0], num, sizeof num - 1) > 0 && num[0] != '-');
	close(ready[0]);
	close(ready[1]);
	snprintf(via[0], sizeof via[0], "/proc/self/cwd%s", APK);
	snprintf(via[1], sizeof via[1], "/proc/%d/cwd%s", child, APK);
	snprintf(via[2], sizeof via[2], "/proc/%d/root%s", child, path);
	snprintf(via[3], sizeof via[3], "/proc/%d/fd/%s", child, num);
	for (int i = 0; i < 4; i++) {
		tawcroot_identity_reset();
		snprintf(what, sizeof what, "root by %s", via[i]);
		want(what, try_open(via[i], O_RDWR), 0);
		as(APP);
		want(via[i], try_open(via[i], O_RDWR), TAWC_EACCES);
		want(via[i], try_open(via[i], O_RDONLY), 0);
	}
	/* The same file when the installer has taken its name away: it can still be read, never changed. */
	tawcroot_identity_reset();
	want("root deletes it", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, APK, 0, 0, 0, 0), 0);
	as(APP);
	want("a deleted file of another process, for reading", try_open(via[3], O_RDONLY), 0);
	want("a deleted file of another process, for writing", try_open(via[3], O_RDWR), TAWC_EACCES);
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	tawcroot_identity_reset();
	want("root makes it again", try_open(APK, O_WRONLY | O_CREAT), 0);

	/* Nothing of it is gone or new. */
	struct stat st;
	want("the program", th_sys(TAWC_SYS_fstatat, AT_FDCWD, APK, &st, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
	want("its names", (long)st.st_nlink, 1);
	want("a second name was made", th_sys(TAWC_SYS_fstatat, AT_FDCWD, "/data/user/com.a/two", &st, AT_SYMLINK_NOFOLLOW, 0, 0), TAWC_ENOENT);
	teardown(test_ctx, &v);
}

/* The installer gives a program a second name when an app is changed in part (splits). Android refuses hard links here, so both
 * names lead into the link store: the rule has to know the file by the name. */
test(apps_ro_program_with_two_names)
{
	th_view v;
	setup(test_ctx, &v, "apps-two");
	tawcroot_test_raw_hook = no_host_link;
	want("the installer's second name", th_sys(TAWC_SYS_linkat, AT_FDCWD, APK, AT_FDCWD, "/data/app/two.apk", 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
	for (int i = 0; i < 2; i++) {
		const char *name = i ? "/data/app/two.apk" : APK;
		char link[64];
		tawcroot_identity_reset();
		want("root writes", try_open(name, O_RDWR), 0);
		as(APP);
		want("an app reads", try_open(name, O_RDONLY), 0);
		want("an app writes", try_open(name, O_RDWR), TAWC_EACCES);
		want("an app writes, last link not followed", try_open(name, O_RDWR | O_NOFOLLOW), TAWC_EACCES);
		want("an app asks whether it may write", th_sys(TAWC_SYS_faccessat, AT_FDCWD, name, W_OK, 0, 0, 0), TAWC_EACCES);
		want("an app changes the mode", th_sys(TAWC_SYS_fchmodat, AT_FDCWD, name, 0777, 0, 0, 0), TAWC_EACCES);
		tawcroot_test_raw_hook = no_host_link;
		want("an app gives a third name", th_sys(TAWC_SYS_linkat, AT_FDCWD, name, AT_FDCWD, "/data/user/com.a/three", 0, 0), TAWC_EPERM);
		tawcroot_test_raw_hook = NULL;
		long r = th_sys(TAWC_SYS_openat, AT_FDCWD, name, O_RDONLY, 0, 0, 0);
		test_true(r >= 0);
		snprintf(link, sizeof link, "/proc/self/fd/%ld", r);
		want("an app opens the open file again for writing", try_open(link, O_RDWR), TAWC_EACCES);
		want("an app changes the mode by the open file", th_sys(TAWC_SYS_fchmod, r, 0777, 0, 0, 0, 0), TAWC_EPERM);
		close((int)r);
	}
	teardown(test_ctx, &v);
}

/* Android itself names programs elsewhere too: a backup before an update is a second name of the program, and an update that waits
 * for a restart lies in a folder of its own. */
test(apps_ro_programs_outside_data_app)
{
	th_view v;
	setup(test_ctx, &v, "apps-places");
	const char *dirs[] = { "/data/rollback", "/data/rollback/1", "/data/rollback/1/com.a", "/data/app-staging", "/data/app-staging/session_1",
			       "/data/rollbacks", "/data/app-stagings", "/data/rollback-history" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) test_int_eq(try_mkdir(dirs[i]), 0);
	const char *names[] = { "/data/rollback/1/com.a/base.apk", "/data/app-staging/session_1/base.apk" };
	tawcroot_test_raw_hook = no_host_link;
	want("the backup, a second name", th_sys(TAWC_SYS_linkat, AT_FDCWD, APK, AT_FDCWD, names[0], 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
	want("the update that waits", try_open(names[1], O_WRONLY | O_CREAT), 0);
	for (int i = 0; i < 2; i++) {
		char what[200], dir[200];
		snprintf(dir, sizeof dir, "%.*s", (int)(strlen(names[i]) - strlen("/base.apk")), names[i]);
		as(1000);
		want("the system server writes", try_open(names[i], O_RDWR), 0);
		as(APP);
#define WANT(text, got, wanted) do { snprintf(what, sizeof what, "%s: " text, names[i]); want(what, got, wanted); } while (0)
		WANT("read", try_open(names[i], O_RDONLY), 0);
		WANT("write", try_open(names[i], O_RDWR), TAWC_EACCES);
		WANT("empty it", try_open(names[i], O_RDONLY | O_TRUNC), TAWC_EACCES);
		WANT("another mode", th_sys(TAWC_SYS_fchmodat, AT_FDCWD, names[i], 0777, 0, 0, 0), TAWC_EACCES);
		WANT("delete", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, names[i], 0, 0, 0, 0), TAWC_EACCES);
		WANT("its folder under another name", th_sys(TAWC_SYS_renameat, AT_FDCWD, dir, AT_FDCWD, "/data/user/com.a/dir", 0, 0), TAWC_EACCES);
		snprintf(dir + strlen(dir), sizeof dir - strlen(dir), "/new");
		WANT("a new file beside it", try_open(dir, O_WRONLY | O_CREAT), TAWC_EACCES);
		tawcroot_test_raw_hook = no_host_link;
		WANT("another name", th_sys(TAWC_SYS_linkat, AT_FDCWD, names[i], AT_FDCWD, "/data/user/com.a/three", 0, 0), TAWC_EPERM);
		tawcroot_test_raw_hook = NULL;
#undef WANT
	}
	as(APP);
	want("the program itself", try_open(APK, O_RDWR), TAWC_EACCES);
	const char *alike[] = { "/data/rollbacks/x", "/data/app-stagings/x", "/data/rollback-history/x" };
	for (int i = 0; i < 3; i++) want(alike[i], try_open(alike[i], O_WRONLY | O_CREAT), 0);
	teardown(test_ctx, &v);
}
