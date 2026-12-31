/* The folders of a user (owners.h, tawcroot_user_dir_ask; switch user_dirs): only root makes one, and what has the name already is there
 * for everybody. Without the switch nothing is refused. The lines the rule writes are read here, too. */

#include <cleat/test.h>

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "hosted.h"
#include "linkstore_fixture.h"
#include "../integration/rootfs_helpers.h"

#include "errno_neg.h"
#include "identity.h"
#include "linkstore.h"
#include "namespace.h"
#include "owners.h"
#include "path.h"
#include "sysnr.h"
#include "tune.h"

#define SYSTEM 1000u
#define APP 1010201u        /* user 10 */

static const char *const places[] = { "user", "user_de", "system_ce", "system_de", "misc_ce", "misc_de", "vendor_ce", "vendor_de" };
#define PLACES (sizeof places / sizeof *places)

static void as(uint32_t uid)
{
	tawc_identity id = { .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid, .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
			     .ngroups = 1, .groups = { uid } };
	tawcroot_identity_load(&id);
}

static int g_wrong;

/* One line for each wrong answer: a run without the rule has to show every one. */
#define want(what, got, wanted) do {                                            \
	long got_ = (got), wanted_ = (wanted);                                  \
	if (got_ != wanted_) fprintf(stderr, "%s: %ld, wanted %ld\n", what, got_, wanted_), g_wrong++; \
	test_int_eq(got_, wanted_);                                             \
} while (0)

#define try_mkdir(path) th_sys(TAWC_SYS_mkdirat, AT_FDCWD, (path), 0771, 0, 0, 0)

/* 1 when the guest's path has something at its end, without following a link there. */
#define there(path) there_impl(test_ctx, (path))
static long there_impl(TestCtx *test_ctx, const char *path)
{
	struct stat st;
	return !th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, AT_SYMLINK_NOFOLLOW, 0, 0);
}

static size_t lines(const char *with)
{
	char path[600], line[400];
	size_t n = 0;
	snprintf(path, sizeof path, "%s%s", g_store, TAWCROOT_USER_DIRS_LOG);
	FILE *f = fopen(path, "re");
	if (!f) return 0;
	while (fgets(line, sizeof line, f)) n += strstr(line, with) != NULL;
	fclose(f);
	return n;
}

static void no_lines(void)
{
	char path[600];
	snprintf(path, sizeof path, "%s%s", g_store, TAWCROOT_USER_DIRS_LOG);
	(void)unlink(path);
}

static void setup(TestCtx *test_ctx, th_view *v, const char *tag)
{
	th_setup(v, tag);
	snprintf(g_store, sizeof g_store, "%s/tawcroot", v->root);
	tawcroot_linkstore_configure(g_store);
	test_int_eq(tawcroot_owners_setup(), 0);
	tawcroot_identity_reset();
	const char *dirs[] = { "/data", "/data/x", "/data/system", "/data/system/users", "/data/data" };
	for (size_t i = 0; i < sizeof dirs / sizeof *dirs; i++) test_int_eq(try_mkdir(dirs[i]), 0);
	for (size_t i = 0; i < PLACES; i++) {
		char p[80];
		snprintf(p, sizeof p, "/data/%s", places[i]);
		test_int_eq(try_mkdir(p), 0);
	}
	tawcroot_tune |= TAWC_TUNE_USER_DIRS;
}

static void teardown(TestCtx *test_ctx, th_view *v)
{
	tawcroot_tune &= ~TAWC_TUNE_USER_DIRS;
	tawcroot_identity_reset();
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	store_teardown();
	th_teardown(v);
}

