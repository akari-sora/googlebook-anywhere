/* test_fd_delete.c for places that are bound. With the shared storage on, /data/media is one, under two names, and its files lie in the
 * guest's own tree (guest_slot_r12.sh, ro.rh.storage).
 *
 * A folder a is open. Its file is asked about, its folder is opened, and both are deleted, each by its name in the open one. Meanwhile
 * somebody changes the way to a:
 *   a link      a's parent is moved away, and a link of its name leads to another folder a: in the root, in the storage, under the storage's
 *               other name, in a bind from outside the guest
 *   exchanged   a and its neighbour b change their names
 *   taken       a is moved out, to a bind from outside or to one that is read-only, and b gets its name
 * from outside, and by a program of the guest as far as the layer lets it: it makes no link in the storage, and moves nothing in or out.
 * Once before the call and once before every single call that the layer makes to the host for it, one after the other. What was asked
 * about, opened or deleted has to be a's each time, or nothing at all, and the other one has to be whole. */

#include <cleat/test.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "hosted.h"
#include "../integration/rootfs_helpers.h"

#include "errno_neg.h"
#include "identity.h"
#include "linkstore.h"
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

/* The storage and its other name; a folder from outside; a folder of the root under a second name, under its own, or bound to be read only */
enum { ROOT, MEDIA, EMULATED, OUTSIDE, SECOND, OWN, READ_ONLY, PLACES, TAKEN };
static const char *const NAME[PLACES] = { "/tmp", "/data/media", "/storage/emulated", "/mnt/host", "/mnt/second", "/own", "/mnt/ro" };
static const char *const LIES_IN[PLACES] = { "/tmp", "/data/media", "/data/media", NULL, "/own", "/own", "/own" };
enum { ASK, OPEN, FILE_GOES, FOLDER_GOES, WHATS };
static const char *const WHAT[WHATS] = { "asked", "opened", "file deleted", "folder deleted" };

struct run {
	th_view  v;
	char     store[4300], outside[4300];     /* the runtime's own folder, beside the root as in the app: only then is a bind a part of it */
	int      at, to, inside;                 /* where a is; where the link leads, or PLACES: a and b are exchanged, TAKEN: a goes to `away` */
	int      away;
	int      rel;                            /* the link is one that the host's own walk follows too */
	int      by;                             /* the name of a's place by which a program of the guest changes the way */
	const char *below;                       /* a's place below that, "" or an app's own folder */
	const tawc_identity *who;                /* who asks and deletes; NULL: root */
	uint32_t tune, set;                      /* as it was; what is on beside fd_delete */
	int      off;                            /* without fd_delete */
};
static struct run *g_run;
static TestCtx    *g_ctx;
static int         g_calls, g_at;

static void host(char *out, size_t cap, const struct run *r, int place, const char *rest)
{
	if (place == OUTSIDE) snprintf(out, cap, "%s%s", r->outside, rest);
	else snprintf(out, cap, "%s%s%s", r->v.root, LIES_IN[place], rest);
}
static void guest(char *out, size_t cap, int place, const char *rest) { snprintf(out, cap, "%s%s", NAME[place], rest); }
/* A name beside a: below r->below */
static const char *near(char *out, size_t cap, const struct run *r, const char *rest) { snprintf(out, cap, "%s%s", r->below ? r->below : "", rest); return out; }

static void folder(TestCtx *test_ctx, const struct run *r, int place, const char *which)
{
	char p[4400], rest[200];
	snprintf(rest, sizeof rest, "%s/empty", which);
	host(p, sizeof p, r, place, rest);
	test_true(rh_mkdir_p(p, 0755));
	snprintf(rest, sizeof rest, "%s/keep", which);
	host(p, sizeof p, r, place, rest);
	test_true(rh_write_text(p, "x\n"));
}

