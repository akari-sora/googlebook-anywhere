/* The entry of a file follows the file (owners.h): a name taken away, a number used again, a wait that a signal ends. */

#include <cleat/test.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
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

#define APP 1010201u
#define OTHER 1010202u
enum { NEW = 64 };

static void as(uint32_t uid)
{
	tawc_identity id = { .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid, .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
			     .ngroups = 1, .groups = { uid } };
	tawcroot_identity_load(&id);
}

#define want(what, got, wanted) do {                                            \
	long got_ = (got), wanted_ = (wanted);                                  \
	if (got_ != wanted_) fprintf(stderr, "%s: %ld, wanted %ld\n", what, got_, wanted_); \
	test_int_eq(got_, wanted_);                                             \
} while (0)

static TestCtx *g_ctx;   /* for what runs inside a call */

static long make(const char *path)
{
	TestCtx *test_ctx = g_ctx;
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, path, O_WRONLY | O_CREAT | O_EXCL, 0600, 0, 0);
	if (fd < 0) return fd;
	close((int)fd);
	return 0;
}

static long owner(const char *path)
{
	TestCtx *test_ctx = g_ctx;
	struct stat st;
	long rv = th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, AT_SYMLINK_NOFOLLOW, 0, 0);
	return rv ? rv : (long)st.st_uid;
}

static void setup(TestCtx *test_ctx, th_view *v, const char *tag)
{
	g_ctx = test_ctx;
	th_setup(v, tag);
	store_setup(v);
	test_int_eq(tawcroot_owners_setup(), 0);
	tawcroot_identity_reset();
	test_int_eq(th_sys(TAWC_SYS_mkdirat, AT_FDCWD, "/w", 0777, 0, 0, 0), 0);
}

static void teardown(TestCtx *test_ctx, th_view *v)
{
	tawcroot_test_raw_hook = NULL;
	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(v);
}

/* Another app makes files the moment the name is gone, before the call that took it away has returned. */
static long g_call;
static int g_made;
static bool others_make_files(long nr, const long a[6], long *ret)
{
	if (nr != g_call || g_made) return false;
	*ret = syscall(nr, a[0], a[1], a[2], a[3], a[4], a[5]);
	as(OTHER);
	char path[40];
	for (g_made = 0; g_made < NEW; g_made++) {
		snprintf(path, sizeof path, "/w/new%d", g_made);
		if (make(path)) break;
	}
	as(APP);
	return true;
}