test(user_dirs_who_may_make_one)
{
	th_view v;
	setup(test_ctx, &v, "user-dirs-who");
	char p[80], what[160];
	for (size_t i = 0; i < PLACES; i++) {
		const uint32_t no[] = { SYSTEM, APP, 10123, 1001000, 2000 };
		snprintf(p, sizeof p, "/data/%s/12", places[i]);
		for (size_t k = 0; k < sizeof no / sizeof *no; k++) {
			as(no[k]);
			snprintf(what, sizeof what, "uid %u makes %s", no[k], p);
			want(what, try_mkdir(p), TAWC_EACCES);
			want("and nothing is there", there(p), 0);
		}
		as(0);
		snprintf(what, sizeof what, "root makes %s", p);
		want(what, try_mkdir(p), 0);
		/* What is there is there, for everybody. */
		want("again, root", try_mkdir(p), TAWC_EEXIST);
		as(SYSTEM);
		want("again, the system server", try_mkdir(p), TAWC_EEXIST);
		as(APP);
		want("again, an app", try_mkdir(p), TAWC_EEXIST);
	}
	/* The switch is off: today's answers. */
	tawcroot_tune &= ~TAWC_TUNE_USER_DIRS;
	as(SYSTEM);
	want("the system server, switch off", try_mkdir("/data/system_ce/13"), 0);
	want("it is there", there("/data/system_ce/13"), 1);
	teardown(test_ctx, &v);
}

test(user_dirs_only_these_names)
{
	th_view v;
	setup(test_ctx, &v, "user-dirs-names");
	as(SYSTEM);
	const char *free_[] = { "/data/x/12", "/data/12", "/data/system/12", "/data/system/users/12", "/data/data/12", "/data/system_ce/12a", "/data/system_ce/a12",
				"/data/system_ce/-1", "/data/system_ce/12 ", "/data/system_ce/.12" };
	for (size_t i = 0; i < sizeof free_ / sizeof *free_; i++) want(free_[i], try_mkdir(free_[i]), 0);
	/* Inside a user's folder everything is as it was. */
	as(0);
	want("root makes a user's folder", try_mkdir("/data/system_ce/10"), 0);
	as(SYSTEM);
	want("the system server makes one in it", try_mkdir("/data/system_ce/10/shortcut_service"), 0);
	want("and one with a number", try_mkdir("/data/system_ce/10/12"), 0);
	want("without the user's folder there is nothing to make it in", try_mkdir("/data/system_ce/12/shortcut_service"), TAWC_ENOENT);
	want("no line for any of these", (long)lines(""), 0);
	teardown(test_ctx, &v);
}

test(user_dirs_by_every_way_to_the_folder)
{
	th_view v;
	setup(test_ctx, &v, "user-dirs-ways");
	test_int_eq(th_sys(TAWC_SYS_symlinkat, "/data/system_ce", AT_FDCWD, "/data/x/ce", 0, 0, 0), 0);
	test_int_eq(th_sys(TAWC_SYS_symlinkat, "/nowhere", AT_FDCWD, "/data/system_ce/14", 0, 0, 0), 0);
	as(SYSTEM);
	want("through a link", try_mkdir("/data/x/ce/12"), TAWC_EACCES);
	want("through ..", try_mkdir("/data/x/../system_ce/12"), TAWC_EACCES);
	want("through .", try_mkdir("/data/./system_ce/./12"), TAWC_EACCES);
	want("with two slashes", try_mkdir("//data//system_ce//12"), TAWC_EACCES);
	want("with a slash at its end", try_mkdir("/data/system_ce/12/"), TAWC_EACCES);
	want("with zeros before it", try_mkdir("/data/system_ce/0012"), TAWC_EACCES);
	want("a number longer than any", try_mkdir("/data/system_ce/123456789012345678901234567890"), TAWC_EACCES);
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/system_ce", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
	test_true(fd >= 0);
	want("by a descriptor", th_sys(TAWC_SYS_mkdirat, fd, "12", 0771, 0, 0, 0), TAWC_EACCES);
	want("by a descriptor, with a slash", th_sys(TAWC_SYS_mkdirat, fd, "./12/", 0771, 0, 0, 0), TAWC_EACCES);
	want("by a descriptor, and up", th_sys(TAWC_SYS_mkdirat, fd, "../misc_ce/12", 0771, 0, 0, 0), TAWC_EACCES);
	close((int)fd);
	want("nothing came of it", there("/data/system_ce/12") + there("/data/system_ce/0012") + there("/data/misc_ce/12"), 0);
	/* A link has the name, wherever it leads. */
	want("a link to nowhere, the system server", try_mkdir("/data/system_ce/14"), TAWC_EEXIST);
	want("and with a slash", try_mkdir("/data/system_ce/14/"), TAWC_EEXIST);
	as(0);
	want("a link to nowhere, root", try_mkdir("/data/system_ce/14"), TAWC_EEXIST);
	want("root by a link", try_mkdir("/data/x/ce/12"), 0);
	teardown(test_ctx, &v);
}

