/* A file or an empty folder is deleted by its name in a folder that is open: unlinkat(fd, "name"). On Linux the folder is the one that is
 * open, whatever it is called by now. Whoever clears a folder that others may rename counts on that: he asks the open folder whose it is,
 * and what he deletes afterwards is in that one.
 *
 * Two folders, a and b, each with the same two names in it. a is open. The names of a and b are exchanged
 *   before the call        by somebody outside, whom the layer never hears of, or by a program in the guest
 *   while the call runs    after the layer has looked where the folder is, and before the host deletes
 * and each time what is deleted has to be a's, and b has to be whole. So for a folder that was moved away, one that a link has taken the
 * place of, and one that is closed.
 *
 * What is beside the delete goes with the same file: the count of a second name, the entry of its owner, and what the path cache knows.
 * And what is refused without the switch is refused with it, in the same words. */

#include <cleat/test.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "hosted.h"
#include "linkstore_fixture.h"
#include "../integration/rootfs_helpers.h"

#include "errno_neg.h"
#include "identity.h"
#include "namespace.h"
#include "owners.h"
#include "path.h"
#include "pathcache.h"
#include "sysnr.h"
#include "tune.h"

#ifndef RENAME_EXCHANGE
# define RENAME_EXCHANGE 2
#endif

#define want(what, got, wanted) do {                                            \
	long got_ = (got), wanted_ = (wanted);                                  \
	if (got_ != wanted_) fprintf(stderr, "%s: %ld, wanted %ld\n", what, got_, wanted_); \
	test_int_eq(got_, wanted_);                                             \
} while (0)

static TestCtx *g_ctx;     /* for what runs inside a call */
static char     g_a[4300], g_b[4300];
static uint32_t g_tune;    /* as it was before the test */

static void host(char *out, size_t cap, const th_view *v, const char *guest) { snprintf(out, cap, "%s%s", v->root, guest); }

static int there(const th_view *v, const char *guest)
{
	char p[4300];
	struct stat st;
	host(p, sizeof p, v, guest);
	return lstat(p, &st) == 0;
}

static void fill(TestCtx *test_ctx, th_view *v)
{
	char p[4300];
	const char *dirs[] = { "/tmp/a/empty", "/tmp/b/empty" }, *files[] = { "/tmp/a/keep", "/tmp/b/keep" };
	for (int i = 0; i < 2; i++) {
		host(p, sizeof p, v, dirs[i]);
		test_true(rh_mkdir_p(p, 0755));
		host(p, sizeof p, v, files[i]);
		test_true(rh_write_text(p, "x\n"));
	}
	host(g_a, sizeof g_a, v, "/tmp/a");
	host(g_b, sizeof g_b, v, "/tmp/b");
}

static void setup(TestCtx *test_ctx, th_view *v, const char *tag, char *store, size_t cap, int cache)
{
	g_ctx = test_ctx;
	th_setup(v, tag);
	fill(test_ctx, v);
	snprintf(store, cap, "%s-store", v->root);
	if (cache) tawcroot_pathcache_init(store);
	g_tune = tawcroot_tune;
	tawcroot_tune |= TAWC_TUNE_FD_DELETE;
}

static void teardown(TestCtx *test_ctx, th_view *v, const char *store)
{
	char p[4400];
	tawcroot_test_raw_hook = NULL;
	tawcroot_tune = g_tune;
	tawcroot_pathcache_init(NULL);
	snprintf(p, sizeof p, "%s-pathcache", store);
	unlink(p);
	th_teardown(v);
}

/* Somebody outside: the layer never hears of it. The libc call, not th_sys. */
static void exchange_outside(void) { syscall(SYS_renameat2, AT_FDCWD, g_a, AT_FDCWD, g_b, RENAME_EXCHANGE); }
/* A program in the guest: through the layer, which writes down that these two names have changed. */
static void exchange_inside(void)
{
	TestCtx *test_ctx = g_ctx;
	th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/tmp/a", AT_FDCWD, "/tmp/b", RENAME_EXCHANGE, 0);
}

/* Exchanges the names once, right before the host is asked to delete. */
static void (*g_exchange)(void);
static int g_calls;
static bool in_the_call(long nr, const long args[6], long *ret)
{
	(void)args; (void)ret;
	if (nr != TAWC_SYS_unlinkat || g_calls++) return false;
	tawcroot_test_raw_hook = NULL;
	g_exchange();
	tawcroot_test_raw_hook = in_the_call;
	return false;
}