static void setup(TestCtx *test_ctx, struct run *r, int cache)
{
	char p[4400], n[200];
	th_setup(&r->v, "fdb");
	snprintf(r->outside, sizeof r->outside, "%s", th_add_bind(&r->v, NAME[OUTSIDE]));
	host(p, sizeof p, r, MEDIA, "");
	test_true(rh_mkdir_p(p, 0770));
	/* in the order of the start script: a handle in the storage is called by the first name */
	test_int_eq(tawcroot_path_add_bind(p, NAME[EMULATED], 0), 0);
	test_int_eq(tawcroot_path_add_bind(p, NAME[MEDIA], 0), 0);
	host(p, sizeof p, r, SECOND, "");
	test_true(rh_mkdir_p(p, 0770));
	/* one of the two: with the same source bound twice, a handle belongs to the first bind, whichever name it was opened by */
	int ro = r->at == READ_ONLY || (r->to == TAKEN && r->away == READ_ONLY);
	test_int_eq(tawcroot_path_add_bind(p, NAME[ro ? READ_ONLY : SECOND], ro), 0);
	snprintf(r->store, sizeof r->store, "%.*s/tawcroot", (int)(strrchr(r->v.root, '/') - r->v.root), r->v.root);
	rh_rmrf(r->store);
	tawcroot_linkstore_configure(r->store);
	test_int_eq(tawcroot_owners_setup(), 0);
	tawcroot_identity_reset();
	if (cache) tawcroot_pathcache_init(r->store);
	r->tune = tawcroot_tune;
	tawcroot_tune = (tawcroot_tune & ~TAWC_TUNE_FD_DELETE) | r->set | (r->off ? 0 : TAWC_TUNE_FD_DELETE);
	folder(test_ctx, r, r->at, near(n, sizeof n, r, "/way/a"));
	if (r->to >= PLACES) folder(test_ctx, r, r->at, near(n, sizeof n, r, "/way/b"));
	else folder(test_ctx, r, r->to, "/elsewhere/a");
	if (r->below) {
		guest(p, sizeof p, r->at, r->below);
		want("an app's own folder", th_sys(TAWC_SYS_fchownat, AT_FDCWD, p, r->who->fsuid, 1078, 0, 0), 0);
	}
}

static void teardown(TestCtx *test_ctx, struct run *r)
{
	char p[4400];
	tawcroot_test_raw_hook = NULL;
	tawcroot_tune = r->tune;
	tawcroot_identity_reset();
	tawcroot_pathcache_init(NULL);
	snprintf(p, sizeof p, "%s-pathcache", r->store);
	unlink(p);
	tawcroot_namespace.session &= ~TAWC_NS_OWNERS;
	tawcroot_linkstore_configure(NULL);
	rh_rmrf(r->store);
	th_teardown(&r->v);
}

/* The way to a is changed: by somebody outside, whom the layer never hears of, or by a program in the guest. */
static void moved(TestCtx *test_ctx, const struct run *r, int from, const char *one, int to, const char *two, unsigned flags)
{
	char f[4400], t[4400];
	if (r->inside) {
		guest(f, sizeof f, from, one);
		guest(t, sizeof t, to, two);
		test_int_eq(th_sys(TAWC_SYS_renameat2, AT_FDCWD, f, AT_FDCWD, t, flags, 0), 0);
	} else {
		host(f, sizeof f, r, from, one);
		host(t, sizeof t, r, to, two);
		test_int_eq(syscall(SYS_renameat2, AT_FDCWD, f, AT_FDCWD, t, flags), 0);
	}
}
static void change(void)
{
	TestCtx *test_ctx = g_ctx;
	struct run *r = g_run;
	char p[4400], link[200], n[200], m[200];
	int names = r->to >= PLACES, from = r->inside ? r->by : r->at;
	tawc_identity was;
	tawcroot_identity_get(&was);
	if (r->inside) tawcroot_identity_reset();
	near(n, sizeof n, r, names ? "/way/a" : "/way");
	near(m, sizeof m, r, names ? "/way/b" : "/way2");
	if (r->to == TAKEN) {
		/* a program of the guest reaches the read-only place by its name in the root, and there it may write */
		moved(test_ctx, r, from, n, r->inside && r->away == READ_ONLY ? OWN : r->away, "/taken", 0);
		moved(test_ctx, r, from, m, from, n, 0);
	} else {
		moved(test_ctx, r, from, n, from, m, names ? RENAME_EXCHANGE : 0);
	}
	if (!names) {
		if (r->rel) snprintf(link, sizeof link, "elsewhere");
		else guest(link, sizeof link, r->to, "/elsewhere");
		if (r->inside) {
			guest(p, sizeof p, from, n);
			test_int_eq(th_sys(TAWC_SYS_symlinkat, link, AT_FDCWD, p, 0, 0, 0), 0);
		} else {
			host(p, sizeof p, r, from, n);
			test_int_eq(symlink(link, p), 0);
		}
	}
	if (r->inside) tawcroot_identity_load(&was);
}
static bool before_one_call(long nr, const long args[6], long *ret)
{
	(void)nr; (void)args; (void)ret;
	if (++g_calls != g_at) return false;
	tawcroot_test_raw_hook = NULL;
	change();
	tawcroot_test_raw_hook = before_one_call;
	return false;
}