/* A process writes only so many lines, and the tests above have used up those of this one: so this runs in a process of its own. */
static void what_is_written(TestCtx *test_ctx)
{
	th_view v;
	setup(test_ctx, &v, "user-dirs-lines");
	as(SYSTEM);
	for (int i = 0; i < 3; i++) want("refused", try_mkdir("/data/system_ce/12"), TAWC_EACCES);
	want("one line, though it was refused three times", (long)lines(" refused /data/system_ce/12 uid 1000 pid "), 1);
	want("refused elsewhere", try_mkdir("/data/user_de/12"), TAWC_EACCES);
	want("another folder has its own line", (long)lines(" refused /data/user_de/12 "), 1);

	/* Root and a user that Android knows: by its file, or by one of the two that stand in while it is replaced. */
	as(0);
	const char *known[] = { "/data/system/users/11.xml", "/data/system/users/12.xml.backup", "/data/system/users/13.xml.reservecopy" };
	const char *made[] = { "/data/system_ce/11", "/data/system_ce/12", "/data/system_ce/13", "/data/system_ce/0" };
	for (size_t i = 0; i < 3; i++) want(known[i], try_mkdir(known[i]), 0);
	for (size_t i = 0; i < 4; i++) want(made[i], try_mkdir(made[i]), 0);
	want("no line for users that are there, and none for user 0", (long)lines(" made-user"), 0);

	/* One that nobody has: root is let through, and that is written down. */
	want("root makes one for a user that is gone", try_mkdir("/data/system_ce/77"), 0);
	want("and there is a line", (long)lines(" made-user-gone /data/system_ce/77 uid 0 pid "), 1);

	/* A look that fails is not "gone", and it refuses nobody. */
	want("the folder of the users is away", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/data/system/users", AT_FDCWD, "/data/system/was", 0, 0), 0);
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/system/users", O_WRONLY | O_CREAT | O_CLOEXEC, 0600, 0, 0);
	want("a file in its place", fd >= 0, 1);
	close((int)fd);
	want("root, and nobody can say whether the user is there", try_mkdir("/data/system_ce/78"), 0);
	want("unknown is said", (long)lines(" made-user-unknown-20 /data/system_ce/78 "), 1);
	want("not gone", (long)lines(" made-user-gone /data/system_ce/78 "), 0);
	want("the file goes", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/data/system/users", 0, 0, 0, 0), 0);
	want("the folder of the users is back", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/data/system/was", AT_FDCWD, "/data/system/users", 0, 0), 0);
	want("the folder that was made goes", th_sys(TAWC_SYS_unlinkat, AT_FDCWD, "/data/system_ce/78", AT_REMOVEDIR, 0, 0, 0), 0);
	want("root makes the same folder, now it can be said", try_mkdir("/data/system_ce/78"), 0);
	want("gone has its own line after unknown", (long)lines(" made-user-gone /data/system_ce/78 "), 1);

	/* The lines of one process end after 8; a child has its own. */
	no_lines();
	as(SYSTEM);
	char p[80];
	for (int i = 100; i < 200; i++) {
		snprintf(p, sizeof p, "/data/misc_ce/%d", i);
		want(p, try_mkdir(p), TAWC_EACCES);
	}
	size_t mine = lines(" refused ");
	want("not more than 8 lines of one process, the ones above among them", mine <= 8 && lines("+\n") == 1, 1);
	pid_t pid = fork();
	if (!pid) {
		for (int i = 0; i < 3; i++) (void)try_mkdir("/data/misc_ce/12");
		_exit(0);
	}
	int st = 0;
	want("its child ends", waitpid(pid, &st, 0) == pid && st == 0, 1);
	want("its child writes one more", (long)lines(" refused "), (long)mine + 1);
	teardown(test_ctx, &v);
}

test(user_dirs_lines)
{
	fflush(NULL);
	pid_t pid = fork();
	if (!pid) {
		g_wrong = 0;
		what_is_written(test_ctx);
		_exit(g_wrong ? 1 : 0);
	}
	int st = -1;
	test_true(waitpid(pid, &st, 0) == pid);
	want("what is written, wrong answers above", st, 0);
}
