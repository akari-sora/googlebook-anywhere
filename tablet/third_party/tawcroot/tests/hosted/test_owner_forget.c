/* The entry of a file's owner goes with the file, also where the runtime removes it itself: the folders of a control group, what
 * the start before left of them, and the object behind the last name of an emulated hard link. And it goes while the file is held:
 * somebody who makes a file in the same moment keeps his. */

#include <cleat/test.h>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "hosted.h"
#include "linkstore_fixture.h"
#include "../integration/rootfs_helpers.h"

#include "cgroup.h"
#include "errno_neg.h"
#include "identity.h"
#include "namespace.h"
#include "owners.h"
#include "path.h"
#include "sysnr.h"
#include "tune.h"

enum { APP = 1210073, OTHER = 1210074, NEW = 24 };
#define CG "/sys/fs/cgroup"

#define want(what, got, wanted) do {                                            \
	long got_ = (got), wanted_ = (wanted);                                  \
	if (got_ != wanted_) fprintf(stderr, "%s: %ld, wanted %ld\n", what, got_, wanted_); \
	test_int_eq(got_, wanted_);                                             \
} while (0)

static TestCtx *g_ctx;   /* for what runs inside a call */

static void as(uint32_t uid)
{
	tawc_identity id = { .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid, .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
			     .ngroups = 1, .groups = { uid } };
	tawcroot_identity_load(&id);
}

static void setup(TestCtx *test_ctx, th_view *v, const char *tag, int on)
{
	g_ctx = test_ctx;
	th_setup(v, tag);
	store_setup(v);
	if (on) tawcroot_tune |= TAWC_TUNE_OWNERS_GONE;
	else tawcroot_tune &= ~TAWC_TUNE_OWNERS_GONE;
	test_int_eq(tawcroot_owners_setup(), 0);
	tawcroot_identity_reset();
	test_int_eq(th_sys(TAWC_SYS_mkdirat, AT_FDCWD, "/w", 0777, 0, 0, 0), 0);
}

static void teardown(TestCtx *test_ctx, th_view *v)
{
	tawcroot_test_raw_hook = NULL;
	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~(TAWC_NS_OWNERS | TAWC_NS_CGROUP);
	tawcroot_tune &= ~TAWC_TUNE_OWNERS_GONE;
	store_teardown();
	th_teardown(v);
}

/* Whose the table says an inode is; 0 = nobody's. */
static uint32_t entry(const struct stat *was)
{
	struct stat st = *was;
	st.st_uid = 0;
	tawcroot_owners_stat(&st);
	return st.st_uid;
}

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

/* A second name of a file, emulated as on Android, where the host refuses link(2). */
static bool no_linkat(long nr, const long a[6], long *ret)
{
	(void)a;
	if (nr != TAWC_SYS_linkat) return false;
	*ret = TAWC_EPERM;
	return true;
}