/* What lies in the folder that was a when it was opened, and in the other one. */
static int in_a(int fd, const char *name) { return faccessat(fd, name, F_OK, 0) == 0; }

static int open_a(TestCtx *test_ctx, const char *guest, int flags)
{
	struct stat st;
	long a = th_sys(TAWC_SYS_openat, AT_FDCWD, guest, flags | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0, 0);
	test_true(a >= 0);
	/* as one does it who clears a folder: he looks at what is in it, and the layer remembers where it is */
	want("a look", th_sys(TAWC_SYS_fstatat, a, "keep", &st, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
	want("and one more", th_sys(TAWC_SYS_fstatat, a, "empty", &st, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
	return (int)a;
}

/* Deletes a's file or a's folder by the open a; `how` runs before the call, or once inside it. */
static void delete_one(TestCtx *test_ctx, int a, int folder, int during, void (*how)(void))
{
	if (during) { g_exchange = how; g_calls = 0; tawcroot_test_raw_hook = in_the_call; } else how();
	want(folder ? "the folder goes" : "the file goes", th_sys(TAWC_SYS_unlinkat, a, folder ? "empty" : "keep", folder ? AT_REMOVEDIR : 0, 0, 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
	if (during) test_true(g_calls >= 1);
}

static void only_a(TestCtx *test_ctx, int a, int b, int folder)
{
	want("a's own is gone", in_a(a, folder ? "empty" : "keep"), 0);
	want("a's other one is there", in_a(a, folder ? "keep" : "empty"), 1);
	want("b's file is there", in_a(b, "keep"), 1);
	want("b's folder is there", in_a(b, "empty"), 1);
}

static void exchanged(TestCtx *test_ctx, const char *tag, int cache, int during, void (*how)(void))
{
	for (int folder = 0; folder < 2; folder++) {
		th_view v;
		char store[4300];
		setup(test_ctx, &v, tag, store, sizeof store, cache);
		int b = open(g_b, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/a", O_RDONLY);
		delete_one(test_ctx, a, folder, during, how);
		only_a(test_ctx, a, b, folder);
		close(b);
		close(a);
		teardown(test_ctx, &v, store);
	}
}

test(fd_delete_exchanged_before_by_somebody_outside)         { exchanged(test_ctx, "fdd-bo", 1, 0, exchange_outside); }
test(fd_delete_exchanged_before_by_somebody_outside_nocache) { exchanged(test_ctx, "fdd-bon", 0, 0, exchange_outside); }
test(fd_delete_exchanged_before_by_a_guest_program)          { exchanged(test_ctx, "fdd-bi", 1, 0, exchange_inside); }
test(fd_delete_exchanged_during_by_somebody_outside)         { exchanged(test_ctx, "fdd-do", 1, 1, exchange_outside); }
test(fd_delete_exchanged_during_by_a_guest_program)          { exchanged(test_ctx, "fdd-di", 1, 1, exchange_inside); }

/* a is moved away and b takes its name. */
static char g_moved[4300];
static void move_away(void) { rename(g_a, g_moved); rename(g_b, g_a); }
test(fd_delete_folder_moved_away)
{
	for (int during = 0; during < 2; during++) {
		th_view v;
		char store[4300];
		setup(test_ctx, &v, "fdd-moved", store, sizeof store, 1);
		host(g_moved, sizeof g_moved, &v, "/tmp/moved");
		int b = open(g_b, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/a", O_RDONLY);
		delete_one(test_ctx, a, 0, during, move_away);
		only_a(test_ctx, a, b, 0);
		close(b);
		close(a);
		teardown(test_ctx, &v, store);
	}
}

/* /tmp/way/a is open; then a link is in the place of /tmp/way, and at its end lies another folder a. */
static char g_way[4300], g_way2[4300];
static void link_on_the_way(void) { rename(g_way, g_way2); (void)!symlink("elsewhere", g_way); }
test(fd_delete_a_link_on_the_way)
{
	for (int during = 0; during < 2; during++) {
		th_view v;
		char store[4300], p[4300], q[4300];
		setup(test_ctx, &v, "fdd-link", store, sizeof store, 1);
		host(g_way, sizeof g_way, &v, "/tmp/way");
		host(g_way2, sizeof g_way2, &v, "/tmp/way2");
		host(p, sizeof p, &v, "/tmp/elsewhere");
		test_int_eq(mkdir(g_way, 0755), 0);
		test_int_eq(mkdir(p, 0755), 0);
		host(p, sizeof p, &v, "/tmp/way/a");
		host(q, sizeof q, &v, "/tmp/elsewhere/a");
		test_int_eq(rename(g_a, p), 0);
		test_int_eq(rename(g_b, q), 0);
		int b = open(q, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/way/a", O_RDONLY);
		delete_one(test_ctx, a, 0, during, link_on_the_way);
		only_a(test_ctx, a, b, 0);
		close(b);
		close(a);
		teardown(test_ctx, &v, store);
	}
}

/* A folder that is closed even for its owner. Root is not stopped by that; the runtime opens it for a moment, and it has to be the right
 * one, also behind an O_PATH descriptor, and closed again afterwards. */
static void nobody(void) { }
test(fd_delete_in_a_closed_folder)
{
	for (int i = 0; i < 8; i++) {
		th_view v;
		char store[4300];
		struct stat st;
		int folder = i & 1, by_path_fd = i & 2, how = i & 4;
		setup(test_ctx, &v, "fdd-closed", store, sizeof store, 1);
		int b = open(g_b, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/a", by_path_fd ? O_PATH : O_RDONLY);
		test_int_eq(chmod(g_a, 0), 0);
		tawcroot_identity_reset();
		delete_one(test_ctx, a, folder, 1, how ? exchange_outside : nobody);
		test_int_eq(fstat(a, &st), 0);
		want("a is closed again", st.st_mode & 07777, 0);
		test_int_eq(fstat(b, &st), 0);
		want("b is as it was", st.st_mode & 07777, 0755);
		test_int_eq(chmod(how ? g_b : g_a, 0755), 0);
		only_a(test_ctx, a, b, folder);
		close(b);
		close(a);
		teardown(test_ctx, &v, store);
	}
}

/* The same, and while the call runs another thread closes the number and has b open under it. b keeps its mode: a was opened, not b. */
static int g_number, g_other;
static bool given_away(long nr, const long args[6], long *ret)
{
	struct stat st;
	if (nr != TAWC_SYS_unlinkat || fstat(g_number, &st) || !(st.st_mode & S_IWUSR)) return false;   /* not opened yet */
	tawcroot_test_raw_hook = NULL;
	*ret = unlinkat((int)args[0], (const char *)args[1], (int)args[2]) ? -errno : 0;
	dup2(g_other, g_number);
	g_calls++;
	return true;
}
test(fd_delete_the_number_is_given_away)
{
	th_view v;
	char store[4300];
	struct stat st;
	setup(test_ctx, &v, "fdd-number", store, sizeof store, 1);
	int b = open(g_b, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/a", O_RDONLY);
	test_int_eq(chmod(g_a, 0), 0);
	test_int_eq(chmod(g_b, 0751), 0);
	tawcroot_identity_reset();
	g_number = a; g_other = b; g_calls = 0;
	tawcroot_test_raw_hook = given_away;
	want("a's file goes", th_sys(TAWC_SYS_unlinkat, a, "keep", 0, 0, 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
	want("the number was given away", g_calls, 1);
	test_int_eq(fstat(b, &st), 0);
	want("b has its own mode", st.st_mode & 07777, 0751);
	test_int_eq(chmod(g_a, 0755), 0);
	want("a's file is gone", there(&v, "/tmp/a/keep"), 0);
	want("b's file is there", there(&v, "/tmp/b/keep"), 1);
	close(b);
	close(a);
	teardown(test_ctx, &v, store);
}

/* Whoever clears a tree opens the folders in it one by one, each by its name in the open one above it. That has to be the folder in the open
 * one too, or all that is said here holds for the first level only. The way for reading does it, with the switch and without it. */
static bool in_the_open(long nr, const long args[6], long *ret)
{
	(void)args; (void)ret;
	if (nr != TAWC_SYS_openat || g_calls++) return false;
	tawcroot_test_raw_hook = NULL;
	g_exchange();
	return false;
}
test(fd_delete_a_folder_inside)
{
	for (int i = 0; i < 16; i++) {
		th_view v;
		char store[4300], p[4300], q[4300];
		struct stat own, st;
		int during = i & 1, inside = i & 2, on = i & 4;
		setup(test_ctx, &v, "fdd-inside", store, sizeof store, i & 8);
		if (!on) tawcroot_tune &= ~TAWC_TUNE_FD_DELETE;
		host(p, sizeof p, &v, "/tmp/a/empty/in");
		host(q, sizeof q, &v, "/tmp/b/empty/in");
		test_true(rh_write_text(p, "x\n"));
		test_true(rh_write_text(q, "x\n"));
		int b = open(g_b, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/a", O_RDONLY);
		test_int_eq(fstatat(a, "empty", &own, AT_SYMLINK_NOFOLLOW), 0);
		void (*how)(void) = inside ? exchange_inside : exchange_outside;
		if (during) { g_exchange = how; g_calls = 0; tawcroot_test_raw_hook = in_the_open; } else how();
		long s = th_sys(TAWC_SYS_openat, a, "empty", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0, 0);
		tawcroot_test_raw_hook = NULL;
		test_true(s >= 0);
		if (during) test_true(g_calls >= 1);
		test_int_eq(fstat((int)s, &st), 0);
		want("the folder in a", st.st_ino == own.st_ino && st.st_dev == own.st_dev, 1);
		if (on) {
			want("what lies in it goes", th_sys(TAWC_SYS_unlinkat, s, "in", 0, 0, 0, 0), 0);
			want("a's is gone", in_a(a, "empty/in"), 0);
			want("b's is there", in_a(b, "empty/in"), 1);
		}
		close((int)s);
		close(b);
		close(a);
		teardown(test_ctx, &v, store);
	}
}

/* ---- what is beside the delete ------------------------------------------ */

static void second_name(TestCtx *test_ctx, const char *path, const char *name);
static bool no_linkat(long nr, const long a[6], long *ret)
{
	(void)a;
	if (nr != TAWC_SYS_linkat) return false;
	*ret = TAWC_EPERM;   /* as Android's kernel answers apps */
	return true;
}
static void second_name(TestCtx *test_ctx, const char *path, const char *name)
{
	tawcroot_test_raw_hook = no_linkat;
	want("a second name", th_sys(TAWC_SYS_linkat, AT_FDCWD, path, AT_FDCWD, name, 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
}
static long names(TestCtx *test_ctx, const char *path)
{
	struct stat st;
	long rv = th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, AT_SYMLINK_NOFOLLOW, 0, 0);
	return rv ? rv : (long)st.st_nlink;
}

/* Each file has a second name elsewhere. One name of a's goes, and the count of a's goes down, not that of b's. */
test(fd_delete_one_of_two_names)
{
	for (int inside = 0; inside < 2; inside++) {
		th_view v;
		char store[4300];
		setup(test_ctx, &v, "fdd-names", store, sizeof store, 1);
		store_setup(&v);
		second_name(test_ctx, "/tmp/a/keep", "/tmp/second-of-a");
		second_name(test_ctx, "/tmp/b/keep", "/tmp/second-of-b");
		want("a's has two names", names(test_ctx, "/tmp/second-of-a"), 2);
		int a = open_a(test_ctx, "/tmp/a", O_RDONLY);
		delete_one(test_ctx, a, 0, 1, inside ? exchange_inside : exchange_outside);
		want("a's has one name", names(test_ctx, "/tmp/second-of-a"), 1);
		want("b's has two", names(test_ctx, "/tmp/second-of-b"), 2);
		want("a's own name is gone", th_sys(TAWC_SYS_faccessat, a, "keep", F_OK, 0, 0, 0), TAWC_ENOENT);
		close(a);
		store_teardown();
		teardown(test_ctx, &v, store);
	}
}

/* Whose the table says an inode is; 0 = nobody's. */
static uint32_t entry(const struct stat *was)
{
	struct stat st = *was;
	st.st_uid = 0;
	tawcroot_owners_stat(&st);
	return st.st_uid;
}

enum { APP = 1210073, OTHER = 1010073 };
/* The runtime holds the file while it is deleted, to see whether it is the last name. That has to be the same file: exchanged before the
 * call it would hold b's, which stays, and the entry of a's would wait for the next file with that number. */
test(fd_delete_the_entry_of_the_owner_goes_with_it)
{
	for (int i = 0; i < 4; i++) {
		int folder = i & 1, during = i >> 1;
		th_view v;
		char store[4300];
		struct stat of_a, of_b;
		setup(test_ctx, &v, "fdd-owner", store, sizeof store, 1);
		store_setup(&v);
		test_int_eq(tawcroot_owners_setup(), 0);
		tawcroot_identity_reset();
		const char *name = folder ? "empty" : "keep";
		int b = open(g_b, O_RDONLY | O_DIRECTORY | O_CLOEXEC), a = open_a(test_ctx, "/tmp/a", O_RDONLY);
		test_int_eq(fstatat(a, name, &of_a, AT_SYMLINK_NOFOLLOW), 0);
		test_int_eq(fstatat(b, name, &of_b, AT_SYMLINK_NOFOLLOW), 0);
		want("a's gets its owner", th_sys(TAWC_SYS_fchownat, AT_FDCWD, folder ? "/tmp/a/empty" : "/tmp/a/keep", APP, APP, 0, 0), 0);
		want("b's gets its owner", th_sys(TAWC_SYS_fchownat, AT_FDCWD, folder ? "/tmp/b/empty" : "/tmp/b/keep", OTHER, OTHER, 0, 0), 0);
		want("a's has an entry", entry(&of_a), APP);
		delete_one(test_ctx, a, folder, during, exchange_outside);
		only_a(test_ctx, a, b, folder);
		want("a's entry is gone", entry(&of_a), 0);
		want("b's entry is there", entry(&of_b), OTHER);
		close(b);
		close(a);
		tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
		store_teardown();
		teardown(test_ctx, &v, store);
	}
}

/* A program of the guest reads the first line of `path`. */
static void first_line(TestCtx *test_ctx, const char *path, char *out, size_t cap)
{
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0, 0, 0);
	snprintf(out, cap, "error %ld", fd);
	if (fd < 0) return;
	ssize_t n = read((int)fd, out, cap - 1);
	out[n > 0 ? n : 0] = 0;
	close((int)fd);
}

/* The path cache knows of a name that it is no link. Then that file is deleted, and a link gets the name. Whoever opens it now has to
 * come where the link leads in the guest; with the old knowledge the host would follow it, in its own root.
 * `inside`: the names are exchanged while the delete runs, and somebody has already looked at a's file under its new name. */
static void look_at_the_new_name(void)
{
	TestCtx *test_ctx = g_ctx;
	char line[64];
	exchange_inside();
	first_line(test_ctx, "/tmp/b/keep", line, sizeof line);
	test_str_eq(line, "x\n");
}
test(fd_delete_and_then_a_link_of_that_name)
{
	for (int inside = 0; inside < 2; inside++) {
		th_view v;
		char store[4300], line[64];
		const char *name = inside ? "/tmp/b/keep" : "/tmp/a/keep";
		setup(test_ctx, &v, "fdd-then", store, sizeof store, 1);
		int a = open_a(test_ctx, "/tmp/a", O_RDONLY);
		first_line(test_ctx, "/tmp/a/keep", line, sizeof line);
		test_str_eq(line, "x\n");
		delete_one(test_ctx, a, 0, 1, inside ? look_at_the_new_name : nobody);
		want("a link of that name", th_sys(TAWC_SYS_symlinkat, "/etc/probe", AT_FDCWD, name, 0, 0, 0), 0);
		first_line(test_ctx, name, line, sizeof line);
		if (strcmp(line, "from-rootfs\n")) fprintf(stderr, "the link leads to: %s\n", line);
		test_str_eq(line, "from-rootfs\n");
		close(a);
		teardown(test_ctx, &v, store);
	}
}

/* ---- as without the switch ---------------------------------------------- */

static int g_unlink_fd;
static bool note_fd(long nr, const long args[6], long *ret)
{
	(void)ret;
	if (nr == TAWC_SYS_unlinkat) g_unlink_fd = (int)args[0];
	return false;
}

#define AP "/data/app/~~x==/com.a-y=="
test(fd_delete_the_rules_as_before)
{
	enum { ROOT, AN_APP };
	const struct { const char *what, *folder, *name; int flags, who; long wanted; const char *left; int handle; } rows[] = {
		{ "a file",                     "/etc", "probe",      0,            ROOT,   0,              NULL, 1 },
		{ "a folder",                   "/etc", "sub",        AT_REMOVEDIR, ROOT,   0,              NULL, 1 },
		{ "a folder as a file",         "/etc", "sub",        0,            ROOT,   TAWC_EISDIR,    "/etc/sub", 1 },
		{ "a file as a folder",         "/etc", "probe",      AT_REMOVEDIR, ROOT,   TAWC_ENOTDIR,   "/etc/probe", 1 },
		{ "a folder with something in it", "/tmp", "a",       AT_REMOVEDIR, ROOT,   TAWC_ENOTEMPTY, "/tmp/a/keep", 1 },
		{ "nothing of that name",       "/etc", "none",       0,            ROOT,   TAWC_ENOENT,    NULL, 1 },
		{ "no name",                    "/etc", "",           0,            ROOT,   TAWC_ENOENT,    NULL, -1 },
		{ "a name with a slash",        "/etc", "sub/",       AT_REMOVEDIR, ROOT,   0,              NULL, 0 },
		{ "a name in a folder",         "/tmp", "a/keep",     0,            ROOT,   0,              NULL, 0 },
		{ "the folder above",           "/tmp/a", "..",       AT_REMOVEDIR, ROOT,   TAWC_ENOTEMPTY, "/tmp/a/keep", 0 },
		{ "the folder itself",          "/tmp/a", ".",        AT_REMOVEDIR, ROOT,   TAWC_ENOTEMPTY, "/tmp/a/keep", 0 },
		{ "a whole path",               "/etc", "/tmp/a/keep", 0,           ROOT,   0,              NULL, 0 },
		{ "in a read-only place",       "/ro",  "probe.txt",  0,            ROOT,   TAWC_EROFS,     "/ro/probe.txt", -1 },
		{ "what a folder is mounted on", "/tmp", "mnt",       AT_REMOVEDIR, ROOT,   TAWC_EBUSY,     "/tmp/mnt", -1 },
		{ "below a mount",              "/tmp/mnt", "probe.txt", 0,         ROOT,   0,              NULL, 0 },
		{ "a program, by an app",       AP,     "base.apk",   0,            AN_APP, TAWC_EACCES,    AP "/base.apk", -1 },
		{ "a program, by root",         AP,     "base.apk",   0,            ROOT,   0,              NULL, 1 },
		{ "an app's own file",          "/tmp/a", "keep",     0,            AN_APP, 0,              NULL, 0 },
		{ "a link, not what it leads to", "/tmp", "to-a-file", 0,           ROOT,   0,              "/tmp/a/keep", 1 },
		{ "a link to a folder",         "/tmp", "to-a",       0,            ROOT,   0,              "/tmp/a/keep", 1 },
		{ "a link as a folder",         "/tmp", "to-a",       AT_REMOVEDIR, ROOT,   TAWC_ENOTDIR,   "/tmp/a/keep", 1 },
	};
	for (size_t i = 0; i < sizeof rows / sizeof *rows; i++)
		for (int on = 0; on < 2; on++) {
			th_view v;
			char store[4300], what[200];
			struct stat st;
			setup(test_ctx, &v, "fdd-rules", store, sizeof store, 1);
			store_setup(&v);
			test_int_eq(tawcroot_owners_setup(), 0);
			tawcroot_identity_reset();
			const char *dirs[] = { "/ro", "/tmp/mnt", "/data", "/data/app", "/data/app/~~x==", AP };
			for (size_t k = 0; k < sizeof dirs / sizeof *dirs; k++) test_int_eq(th_sys(TAWC_SYS_mkdirat, AT_FDCWD, dirs[k], 0755, 0, 0, 0), 0);
			long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, AP "/base.apk", O_WRONLY | O_CREAT, 0644, 0, 0);
			test_true(fd >= 0);
			close((int)fd);
			want("a link", th_sys(TAWC_SYS_symlinkat, "/tmp/a/keep", AT_FDCWD, "/tmp/to-a-file", 0, 0, 0), 0);
			want("another", th_sys(TAWC_SYS_symlinkat, "/tmp/a", AT_FDCWD, "/tmp/to-a", 0, 0, 0), 0);
			th_add_bind_ro(&v, "/ro");
			th_add_bind(&v, "/tmp/mnt");
			tawcroot_tune |= TAWC_TUNE_APPS_RO;
			if (!on) tawcroot_tune &= ~TAWC_TUNE_FD_DELETE;
			tawc_identity app = { .ruid = APP, .euid = APP, .suid = APP, .fsuid = APP, .rgid = APP, .egid = APP, .sgid = APP, .fsgid = APP,
					      .ngroups = 1, .groups = { APP } };
			if (rows[i].who == AN_APP) tawcroot_identity_load(&app);
			long dir = th_sys(TAWC_SYS_openat, AT_FDCWD, rows[i].folder, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
			test_true(dir >= 0);
			g_unlink_fd = -1;
			tawcroot_test_raw_hook = note_fd;
			snprintf(what, sizeof what, "%s, switch %s", rows[i].what, on ? "on" : "off");
			want(what, th_sys(TAWC_SYS_unlinkat, dir, rows[i].name, rows[i].flags, 0, 0, 0), rows[i].wanted);
			tawcroot_test_raw_hook = NULL;
			if (rows[i].handle >= 0) {
				snprintf(what, sizeof what, "%s, switch %s: the host is asked with the open folder", rows[i].what, on ? "on" : "off");
				want(what, g_unlink_fd == (int)dir, on && rows[i].handle);
			}
			tawcroot_identity_reset();
			if (rows[i].wanted == 0) {
				char gone[300];
				snprintf(gone, sizeof gone, "%s%s%s", rows[i].name[0] == '/' ? "" : rows[i].folder, rows[i].name[0] == '/' ? "" : "/", rows[i].name);
				snprintf(what, sizeof what, "%s, switch %s: it is gone", rows[i].what, on ? "on" : "off");
				want(what, th_sys(TAWC_SYS_fstatat, AT_FDCWD, gone, &st, AT_SYMLINK_NOFOLLOW, 0, 0), TAWC_ENOENT);
			}
			if (rows[i].left) {
				snprintf(what, sizeof what, "%s, switch %s: it is still there", rows[i].what, on ? "on" : "off");
				want(what, th_sys(TAWC_SYS_fstatat, AT_FDCWD, rows[i].left, &st, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
			}
			close((int)dir);
			tawcroot_tune &= ~TAWC_TUNE_APPS_RO;
			tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
			store_teardown();
			teardown(test_ctx, &v, store);
		}
}

/* What is no handle stays none. */
test(fd_delete_without_a_handle)
{
	th_view v;
	char store[4300];
	setup(test_ctx, &v, "fdd-none", store, sizeof store, 1);
	want("a number nobody has open", th_sys(TAWC_SYS_unlinkat, 900, "keep", 0, 0, 0, 0), TAWC_EBADF);
	want("the runtime's own", th_sys(TAWC_SYS_unlinkat, tawcroot_rootfs_fd, "etc", AT_REMOVEDIR, 0, 0, 0), TAWC_EBADF);
	want("a file", there(&v, "/tmp/a/keep"), 1);
	int f = open(g_a, O_RDONLY | O_CLOEXEC);
	char p[4400];
	snprintf(p, sizeof p, "%s/keep", g_a);
	int k = open(p, O_RDONLY | O_CLOEXEC);
	want("a file is no folder", th_sys(TAWC_SYS_unlinkat, k, "keep", 0, 0, 0, 0), TAWC_ENOTDIR);
	close(k);
	close(f);
	teardown(test_ctx, &v, store);
}

/* A handle from outside the guest's root: the layer has never made a path of it, the host is asked with it as it is. */
test(fd_delete_from_outside_the_root)
{
	for (int on = 0; on < 2; on++) {
		th_view v;
		char store[4300], out[4400], p[4500];
		struct stat st;
		setup(test_ctx, &v, "fdd-out", store, sizeof store, 1);
		if (!on) tawcroot_tune &= ~TAWC_TUNE_FD_DELETE;
		snprintf(out, sizeof out, "%s-outside", v.root);
		snprintf(p, sizeof p, "%s/keep", out);
		test_true(rh_mkdir_p(out, 0755));
		test_true(rh_write_text(p, "x\n"));
		int dir = open(out, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		test_true(dir >= 0);
		want("its file", th_sys(TAWC_SYS_unlinkat, dir, "keep", 0, 0, 0, 0), 0);
		want("is gone", lstat(p, &st), -1);
		want("a's is there", there(&v, "/tmp/a/keep"), 1);
		close(dir);
		rmdir(out);
		teardown(test_ctx, &v, store);
	}
}