static void taken_away(TestCtx *test_ctx, long nr, const char *tag)
{
	th_view v;
	char path[40];
	struct stat old, st;
	int same = 0;
	setup(test_ctx, &v, tag);
	as(APP);
	want("a file of the app", make("/w/f"), 0);
	want("another", make("/w/g"), 0);
	want("its number", th_sys(TAWC_SYS_fstatat, AT_FDCWD, "/w/f", &old, 0, 0, 0), 0);
	g_call = nr;
	g_made = 0;
	tawcroot_test_raw_hook = others_make_files;
	want("the call", nr == TAWC_SYS_unlinkat ? th_sys(nr, AT_FDCWD, "/w/f", 0, 0, 0, 0)
						 : th_sys(nr, AT_FDCWD, "/w/g", AT_FDCWD, "/w/f", 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
	want("files made meanwhile", g_made, NEW);
	for (int i = 0; i < g_made; i++) {
		snprintf(path, sizeof path, "/w/new%d", i);
		want(path, owner(path), OTHER);
		if (!th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, 0, 0, 0) && st.st_ino == old.st_ino) same++;
	}
	fprintf(stderr, "%s: %d of %d new files have the old number\n", tag, same, g_made);
	want("the old number, while its file was not done with", same, 0);
	teardown(test_ctx, &v);
}

test(owner_records_number_used_again) { taken_away(test_ctx, TAWC_SYS_unlinkat, "owner-unlink"); }
test(owner_records_number_used_again_rename) { taken_away(test_ctx, TAWC_SYS_renameat2, "owner-rename"); }

test(owner_records_names)
{
	th_view v;
	setup(test_ctx, &v, "owner-names");
	as(APP);
	want("a file", make("/w/a"), 0);
	want("a folder", th_sys(TAWC_SYS_mkdirat, AT_FDCWD, "/w/d", 0700, 0, 0, 0), 0);
	want("a file in it", make("/w/d/x"), 0);
	want("the folder is not empty", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/d", AT_REMOVEDIR, 0, 0, 0), TAWC_ENOTEMPTY);
	want("and keeps its owner", owner("/w/d"), APP);
	want("a folder is no file", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/d", 0, 0, 0, 0), TAWC_EISDIR);
	want("and keeps it still", owner("/w/d"), APP);
	want("onto itself", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/w/a", AT_FDCWD, "/w/a", 0, 0), 0);
	want("changes nothing", owner("/w/a"), APP);
	as(OTHER);
	want("another app's file", make("/w/b"), 0);
	want("the two change places", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/w/a", AT_FDCWD, "/w/b", 2 /* RENAME_EXCHANGE */, 0), 0);
	want("each with its owner", owner("/w/b"), APP);
	want("and the other", owner("/w/a"), OTHER);
	want("one replaces the other", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/w/a", AT_FDCWD, "/w/b", 0, 0), 0);
	want("and brings its owner", owner("/w/b"), OTHER);
	teardown(test_ctx, &v);
}

/* The next file with its number may be the host's, which writes no entry of its own. */
test(owner_records_a_dead_file_leaves_none)
{
	th_view v;
	char host[4400];
	struct stat st;
	setup(test_ctx, &v, "owner-dead");
	as(APP);
	const struct { const char *path; int dir; } c[] = { { "/w/file", 0 }, { "/w/dir", 1 } };
	for (int i = 0; i < 2; i++) {
		want("made", c[i].dir ? th_sys(TAWC_SYS_mkdirat, AT_FDCWD, c[i].path, 0700, 0, 0, 0) : make(c[i].path), 0);
		snprintf(host, sizeof host, "%s%s", v.root, c[i].path);
		test_int_eq(lstat(host, &st), 0);
		want("has an owner", owner(c[i].path), APP);
		tawcroot_owners_stat(&st);
		want("by its number", st.st_uid, APP);
		want("goes", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, c[i].path, c[i].dir ? AT_REMOVEDIR : 0, 0, 0, 0), 0);
		tawcroot_owners_stat(&st);
		want("no entry stays", st.st_uid, 0);
	}
	teardown(test_ctx, &v);
}

/* A socket gets its name from bind, not from open. Android's shell may not make one in the test's folder, so a file stands in. */
static bool bind_makes_a_file(long nr, const long a[6], long *ret)
{
	if (nr != TAWC_SYS_bind) return false;
	int fd = open(((const struct sockaddr_un *)a[1])->sun_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
	*ret = fd < 0 ? -errno : 0;
	if (fd >= 0) close(fd);
	return true;
}

test(owner_records_socket)
{
	th_view v;
	setup(test_ctx, &v, "owner-socket");
	as(APP);
	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = "/w/s" }, none = { .sun_family = AF_UNIX, .sun_path = "/no/s" };
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	test_true(fd >= 0);
	tawcroot_test_raw_hook = bind_makes_a_file;
	want("bind", th_sys(TAWC_SYS_bind, fd, &a, sizeof a, 0, 0, 0), 0);
	want("bind where no folder is", th_sys(TAWC_SYS_bind, fd, &none, sizeof none, 0, 0, 0), TAWC_ENOENT);
	tawcroot_test_raw_hook = NULL;
	want("the socket has its owner", owner("/w/s"), APP);
	close(fd);
	teardown(test_ctx, &v);
}

static int g_ended;
static bool wait_ends(long nr, const long a[6], long *ret)
{
	(void)a;
	if (nr != __NR_flock || g_ended >= 3) return false;
	g_ended++;
	*ret = TAWC_EINTR;
	return true;
}

test(owner_records_wait_ended_by_a_signal)
{
	th_view v;
	setup(test_ctx, &v, "owner-eintr");
	as(APP);
	g_ended = 0;
	tawcroot_test_raw_hook = wait_ends;
	want("a new file", make("/w/f"), 0);
	tawcroot_test_raw_hook = NULL;
	want("waits ended by a signal", g_ended, 3);
	want("it has its owner", owner("/w/f"), APP);
	teardown(test_ctx, &v);
}