static void second_name(TestCtx *test_ctx, const char *path, const char *name)
{
	tawcroot_test_raw_hook = no_linkat;
	want("a second name", th_sys(TAWC_SYS_linkat, AT_FDCWD, path, AT_FDCWD, name, 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
}

/* ---- the entry goes, and with the switch off it stays as before ---------- */

#define give(name, st) give_impl(test_ctx, (name), (st))
static void give_impl(TestCtx *test_ctx, const char *name, struct stat *st)
{
	char host[4500];
	snprintf(host, sizeof host, "%s/cgroup/%s", g_store, name);
	char guest[200];
	snprintf(guest, sizeof guest, CG "/%s", name);
	want(guest, th_sys(TAWC_SYS_fchownat, AT_FDCWD, guest, APP, APP, 0, 0), 0);
	test_int_eq(lstat(host, st), 0);
	want(name, (long)entry(st), APP);
}

static void control_group(TestCtx *test_ctx, int on)
{
	th_view v;
	struct stat st[4];
	const char *names[] = { "uid_1210073", "uid_1210073/pid_7", "uid_1210073/pid_7/cgroup.procs", "uid_1210073/pid_7/cgroup.freeze" };
	setup(test_ctx, &v, on ? "forget-cg" : "forget-cg0", on);
	test_int_eq(tawcroot_cgroup_setup(), 0);
	for (int again = 0; again < 2; again++) {
		tawcroot_identity_reset();
		test_int_eq(th_sys(TAWC_SYS_mkdirat, AT_FDCWD, CG "/uid_1210073", 0755, 0, 0, 0), 0);
		test_int_eq(th_sys(TAWC_SYS_mkdirat, AT_FDCWD, CG "/uid_1210073/pid_7", 0755, 0, 0, 0), 0);
		for (int i = 0; i < 4; i++) give(names[i], &st[i]);
		if (!again) {
			/* as Android does it when the process has ended */
			test_int_eq(th_sys(TAWC_SYS_unlinkat, AT_FDCWD, CG "/uid_1210073/pid_7", AT_REMOVEDIR, 0, 0, 0), 0);
			test_int_eq(th_sys(TAWC_SYS_unlinkat, AT_FDCWD, CG "/uid_1210073", AT_REMOVEDIR, 0, 0, 0), 0);
		} else {
			/* the next start finds them */
			tawcroot_n_binds = 0;
			test_int_eq(tawcroot_cgroup_setup(), 0);
		}
		for (int i = 0; i < 4; i++) want(names[i], (long)entry(&st[i]), on ? 0 : APP);
	}
	teardown(test_ctx, &v);
}

test(owner_forgotten_with_a_control_group) { control_group(test_ctx, 1); }
test(owner_forgotten_off_control_group_as_before) { control_group(test_ctx, 0); }

/* The last name goes by unlink, or by a rename onto it. */
static void last_name(TestCtx *test_ctx, int by_rename, int on)
{
	th_view v;
	struct stat st;
	char host[4500];
	setup(test_ctx, &v, by_rename ? "forget-lnr" : "forget-ln", on);
	as(APP);
	want("a file", make("/w/f"), 0);
	snprintf(host, sizeof host, "%s/w/f", v.root);
	test_int_eq(lstat(host, &st), 0);
	want("has an owner", (long)entry(&st), APP);
	second_name(test_ctx, "/w/f", "/w/l");
	want("both names go to one file", (long)entry(&st), APP);
	want("one name goes", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/f", 0, 0, 0, 0), 0);
	want("the entry stays with the other", owner("/w/l"), APP);
	if (by_rename) {
		as(OTHER);
		want("another app's file", make("/w/g"), 0);
		want("takes the last name", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/w/g", AT_FDCWD, "/w/l", 0, 0), 0);
		want("and keeps its owner", owner("/w/l"), OTHER);
	} else {
		want("the last one", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/l", 0, 0, 0, 0), 0);
	}
	want("the entry of the file that is gone", (long)entry(&st), on ? 0 : APP);
	teardown(test_ctx, &v);
}

test(owner_forgotten_with_the_last_hard_link) { last_name(test_ctx, 0, 1); }
test(owner_forgotten_with_a_rename_onto_the_last_hard_link) { last_name(test_ctx, 1, 1); }
test(owner_forgotten_off_hard_link_as_before) { last_name(test_ctx, 0, 0); last_name(test_ctx, 1, 0); }

/* ---- the number is used again in the same moment ------------------------- */

static int g_in_groups, g_made, g_held;
static struct stat g_old;

/* Is the file still open somewhere, although its last name is gone? While it is, no file system gives its number to
 * another one, so this decides also where a freed number is not given out again at once. */
static int held(const struct stat *old)
{
	struct stat s;
	for (int fd = 3; fd < 1024; fd++)
		if (!fstat(fd, &s) && s.st_dev == old->st_dev && s.st_ino == old->st_ino && !s.st_nlink) return 1;
	return 0;
}

static bool others_make_files(long nr, const long a[6], long *ret)
{
	/* the call that takes the group's folder, or the object behind the names */
	if (nr != TAWC_SYS_unlinkat || g_made) return false;
	if (g_in_groups ? a[2] != AT_REMOVEDIR : (int)a[0] != tawcroot_store_link_fd) return false;
	*ret = syscall(nr, a[0], a[1], a[2], a[3], a[4], a[5]);
	g_held = held(&g_old);
	TestCtx *test_ctx = g_ctx;
	as(OTHER);
	char path[80];
	for (g_made = 0; g_made < NEW; g_made++) {
		snprintf(path, sizeof path, g_in_groups ? CG "/uid_1210073/new%d" : "/w/new%d", g_made);
		if (g_in_groups ? th_sys(TAWC_SYS_mkdirat, AT_FDCWD, path, 0755, 0, 0, 0) : make(path)) break;
	}
	as(APP);
	return true;
}

/* What lies behind a name on the host: a folder itself, or the object an emulated hard link leads to. */
static int stat_object(const char *host, struct stat *st)
{
	char token[80] = { 0 }, object[4600];
	const char *name;
	if (readlink(host, token, sizeof token - 1) <= 0) return lstat(host, st);
	if (!tawcroot_link_target_is_token(token, &name)) return -1;
	snprintf(object, sizeof object, "%s/link/%s", g_store, name);
	return lstat(object, st);
}

static void taken_away(TestCtx *test_ctx, int in_groups, const char *tag)
{
	th_view v;
	struct stat old, st;
	char path[80];
	int same = 0;
	setup(test_ctx, &v, tag, 1);
	if (in_groups) {
		test_int_eq(tawcroot_cgroup_setup(), 0);
		tawcroot_identity_reset();
		want("a group", th_sys(TAWC_SYS_mkdirat, AT_FDCWD, CG "/uid_1210073", 0755, 0, 0, 0), 0);
		as(APP);
		want("its process", th_sys(TAWC_SYS_mkdirat, AT_FDCWD, CG "/uid_1210073/pid_7", 0755, 0, 0, 0), 0);
	} else {
		as(APP);
		want("a file", make("/w/f"), 0);
		second_name(test_ctx, "/w/f", "/w/l");
		want("one name goes", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/f", 0, 0, 0, 0), 0);
	}
	const char *gone = in_groups ? CG "/uid_1210073/pid_7" : "/w/l";
	want("its number", th_sys(TAWC_SYS_fstatat, AT_FDCWD, gone, &old, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
	want("its owner", (long)old.st_uid, APP);
	struct stat host_old;
	char host[4600];
	if (in_groups) snprintf(host, sizeof host, "%s/cgroup/uid_1210073/pid_7", g_store);
	else snprintf(host, sizeof host, "%s/w/l", v.root);
	test_int_eq(stat_object(host, &host_old), 0);
	test_true(host_old.st_ino == old.st_ino);
	g_old = host_old;
	g_in_groups = in_groups;
	g_made = 0;
	g_held = -1;
	tawcroot_test_raw_hook = others_make_files;
	want("the call", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, gone, in_groups ? AT_REMOVEDIR : 0, 0, 0, 0), 0);
	tawcroot_test_raw_hook = NULL;
	want("the file is held until its entry is gone", g_held, 1);
	want("made meanwhile", g_made, NEW);
	for (int i = 0; i < g_made; i++) {
		snprintf(path, sizeof path, in_groups ? CG "/uid_1210073/new%d" : "/w/new%d", i);
		want(path, owner(path), OTHER);
		if (!th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, 0, 0, 0) && st.st_ino == old.st_ino) same++;
	}
	fprintf(stderr, "%s: %d of %d new ones have the old number\n", tag, same, g_made);
	want("the old number, while its file was not done with", same, 0);
	teardown(test_ctx, &v);
}

test(owner_forgotten_group_number_used_again) { taken_away(test_ctx, 1, "forget-cg-again"); }
test(owner_forgotten_link_number_used_again) { taken_away(test_ctx, 0, "forget-ln-again"); }

/* ---- the repair after a cut ---------------------------------------------- */

static int g_cut_at, g_seen;
static bool cut(long nr, const long a[6], long *ret)
{
	(void)nr; (void)a; (void)ret;
	if (++g_seen >= g_cut_at) _exit(9);
	return false;
}

/* The process ends before each call of the last unlink in turn. Where the file was still there, the repair takes it. A process
 * that was running all the time takes the entry too, at its next link call. A new process repairs before it has read its
 * switches and opened the table (supervisor.c), so there the entry stays, at most one for a cut. */
static void after_a_cut(TestCtx *test_ctx, int new_process)
{
	int repaired = 0, rc = 9;
	for (int k = 1; rc && k < 300; k++) {
		th_view v;
		struct stat st, now;
		char host[4600];
		setup(test_ctx, &v, new_process ? "forget-cut-new" : "forget-cut", 1);
		as(APP);
		want("a file", make("/w/f"), 0);
		snprintf(host, sizeof host, "%s/w/f", v.root);
		test_int_eq(lstat(host, &st), 0);
		second_name(test_ctx, "/w/f", "/w/l");
		want("one name goes", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/f", 0, 0, 0, 0), 0);
		char token[80] = { 0 }, object[4600];
		snprintf(host, sizeof host, "%s/w/l", v.root);
		const char *name;
		test_true(readlink(host, token, sizeof token - 1) > 0);
		test_true(tawcroot_link_target_is_token(token, &name));
		snprintf(object, sizeof object, "%s/link/%s", g_store, name);
		test_int_eq(lstat(object, &now), 0);
		test_true(now.st_ino == st.st_ino);

		pid_t pid = fork();
		test_true(pid >= 0);
		if (!pid) {
			g_cut_at = k;
			g_seen = 0;
			tawcroot_test_raw_hook = cut;
			_exit(th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/w/l", 0, 0, 0, 0) ? 7 : 0);
		}
		int how = 0;
		test_true(waitpid(pid, &how, 0) == pid && WIFEXITED(how));
		rc = WEXITSTATUS(how);
		test_true(rc == 0 || rc == 9);
		int there = !lstat(object, &now);
		if (new_process) {
			tawcroot_tune &= ~TAWC_TUNE_OWNERS_GONE;
			tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
			tawcroot_linkstore_configure(NULL);
			tawcroot_linkstore_configure(g_store);
			tawcroot_tune |= TAWC_TUNE_OWNERS_GONE;
			test_int_eq(tawcroot_owners_setup(), 0);
		} else {
			test_int_eq(tawcroot_linkstore_recover_now(), 0);
		}
		if (there && lstat(object, &now)) {
			repaired++;
			want("the entry, after the repair took the file", (long)entry(&st), new_process ? APP : 0);
		} else if (there) {
			want("the entry of a file that is still there", (long)entry(&st), APP);
		}
		teardown(test_ctx, &v);
	}
	test_int_eq(rc, 0);
	fprintf(stderr, "the repair took the file after %d of the cuts%s\n", repaired, new_process ? ", in a new process" : "");
	test_true(repaired > 0);
}

test(owner_forgotten_by_the_repair) { after_a_cut(test_ctx, 0); }
test(owner_left_by_the_repair_of_a_new_process) { after_a_cut(test_ctx, 1); }

/* ---- what the start script deleted, by its list ------------------------- */

static char g_list[4400];

static void write_list(TestCtx *test_ctx, const char *text)
{
	snprintf(g_list, sizeof g_list, "%s/owners.gone", g_store);
	FILE *f = fopen(g_list, "w");
	test_true(f != NULL);
	fputs(text, f);
	fclose(f);
}

static int g_locked;   /* the table was locked when the list went */
static long g_fails;    /* the call that fails: none, the one that removes the list, the one that makes it unusable */
static bool list_goes(long nr, const long a[6], long *ret)
{
	char path[4400];
	size_t n = (nr == TAWC_SYS_unlinkat || (nr == TAWC_SYS_openat && nr == g_fails)) && a[1] ? strlen((const char *)a[1]) : 0;
	if (nr == TAWC_SYS_pwrite64 && nr == g_fails && a[2] == 4) {
		*ret = TAWC_EIO;
		return true;
	}
	if (n < 12 || strcmp((const char *)a[1] + n - 12, "/owners.gone")) return false;
	snprintf(path, sizeof path, "%s/owners", g_store);
	int fd = open(path, O_RDWR);
	g_locked = fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK;
	if (fd >= 0) close(fd);
	*ret = TAWC_EIO;
	return nr == g_fails;
}

/* Files of an app in /w, two of them deleted by nobody of ours; then the next start. */
static void by_a_list(TestCtx *test_ctx, const char *what, int on, const char *form, long fails, int dropped, int stays)
{
	static const char *names[] = { "/w/a", "/w/b", "/w/c", "/w/dir" };
	th_view v;
	struct stat st[4], is;
	char host[4500], text[2000];
	int again = 0;
	setup(test_ctx, &v, "forget-list", on);
	as(APP);
	for (int i = 0; i < 4; i++) {
		want(names[i], i == 3 ? th_sys(TAWC_SYS_mkdirat, AT_FDCWD, names[i], 0700, 0, 0, 0) : make(names[i]), 0);
		snprintf(host, sizeof host, "%s%s", v.root, names[i]);
		test_int_eq(lstat(host, &st[i]), 0);
		want(names[i], (long)entry(&st[i]), APP);
	}
	/* only now: a number that is free is given to the next file at once, and /w/c would have one of the list */
	for (int i = 0; i < 4; i++) {
		snprintf(host, sizeof host, "%s%s", v.root, names[i]);
		if (i != 2) test_int_eq(i == 3 ? rmdir(host) : unlink(host), 0);
	}
	snprintf(text, sizeof text, form, (unsigned long)st[0].st_ino, (unsigned long)st[1].st_ino, (unsigned long)st[3].st_ino);
	write_list(test_ctx, text);
	g_locked = 0;
	g_fails = fails;
	tawcroot_test_raw_hook = list_goes;
	want(what, tawcroot_owners_setup(), 0);
	tawcroot_test_raw_hook = NULL;
	want("under the lock", g_locked, on);
	for (int i = 0; i < 4; i++) want(what, (long)entry(&st[i]), dropped && i != 2 ? 0 : APP);
	want("the list lies there", access(g_list, F_OK) == 0, stays);
	/* it counts once: whoever gets a number now keeps it */
	as(APP);
	for (int i = 0; i < NEW; i++) {
		snprintf(text, sizeof text, "/w/new%d", i);
		want(text, make(text), 0);
		test_int_eq(th_sys(TAWC_SYS_fstatat, AT_FDCWD, text, &is, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
		for (int k = 0; k < 4; k++) again += k != 2 && is.st_ino == st[k].st_ino;
	}
	want("the next session", tawcroot_owners_setup(), 0);
	for (int i = 0; i < NEW; i++) {
		snprintf(text, sizeof text, "/w/new%d", i);
		want(text, owner(text), APP);
	}
	fprintf(stderr, "%s: %d of %d new ones have a number of the list\n", what[0] && !strchr(what, '\n') ? what : "a list not whole", again, NEW);
	teardown(test_ctx, &v);
}

test(owner_forgotten_by_a_list) { by_a_list(test_ctx, "whole", 1, "%lu\n%lu\n%lu\nend\n", 0, 1, 0); }

test(owner_forgotten_by_a_long_list)
{
	/* longer than one read; the numbers of no file do nothing */
	char form[2000] = "%lu\n%lu\n";
	for (int i = 0; i < 100; i++) strcat(form, "1234567890\n");
	strcat(form, "%lu\nend\n");
	by_a_list(test_ctx, "long", 1, form, 0, 1, 0);
}

test(owner_stays_with_the_switch_off) { by_a_list(test_ctx, "switch off", 0, "%lu\n%lu\n%lu\nend\n", 0, 0, 1); }
test(owner_forgotten_once_by_a_list_that_stays) { by_a_list(test_ctx, "the list stays", 1, "%lu\n%lu\n%lu\nend\n", TAWC_SYS_unlinkat, 1, 1); }
test(owner_stays_when_the_list_stays_usable) { by_a_list(test_ctx, "not marked", 1, "%lu\n%lu\n%lu\nend\n", TAWC_SYS_pwrite64, 0, 0); }

test(owner_stays_when_the_list_cannot_be_read) { by_a_list(test_ctx, "not read", 1, "%lu\n%lu\n%lu\nend\n", TAWC_SYS_openat, 0, 0); }

test(owner_stays_when_the_list_is_not_whole)
{
	static const char *const forms[] = {
		"%lu\n%lu\n%lu\n", "%lu\n%lu\n%lu", "%lu\n%lu\n%lu\nend", "%lu\n%lu\n%luend\n", "%lu\n%lu\n%lu\nend\n1\n", "%lu\n%lu\n%lu\nend\nend\n",
		"%lu\n%lu\n\n%lu\nend\n", "%lu\n%lu\n%lu\n-1\nend\n", "%lu\n%lu\n%lu\n12345678901234567890\nend\n", "%lu\n%lu\n%lu x\nend\n", "end\n%lu\n%lu\n%lu\n", "",
	};
	for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) by_a_list(test_ctx, forms[i], 1, forms[i], 0, 0, 0);
	by_a_list(test_ctx, "none", 1, "end\n", 0, 0, 0);
}

/* ---- a file that gets its name later ------------------------------------- */

static int tmp_entries(int age)
{
	char dir[4400], path[4700];
	int n = 0;
	snprintf(dir, sizeof dir, "%s/tmp", g_store);
	DIR *d = opendir(dir);
	if (!d) return -1;
	for (struct dirent *e; (e = readdir(d));) {
		if (e->d_name[0] == '.') continue;
		n++;
		if (!age) continue;
		snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
		struct timespec old[2] = { { 1000, 0 }, { 1000, 0 } };
		(void)utimensat(AT_FDCWD, path, old, 0);
	}
	closedir(d);
	return n;
}

test(owner_records_unnamed_file)
{
	th_view v;
	struct stat st;
	setup(test_ctx, &v, "owner-tmpfile", 1);
	test_int_eq(tawcroot_path_add_bind("/proc", "/proc", 0), 0);
	as(APP);
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, "/w", O_TMPFILE | O_RDWR, 0600, 0, 0);
	test_true(fd >= 0);
	want("asked by the open file", th_sys(TAWC_SYS_fstat, fd, &st, 0, 0, 0, 0), 0);
	want("it has its owner", (long)st.st_uid, APP);
	want("it gets a name", th_sys(TAWC_SYS_linkat, fd, "", AT_FDCWD, "/w/named", AT_EMPTY_PATH, 0), 0);
	want("and keeps the owner", owner("/w/named"), APP);
	close((int)fd);

	/* one that never gets a name, a week later */
	fd = th_sys(TAWC_SYS_openat, AT_FDCWD, "/w", O_TMPFILE | O_RDWR, 0600, 0, 0);
	test_true(fd >= 0);
	test_int_eq(fstat((int)fd, &st), 0);
	want("has one too", (long)entry(&st), APP);
	close((int)fd);
	want("it lies there", tmp_entries(1), 1);
	tawcroot_linkstore_tmp_sweep();
	want("it is gone", tmp_entries(0), 0);
	want("and its entry", (long)entry(&st), 0);

	/* with the switch off nothing of this is written or removed */
	tawcroot_tune &= ~TAWC_TUNE_OWNERS_GONE;
	fd = th_sys(TAWC_SYS_openat, AT_FDCWD, "/w", O_TMPFILE | O_RDWR, 0600, 0, 0);
	test_true(fd >= 0);
	test_int_eq(fstat((int)fd, &st), 0);
	want("switch off: no entry", (long)entry(&st), 0);
	close((int)fd);
	teardown(test_ctx, &v);
}