/* The same, right before the host is asked to delete. */
static bool before_the_delete(long nr, const long args[6], long *ret)
{
	(void)args; (void)ret;
	if (nr != TAWC_SYS_unlinkat || g_calls) return false;
	g_calls = 1;
	tawcroot_test_raw_hook = NULL;
	change();
	return false;
}

/* not faccessat: Android's libc refuses every flag there */
static int there(int fd, const char *name) { struct stat st; return fstatat(fd, name, &st, AT_SYMLINK_NOFOLLOW) == 0; }

/* One call, with the change before the n-th call to the host (0: before it all). Returns what is wrong, or NULL, and in *more whether there
 * was an n-th one. */
static const char *once(TestCtx *test_ctx, struct run *r, int what, int n, int cache, int *more, int *refused, char *log, size_t cap)
{
	char p[4400], q[200];
	struct stat st, file, dir;
	const char *wrong = NULL;
	setup(test_ctx, r, cache);
	g_run = r;
	if (r->to >= PLACES) host(p, sizeof p, r, r->at, near(q, sizeof q, r, "/way/b"));
	else host(p, sizeof p, r, r->to, "/elsewhere/a");
	int b = open(p, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	guest(p, sizeof p, r->at, near(q, sizeof q, r, "/way/a"));
	if (r->who) {
		tawcroot_identity_load(r->who);
	} else {
		tawcroot_identity_reset();
	}
	int a = (int)th_sys(TAWC_SYS_openat, AT_FDCWD, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0, 0);
	test_true(a >= 0 && b >= 0);
	/* as one does it who clears a folder: he looks at what is in it, and the layer may remember where it is */
	test_int_eq(th_sys(TAWC_SYS_fstatat, a, "keep", &st, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
	test_int_eq(fstatat(a, "keep", &file, AT_SYMLINK_NOFOLLOW), 0);
	test_int_eq(fstatat(a, "empty", &dir, AT_SYMLINK_NOFOLLOW), 0);

	if (cache == 2) tawcroot_pathcache_session_start();   /* nothing is known by now */
	g_calls = 0;
	g_at = n;
	if (n) tawcroot_test_raw_hook = before_one_call; else change();
	long rv;
	switch (what) {
	case ASK:         rv = th_sys(TAWC_SYS_fstatat, a, "keep", &st, AT_SYMLINK_NOFOLLOW, 0, 0); break;
	case OPEN:        rv = th_sys(TAWC_SYS_openat, a, "empty", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0, 0); break;
	case FILE_GOES:   rv = th_sys(TAWC_SYS_unlinkat, a, "keep", 0, 0, 0, 0); break;
	default:          rv = th_sys(TAWC_SYS_unlinkat, a, "empty", AT_REMOVEDIR, 0, 0, 0); break;
	}
	tawcroot_test_raw_hook = NULL;
	*more = !n || g_calls >= n;
	*refused += rv < 0;
	tawcroot_identity_reset();
	int no = r->at == READ_ONLY && what >= FILE_GOES;   /* there nothing goes */

	if (!there(b, "keep") || !there(b, "empty")) wrong = "the other one's is gone";
	else if (what == ASK && rv == 0 && (st.st_ino != file.st_ino || st.st_dev != file.st_dev)) wrong = "the answer is about the other one";
	else if (what == OPEN && rv >= 0 && (fstat((int)rv, &st) || st.st_ino != dir.st_ino || st.st_dev != dir.st_dev)) wrong = "the other one is open";
	else if (there(a, "keep") != !(what == FILE_GOES && rv == 0)) wrong = "a's file";
	else if (there(a, "empty") != !(what == FOLDER_GOES && rv == 0)) wrong = "a's folder";
	else if (no && rv >= 0) wrong = "deleted in a read-only place";
	else if (rv < 0 && !*more && !no) wrong = "refused, and nobody has changed anything";
	if (log) {
		size_t l = strlen(log);
		snprintf(log + l, cap - l, "%s %d of %d: %s, %s\n", WHAT[what], n, g_calls, rv < 0 ? strerror((int)-rv) : "done", wrong ? wrong : "right");
	}
	if (what == OPEN && rv >= 0) close((int)rv);
	close(b);
	close(a);
	teardown(test_ctx, r);
	return wrong;
}

/* Every call to the host, one after the other. One line for a place, a way and a call: how often it was wrong, and what the first one was. */
static void every_call(TestCtx *test_ctx, struct run base)
{
	int at = base.at, to = base.to;
	static const char *const CACHE[] = { "without", "with", "with an empty" };
	int bad = 0;
	g_ctx = test_ctx;
	/* what the layer lets no program of the guest do */
	int not_inside = to != PLACES && (at == MEDIA || at == EMULATED);
	/* what is only read in a read-only place goes by the path as before */
	for (int what = at == READ_ONLY ? FILE_GOES : 0; what < WHATS; what++)
		for (int inside = 0; inside < (not_inside ? 1 : 2); inside++)
			for (int cache = 0; cache < 3; cache++) {
				struct run r = base;
				r.inside = inside;
				int wrongs = 0, tries = 0, refused = 0, more = 1, first = 0;
				const char *how = "";
				for (int n = 0; more; n++) {
					const char *w = once(test_ctx, &r, what, n, cache, &more, &refused, NULL, 0);
					tries++;
					if (w && !wrongs++) { how = w; first = n; }
				}
				if (wrongs)
					fprintf(stderr, "%s, a in %s, %s%s, %s, %s cache: wrong %d of %d (first before call %d: %s), refused %d\n", WHAT[what], NAME[at],
						to == PLACES ? "names exchanged" : to == TAKEN ? "taken to " : base.rel ? "a relative link to " : "a link to ",
						to == PLACES ? "" : NAME[to == TAKEN ? base.away : to], inside ? "from inside" : "from outside",
						CACHE[cache], wrongs, tries, first, how, refused);
				test_true(tries > 2);
				bad += wrongs;
			}
	test_int_eq(bad, 0);
}

static void all_calls(TestCtx *test_ctx, int at, int to, int by, const tawc_identity *who)
{
	every_call(test_ctx, (struct run){ .at = at, .to = to, .by = by, .who = who });
}
static void taken(TestCtx *test_ctx, int at, int away) { every_call(test_ctx, (struct run){ .at = at, .to = TAKEN, .away = away, .by = at }); }
static void relative(TestCtx *test_ctx, int at) { every_call(test_ctx, (struct run){ .at = at, .to = at, .by = at, .rel = 1 }); }

test(fd_delete_binds_root_link_to_the_root)          { all_calls(test_ctx, ROOT, ROOT, ROOT, NULL); }
test(fd_delete_binds_root_link_to_the_storage)       { all_calls(test_ctx, ROOT, MEDIA, ROOT, NULL); }
test(fd_delete_binds_root_link_to_the_other_name)    { all_calls(test_ctx, ROOT, EMULATED, ROOT, NULL); }
test(fd_delete_binds_root_link_to_the_outside)       { all_calls(test_ctx, ROOT, OUTSIDE, ROOT, NULL); }
test(fd_delete_binds_root_names_exchanged)           { all_calls(test_ctx, ROOT, PLACES, ROOT, NULL); }
test(fd_delete_binds_media_link_to_the_root)         { all_calls(test_ctx, MEDIA, ROOT, MEDIA, NULL); }
test(fd_delete_binds_media_link_to_the_storage)      { all_calls(test_ctx, MEDIA, MEDIA, MEDIA, NULL); }
test(fd_delete_binds_media_link_to_the_other_name)   { all_calls(test_ctx, MEDIA, EMULATED, MEDIA, NULL); }
test(fd_delete_binds_media_link_to_the_outside)      { all_calls(test_ctx, MEDIA, OUTSIDE, MEDIA, NULL); }
test(fd_delete_binds_media_names_exchanged)          { all_calls(test_ctx, MEDIA, PLACES, MEDIA, NULL); }
test(fd_delete_binds_emulated_link_to_the_root)      { all_calls(test_ctx, EMULATED, ROOT, EMULATED, NULL); }
test(fd_delete_binds_emulated_link_to_the_storage)   { all_calls(test_ctx, EMULATED, MEDIA, EMULATED, NULL); }
test(fd_delete_binds_emulated_link_to_the_other_name) { all_calls(test_ctx, EMULATED, EMULATED, EMULATED, NULL); }
test(fd_delete_binds_emulated_link_to_the_outside)   { all_calls(test_ctx, EMULATED, OUTSIDE, EMULATED, NULL); }
test(fd_delete_binds_emulated_names_exchanged)       { all_calls(test_ctx, EMULATED, PLACES, EMULATED, NULL); }

/* A folder of the root under a second name, where links may be made. */
test(fd_delete_binds_second_link_to_the_root)        { all_calls(test_ctx, SECOND, ROOT, SECOND, NULL); }
test(fd_delete_binds_second_link_to_its_own_name)    { all_calls(test_ctx, SECOND, OWN, SECOND, NULL); }
test(fd_delete_binds_second_link_to_the_storage)     { all_calls(test_ctx, SECOND, MEDIA, SECOND, NULL); }
test(fd_delete_binds_second_link_to_the_outside)     { all_calls(test_ctx, SECOND, OUTSIDE, SECOND, NULL); }
test(fd_delete_binds_second_names_exchanged)         { all_calls(test_ctx, SECOND, PLACES, SECOND, NULL); }
/* Opened by one name, and the way changed by the other. */
test(fd_delete_binds_media_exchanged_by_emulated)    { all_calls(test_ctx, MEDIA, PLACES, EMULATED, NULL); }
test(fd_delete_binds_emulated_exchanged_by_media)    { all_calls(test_ctx, EMULATED, PLACES, MEDIA, NULL); }
test(fd_delete_binds_second_exchanged_by_its_own)    { all_calls(test_ctx, SECOND, PLACES, OWN, NULL); }
test(fd_delete_binds_own_exchanged_by_the_second)    { all_calls(test_ctx, OWN, PLACES, SECOND, NULL); }
test(fd_delete_binds_second_link_by_its_own)         { all_calls(test_ctx, SECOND, ROOT, OWN, NULL); }
test(fd_delete_binds_own_link_by_the_second)         { all_calls(test_ctx, OWN, OUTSIDE, SECOND, NULL); }
/* A read-only place: nothing goes there, and nothing goes elsewhere instead. */
test(fd_delete_binds_read_only_link_to_the_root)     { all_calls(test_ctx, READ_ONLY, ROOT, OWN, NULL); }
test(fd_delete_binds_read_only_link_to_the_outside)  { all_calls(test_ctx, READ_ONLY, OUTSIDE, OWN, NULL); }
test(fd_delete_binds_read_only_link_to_its_own)      { all_calls(test_ctx, READ_ONLY, OWN, OWN, NULL); }

/* While the call runs a leaves the guest's own tree, or goes to where it is only read, and b gets its name. */
test(fd_delete_binds_root_taken_outside)             { taken(test_ctx, ROOT, OUTSIDE); }
test(fd_delete_binds_media_taken_outside)            { taken(test_ctx, MEDIA, OUTSIDE); }
test(fd_delete_binds_emulated_taken_outside)         { taken(test_ctx, EMULATED, OUTSIDE); }
test(fd_delete_binds_second_taken_outside)           { taken(test_ctx, SECOND, OUTSIDE); }
test(fd_delete_binds_root_taken_to_read_only)        { taken(test_ctx, ROOT, READ_ONLY); }
test(fd_delete_binds_media_taken_to_read_only)       { taken(test_ctx, MEDIA, READ_ONLY); }
test(fd_delete_binds_emulated_taken_to_read_only)    { taken(test_ctx, EMULATED, READ_ONLY); }

/* The links above are names in the guest, and the host's own walk does not find them. These it finds. */
test(fd_delete_binds_root_relative_link)             { relative(test_ctx, ROOT); }
test(fd_delete_binds_media_relative_link)            { relative(test_ctx, MEDIA); }
test(fd_delete_binds_emulated_relative_link)         { relative(test_ctx, EMULATED); }
test(fd_delete_binds_second_relative_link)           { relative(test_ctx, SECOND); }

/* ---- who asks ------------------------------------------------------------ */

#define APP 1010201u        /* of user 10 */
static tawc_identity somebody(uint32_t uid, uint32_t group)
{
	return (tawc_identity){ .ruid = uid, .euid = uid, .suid = uid, .fsuid = uid, .rgid = uid, .egid = uid, .sgid = uid, .fsgid = uid,
				.ngroups = 1, .groups = { group } };
}

/* As on Linux every program gets the folder that is open, not only root. One that is held to a rule about paths keeps the way it had: each of
 * its answers is the same with the switch and without, and so is the number of calls to the host. */
test(fd_delete_binds_who_asks)
{
	const struct { const char *what; uint32_t uid, group, set; int held; } rows[] = {
		{ "root",                                   0,       0,    0,                 0 },
		{ "the system",                             1000,    1000, 0,                 0 },
		{ "the media provider",                     1010214, 1023, 0,                 0 },
		{ "the media provider, with tawc.apps_ro",  1010214, 1023, TAWC_TUNE_APPS_RO, 1 },
		{ "an app in its own folder",               APP,     APP,  0,                 1 },
		{ "the same, with tawc.apps_ro",            APP,     APP,  TAWC_TUNE_APPS_RO, 1 },
	};
	static char log[2][20000];
	g_ctx = test_ctx;
	for (size_t i = 0; i < sizeof rows / sizeof *rows; i++) {
		int wrongs[2] = { 0, 0 };
		for (int on = 0; on < 2; on++) {
			log[on][0] = 0;
			for (int what = 0; what < WHATS; what++) {
				tawc_identity who = somebody(rows[i].uid, rows[i].group);
				struct run r = { .at = MEDIA, .to = PLACES, .by = MEDIA, .inside = 1, .who = &who, .set = rows[i].set, .off = !on,
						 .below = rows[i].uid == APP ? "/10/Android/data/a.b" : NULL };
				int more = 1, refused = 0;
				for (int n = 0; more; n++) wrongs[on] += once(test_ctx, &r, what, n, 1, &more, &refused, log[on], sizeof log[on]) != NULL;
				if (refused) fprintf(stderr, "%s, %s, switch %s: refused %d times\n", rows[i].what, WHAT[what], on ? "on" : "off", refused);
			}
		}
		if (rows[i].held ? strcmp(log[0], log[1]) != 0 : wrongs[1] != 0)
			fprintf(stderr, "%s: wrong %d times without the switch, %d with it. Without:\n%sWith:\n%s", rows[i].what, wrongs[0], wrongs[1], log[0], log[1]);
		test_true(wrongs[0] > 0);          /* or nothing was exchanged */
		if (rows[i].held) test_str_eq(log[1], log[0]);
		else test_int_eq(wrongs[1], 0);
	}
}

/* ---- what is beside the delete ------------------------------------------- */

static bool no_linkat(long nr, const long a[6], long *ret)
{
	(void)a;
	if (nr != TAWC_SYS_linkat) return false;
	*ret = TAWC_EPERM;   /* as Android's kernel answers apps */
	return true;
}
static long names(TestCtx *test_ctx, const char *path)
{
	struct stat st;
	long rv = th_sys(TAWC_SYS_fstatat, AT_FDCWD, path, &st, AT_SYMLINK_NOFOLLOW, 0, 0);
	return rv ? rv : (long)st.st_nlink;
}
static uint32_t entry(const struct stat *was)
{
	struct stat st = *was;
	st.st_uid = 0;
	tawcroot_owners_stat(&st);
	return st.st_uid;
}

/* Before the host deletes, a and b are exchanged. The count of a second name, the owner's entry, and the mode of a folder that is closed even for
 * its owner belong to the one that goes. */
test(fd_delete_binds_what_goes_with_it)
{
	g_ctx = test_ctx;
	for (int i = 0; i < 8; i++) {
		int at = i & 1 ? SECOND : EMULATED, folder = i & 2, closed = i & 4, two = at == SECOND && !folder && !closed;
		char p[200], q[4400], n[4400];
		struct stat of_a, of_b, st;
		struct run r = { .at = at, .to = PLACES, .by = at };
		setup(test_ctx, &r, 1);
		g_run = &r;
		const char *name = folder ? "empty" : "keep";
		for (int k = 0; k < 2; k++) {
			snprintf(n, sizeof n, "/way/%c/%s", "ab"[k], name);
			guest(p, sizeof p, at, n);
			want("it gets its owner", th_sys(TAWC_SYS_fchownat, AT_FDCWD, p, k ? 1010073 : 1210073, k ? 1010073 : 1210073, 0, 0), 0);
			if (two) {
				tawcroot_test_raw_hook = no_linkat;
				want("a second name", th_sys(TAWC_SYS_linkat, AT_FDCWD, p, AT_FDCWD, k ? "/mnt/second/of-b" : "/mnt/second/of-a", 0, 0), 0);
				tawcroot_test_raw_hook = NULL;
			}
		}
		host(q, sizeof q, &r, at, "/way/a");
		int a_host = open(q, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		host(n, sizeof n, &r, at, "/way/b");
		int b = open(n, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		guest(p, sizeof p, at, "/way/a");
		int a = (int)th_sys(TAWC_SYS_openat, AT_FDCWD, p, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC, 0, 0, 0);
		test_true(a >= 0 && b >= 0 && a_host >= 0);
		test_int_eq(fstatat(a, name, &of_a, AT_SYMLINK_NOFOLLOW), 0);
		test_int_eq(fstatat(b, name, &of_b, AT_SYMLINK_NOFOLLOW), 0);
		if (!two) want("a's entry", entry(&of_a), 1210073);
		if (closed) test_int_eq(fchmod(a_host, 0), 0);
		g_calls = 0;
		tawcroot_test_raw_hook = before_the_delete;
		want("it goes", th_sys(TAWC_SYS_unlinkat, a, name, folder ? AT_REMOVEDIR : 0, 0, 0, 0), 0);
		tawcroot_test_raw_hook = NULL;
		want("the names were exchanged", g_calls, 1);
		if (closed) {
			test_int_eq(fstat(a, &st), 0);
			want("a is closed again", st.st_mode & 07777, 0);
			test_int_eq(fstat(b, &st), 0);
			want("b is as it was", st.st_mode & 07777, 0755);
			test_int_eq(fchmod(a_host, 0755), 0);
		}
		want("a's is gone", there(a, name), 0);
		want("a's other one is there", there(a, folder ? "keep" : "empty"), 1);
		want("b's are there", there(b, "keep") + there(b, "empty"), 2);
		if (two) {
			want("a's has one name", names(test_ctx, "/mnt/second/of-a"), 1);
			want("b's has two", names(test_ctx, "/mnt/second/of-b"), 2);
		} else {
			want("a's entry is gone", entry(&of_a), 0);
			want("b's entry is there", entry(&of_b), 1010073);
		}
		close(a);
		close(b);
		close(a_host);
		teardown(test_ctx, &r);
	}
}

/* A name in the storage on which something is mounted, and a second name for a file of the storage: refused as without the switch. */
test(fd_delete_binds_refused_as_before)
{
	for (int on = 0; on < 2; on++) {
		struct run r = { .at = MEDIA, .to = PLACES, .by = MEDIA, .off = !on };
		struct stat st, mounted;
		char p[4400];
		setup(test_ctx, &r, 1);
		host(p, sizeof p, &r, OWN, "");
		test_int_eq(stat(p, &mounted), 0);
		test_int_eq(tawcroot_path_add_bind(p, "/data/media/way/a/empty", 0), 0);
		test_int_eq(tawcroot_path_add_bind(p, "/storage/emulated/way/a/empty", 0), 0);
		int a = (int)th_sys(TAWC_SYS_openat, AT_FDCWD, "/data/media/way/a", O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
		test_true(a >= 0);
		want("a folder on which one is mounted", th_sys(TAWC_SYS_unlinkat, a, "empty", AT_REMOVEDIR, 0, 0, 0), TAWC_EBUSY);
		want("it is asked about", th_sys(TAWC_SYS_fstatat, a, "empty", &st, AT_SYMLINK_NOFOLLOW, 0, 0), 0);
		want("and it is the one that is mounted", st.st_ino == mounted.st_ino, 1);
		tawcroot_test_raw_hook = no_linkat;
		long inside = th_sys(TAWC_SYS_linkat, a, "keep", AT_FDCWD, "/data/media/way/b/more", 0, 0), outside = th_sys(TAWC_SYS_linkat, a, "keep", AT_FDCWD, "/tmp/more", 0, 0);
		tawcroot_test_raw_hook = NULL;
		want("a second name in the storage", inside, TAWC_EXDEV);
		want("a second name outside", outside, TAWC_EXDEV);
		want("the file is a file", fstatat(a, "keep", &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISREG(st.st_mode), 1);
		close(a);
		teardown(test_ctx, &r);
	}
}

/* A program of the guest reads the first line of `path`. */
static void first_line(TestCtx *test_ctx, const char *path, char *out, size_t cap)
{
	long fd = th_sys(TAWC_SYS_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0, 0, 0);
	long n = fd < 0 ? 0 : read((int)fd, out, cap - 1);
	out[n < 0 ? 0 : n] = 0;
	if (fd >= 0) close((int)fd);
	else snprintf(out, cap, "%ld", fd);
}

/* The path cache knows of the root's names that they are no links. Then the file goes, and a link gets its name. Whoever opens it now has to
 * be led inside the guest, not to the place of that name on the host. It goes
 *   0, 1  under the folder's second name: by the path, by the open folder
 *   2     by the open folder while that has been moved to the second name; then it is moved back
 *   3     under a second name of the whole root
 *   4     by a program with another root, for which the folder lies beside that root, and only a bind leads to it */
test(fd_delete_binds_and_then_a_link_of_that_name)
{
	for (int way = 0; way < 5; way++) {
		struct run r = { .at = way == 2 ? ROOT : OWN, .to = PLACES, .by = OWN };
		char line[100], what[100];
		const char *name = way == 2 ? "/tmp/way/a/keep" : "/own/way/a/keep";
		setup(test_ctx, &r, 1);
		first_line(test_ctx, name, line, sizeof line);
		test_str_eq(line, "x\n");
		const char *open_as = way == 2 ? "/tmp/way/a" : "/mnt/second/way/a", *goes = "/mnt/second/way/a/keep";
		if (way == 3) {
			test_int_eq(tawcroot_path_add_bind(r.v.root, "/mnt/all", 0), 0);
			goes = "/mnt/all/own/way/a/keep";
		}
		if (way == 4) {
			char p[4400];
			test_int_eq(tawcroot_path_add_bind(r.v.root, "/tmp/all", 0), 0);
			host(p, sizeof p, &r, OWN, "");
			test_int_eq(tawcroot_path_add_bind(p, "/tmp/in", 0), 0);
			want("another root", th_sys(TAWC_SYS_chroot, "/tmp", 0, 0, 0, 0, 0), 0);
			goes = "/in/way/a/keep";
			open_as = "/in/way/a";
		}
		int a = (int)th_sys(TAWC_SYS_openat, AT_FDCWD, open_as, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0, 0, 0);
		test_true(a >= 0);
		if (way == 2) want("moved", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/tmp/way/a", AT_FDCWD, "/mnt/second/a", 0, 0), 0);
		int by_folder = way == 1 || way == 2;
		want("the file goes", by_folder ? th_sys(TAWC_SYS_unlinkat, a, "keep", 0, 0, 0, 0) : th_sys(TAWC_SYS_unlinkat, AT_FDCWD, goes, 0, 0, 0, 0), 0);
		want("a link", th_sys(TAWC_SYS_symlinkat, "/etc/probe", AT_FDCWD, way == 2 ? "/mnt/second/a/keep" : goes, 0, 0, 0), 0);
		if (way == 2) want("moved back", th_sys(TAWC_SYS_renameat2, AT_FDCWD, "/mnt/second/a", AT_FDCWD, "/tmp/way/a", 0, 0), 0);
		if (way == 4) want("the first root again", th_sys(TAWC_SYS_chroot, "/all", 0, 0, 0, 0, 0), 0);
		first_line(test_ctx, name, line, sizeof line);
		snprintf(what, sizeof what, "way %d: the link leads to: %s", way, line);
		if (strcmp(line, "from-rootfs\n")) fprintf(stderr, "%s\n", what);
		test_str_eq(line, "from-rootfs\n");
		close(a);
		teardown(test_ctx, &r);
	}
}

/* What a program of the guest cannot do to the storage. If one of these ever goes through, the links above are to be made from inside too. */
test(fd_delete_binds_no_link_in_the_storage)
{
	for (int at = MEDIA; at <= EMULATED; at++) {
		struct run r = { .at = at, .to = PLACES, .by = at };
		char way[200], root[200];
		setup(test_ctx, &r, 1);
		guest(way, sizeof way, at, "/way/link");
		guest(root, sizeof root, ROOT, "/link");
		want("a link", th_sys(TAWC_SYS_symlinkat, "/tmp", AT_FDCWD, way, 0, 0, 0), TAWC_EPERM);
		want("a link in the root", th_sys(TAWC_SYS_symlinkat, "/tmp", AT_FDCWD, root, 0, 0, 0), 0);
		want("moved in", th_sys(TAWC_SYS_renameat2, AT_FDCWD, root, AT_FDCWD, way, 0, 0), TAWC_EXDEV);
		guest(way, sizeof way, at, "/way/a");
		want("a folder moved out", th_sys(TAWC_SYS_renameat2, AT_FDCWD, way, AT_FDCWD, "/tmp/a", 0, 0), TAWC_EXDEV);
		want("a folder exchanged", th_sys(TAWC_SYS_renameat2, AT_FDCWD, way, AT_FDCWD, root, RENAME_EXCHANGE, 0), TAWC_EXDEV);
		teardown(test_ctx, &r);
	}
}
