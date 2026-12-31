/* Persistent file ownership. See include/owners.h and owners_table.h.
 *
 * Each process maps the table once (the mapping survives fork; exec
 * re-maps lazily). Writers open the file afresh and flock it: flock
 * belongs to the open file description, which threads and forked
 * children would otherwise share and so never exclude each other.
 * Writes are rare (chown, create, unlink); stat only reads the map.
 */

#include <stddef.h>
#include <stdint.h>

#include <asm/unistd.h>
#include <sys/stat.h>

#include "errno_neg.h"
#include "identity.h"
#include "io.h"
#include "linkstore.h"
#include "namespace.h"
#include "owners.h"
#include "owners_table.h"
#include "path.h"
#include "path_scratch.h"
#include "raw_sys.h"
#include "tune.h"
#include "sysnr.h"
#include "tawc_string.h"
#include "tawc_uapi.h"

#define PROT_READ_  1
#define PROT_WRITE_ 2
#define MAP_SHARED_ 1
#define LOCK_EX_    2
#define LOCK_UN_    8

static struct tawcroot_owners_header *g_table;
static int g_table_missing;  /* don't retry the open on every stat */
static volatile int g_map_lock;

int tawcroot_owners_on(void)
{
	return (tawcroot_namespace.session & TAWC_NS_OWNERS) != 0;
}

static struct tawcroot_owner_slot *slots(struct tawcroot_owners_header *h)
{
	return (struct tawcroot_owner_slot *)(h + 1);
}

static long in_store(char *out, const char *name)
{
	size_t n = 0;
	if (!tawcroot_store_host_path_len) return TAWC_ENOENT;
	if (tawc_str_append(out, TAWCROOT_PATH_SCRATCH_SIZE, &n, tawcroot_store_host_path) ||
	    tawc_str_append(out, TAWCROOT_PATH_SCRATCH_SIZE, &n, name))
		return TAWC_ENAMETOOLONG;
	return 0;
}

static long open_table(int flags)
{
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *path = scratch->buf[0];
	long e = in_store(path, "/owners");
	if (e) return e;
	return tawc_openat(AT_FDCWD, path, flags | O_CLOEXEC | O_NOFOLLOW, 0600);
}

static struct tawcroot_owners_header *table(void);
static long store_locked(struct tawcroot_owners_header *h, uint64_t dev, uint64_t ino, uint64_t ids);

/* The list of owners_table.h, read once: how many numbers it has, or -EINVAL where it is not whole. With `h` their entries go. */
static long read_gone(int fd, long *bytes, struct tawcroot_owners_header *h, uint64_t dev)
{
	static const char end[] = "end\n";
	char buf[512];
	uint64_t ino = 0;
	uint32_t digits = 0, ended = 0;   /* of this line; how much of the last line there is */
	long count = 0, at = 0, n;
	*bytes = 0;
	while ((n = TAWC_RAW(TAWC_SYS_pread64, fd, (long)buf, sizeof buf, at, 0, 0)) > 0) {
		for (long i = 0; i < n; i++) {
			char c = buf[i];
			if (!digits && ended < 4 && c == end[ended]) ended++;
			else if (ended) return TAWC_EINVAL;
			else if (c >= '0' && c <= '9' && digits < 19) {
				ino = ino * 10 + (uint64_t)(c - '0');
				digits++;
			} else if (c == '\n' && digits) {
				if (h) (void)store_locked(h, dev, ino, 0);
				count++;
				ino = digits = 0;
			} else return TAWC_EINVAL;
		}
		*bytes = at += n;
	}
	return n < 0 ? n : ended == 4 ? count : TAWC_EINVAL;
}

/* What the app's script deleted before this start, by itself. Under the write lock, and in the first session of the start: nothing the
 * guest makes has one of these numbers yet. Later some are in use, so the list is made unusable before the first entry goes: one that
 * cannot be removed must not count again, and one that cannot be read now must not wait for a later start. */
static void drop_gone(void)
{
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *path = scratch->buf[0];
	struct stat root;
	struct tawcroot_owners_header *h = table();
	long bytes;
	if (!h || in_store(path, TAWCROOT_OWNERS_GONE_LIST)) return;
	long fd = tawc_openat(AT_FDCWD, path, O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0);
	if (fd == TAWC_ENOENT) return;
	long rv = fd < 0 ? fd : read_gone((int)fd, &bytes, 0, 0);
	if (rv >= 0) {
		long e = TAWC_RAW(TAWC_SYS_fstatat, AT_FDCWD, (long)tawcroot_rootfs_host_path, (long)&root, 0, 0, 0);
		if (!e) e = TAWC_RAW(TAWC_SYS_pwrite64, fd, (long)"used", 4, bytes - 4, 0, 0);
		if (e == 4) (void)read_gone((int)fd, &bytes, h, (uint64_t)root.st_dev);
		else rv = e < 0 ? e : TAWC_EIO;
	}
	(void)TAWC_RAW(TAWC_SYS_unlinkat, AT_FDCWD, (long)path, 0, 0, 0, 0);
	if (fd >= 0) tawc_close((int)fd);
	tawc_io_str(rv < 0 ? "tawcroot: owners.gone is not used, error " : "tawcroot: owners.gone, files deleted before the start: ");
	tawc_io_dec(rv);
	tawc_io_str("\n");
}

static struct tawcroot_owners_header *table(void)
{
	struct tawcroot_owners_header *h = __atomic_load_n(&g_table, __ATOMIC_ACQUIRE);
	if (h || __atomic_load_n(&g_table_missing, __ATOMIC_RELAXED)) return h;
	while (__atomic_test_and_set(&g_map_lock, __ATOMIC_ACQUIRE)) {}
	h = g_table;
	if (!h) {
		long fd = open_table(O_RDWR);
		if (fd >= 0) {
			long p = tawc_mmap(0, TAWCROOT_OWNERS_BYTES, PROT_READ_ | PROT_WRITE_,
					   MAP_SHARED_, (int)fd, 0);
			tawc_close((int)fd);
			if (p > 0 || p < -4095) {
				h = (struct tawcroot_owners_header *)p;
				if (h->magic != TAWCROOT_OWNERS_MAGIC || h->slots != TAWCROOT_OWNERS_SLOTS) {
					tawc_munmap(h, TAWCROOT_OWNERS_BYTES);
					h = 0;
				}
			}
		}
		__atomic_store_n(&g_table, h, __ATOMIC_RELEASE);
		if (!h) __atomic_store_n(&g_table_missing, 1, __ATOMIC_RELAXED);
	}
	__atomic_clear(&g_map_lock, __ATOMIC_RELEASE);
	return h;
}

long tawcroot_owners_setup(void)
{
	if (!tawcroot_store_host_path_len) return TAWC_ENOENT;
	(void)TAWC_RAW(TAWC_SYS_mkdirat, AT_FDCWD, (long)tawcroot_store_host_path, 0700, 0, 0, 0);
	long fd = open_table(O_RDWR | O_CREAT);
	if (fd < 0) return fd;
	long rv = TAWC_RAW(__NR_flock, fd, LOCK_EX_, 0, 0, 0, 0);
	struct stat st;
	if (!rv) rv = TAWC_RAW(TAWC_SYS_fstat, fd, (long)&st, 0, 0, 0, 0);
	if (!rv && (uint64_t)st.st_size < TAWCROOT_OWNERS_BYTES)
		rv = TAWC_RAW(TAWC_SYS_ftruncate, fd, (long)TAWCROOT_OWNERS_BYTES, 0, 0, 0, 0);
	if (!rv) {
		struct tawcroot_owners_header h;
		long n = TAWC_RAW(TAWC_SYS_pread64, fd, (long)&h, sizeof h, 0, 0, 0);
		if (n != (long)sizeof h) rv = n < 0 ? n : TAWC_EIO;
		else if (!h.magic) {
			memset(&h, 0, sizeof h);
			h.magic = TAWCROOT_OWNERS_MAGIC;
			h.version = TAWCROOT_OWNERS_VERSION;
			h.slots = TAWCROOT_OWNERS_SLOTS;
			n = TAWC_RAW(TAWC_SYS_pwrite64, fd, (long)&h, sizeof h, 0, 0, 0);
			if (n != (long)sizeof h) rv = n < 0 ? n : TAWC_EIO;
		} else if (h.magic != TAWCROOT_OWNERS_MAGIC || h.version != TAWCROOT_OWNERS_VERSION ||
			   h.slots != TAWCROOT_OWNERS_SLOTS) {
			rv = TAWC_EINVAL;
		}
	}
	if (!rv && (tawcroot_tune & TAWC_TUNE_OWNERS_GONE)) drop_gone();
	tawc_close((int)fd);
	if (rv) return rv;
	tawcroot_namespace.session |= TAWC_NS_OWNERS;
	return 0;
}

/* ---- table operations ---------------------------------------------------- */

static int lookup(struct tawcroot_owners_header *h, uint64_t dev, uint64_t ino, uint64_t *ids)
{
	struct tawcroot_owner_slot *s = slots(h);
	uint32_t i = tawcroot_owners_hash(dev, ino);
	for (uint32_t n = 0; n < TAWCROOT_OWNERS_SLOTS; n++, i = (i + 1) & (TAWCROOT_OWNERS_SLOTS - 1)) {
		uint64_t sino = __atomic_load_n(&s[i].ino, __ATOMIC_ACQUIRE);
		if (!sino) return 0;
		if (__atomic_load_n(&s[i].dev, __ATOMIC_ACQUIRE) != dev) continue;
		if (__atomic_load_n(&s[i].ino, __ATOMIC_RELAXED) != ino) continue;
		*ids = __atomic_load_n(&s[i].ids, __ATOMIC_RELAXED);
		return 1;
	}
	return 0;
}

/* Under the write lock. ids == 0 (root:root) removes the entry. */
static long store_locked(struct tawcroot_owners_header *h, uint64_t dev, uint64_t ino, uint64_t ids)
{
	struct tawcroot_owner_slot *s = slots(h);
	uint32_t i = tawcroot_owners_hash(dev, ino);
	struct tawcroot_owner_slot *tomb = 0;
	for (uint32_t n = 0; n < TAWCROOT_OWNERS_SLOTS; n++, i = (i + 1) & (TAWCROOT_OWNERS_SLOTS - 1)) {
		uint64_t sino = s[i].ino, sdev = s[i].dev;
		if (!sino) break;
		if (sdev == dev && sino == ino) {
			if (ids) __atomic_store_n(&s[i].ids, ids, __ATOMIC_RELEASE);
			else __atomic_store_n(&s[i].dev, TAWCROOT_OWNERS_TOMB, __ATOMIC_RELEASE);
			return 0;
		}
		if (sdev == TAWCROOT_OWNERS_TOMB && !tomb) tomb = &s[i];
	}
	if (!ids) return 0;
	struct tawcroot_owner_slot *slot = tomb;
	if (!slot) {
		/* Keep a quarter free so probes stay short and terminate. */
		if (h->used >= TAWCROOT_OWNERS_SLOTS / 4 * 3) return TAWC_ENOSPC;
		slot = &s[i];
		__atomic_store_n(&slot->dev, TAWCROOT_OWNERS_TOMB, __ATOMIC_RELAXED);
		h->used++;
	}
	__atomic_store_n(&slot->ino, ino, __ATOMIC_RELEASE);
	__atomic_store_n(&slot->ids, ids, __ATOMIC_RELEASE);
	__atomic_store_n(&slot->dev, dev, __ATOMIC_RELEASE);
	return 0;
}

static long store(uint64_t dev, uint64_t ino, uint64_t ids)
{
	struct tawcroot_owners_header *h = table();
	if (!h) return TAWC_EIO;
	long fd = open_table(O_RDWR), rv;
	if (fd < 0) return fd;
	/* A signal for the guest ends the wait; the entry is still ours to make. */
	do rv = TAWC_RAW(__NR_flock, fd, LOCK_EX_, 0, 0, 0, 0); while (rv == TAWC_EINTR);
	if (!rv) rv = store_locked(h, dev, ino, ids);
	tawc_close((int)fd);  /* releases the lock */
	return rv;
}

static uint64_t ids_of(uint32_t uid, uint32_t gid)
{
	return uid | (uint64_t)gid << 32;
}

static uint64_t owner_of(uint64_t dev, uint64_t ino)
{
	uint64_t ids = 0;
	struct tawcroot_owners_header *h = table();
	if (h) (void)lookup(h, dev, ino, &ids);
	return ids;
}

/* ---- hooks ---------------------------------------------------------------- */

void tawcroot_owners_stat(struct stat *st)
{
	uint64_t ids = owner_of((uint64_t)st->st_dev, (uint64_t)st->st_ino);
	st->st_uid = (uint32_t)ids;
	st->st_gid = (uint32_t)(ids >> 32);
}

void tawcroot_owners_statx(struct statx *sx)
{
	uint64_t ids = owner_of(tawcroot_owners_dev(sx->stx_dev_major, sx->stx_dev_minor), sx->stx_ino);
	sx->stx_uid = (uint32_t)ids;
	sx->stx_gid = (uint32_t)(ids >> 32);
}

static int in_groups(const tawc_identity *id, uint32_t gid)
{
	if (id->fsgid == gid) return 1;
	for (uint32_t i = 0; i < id->ngroups && i < TAWC_IDENTITY_NGROUPS; i++)
		if (id->groups[i] == gid) return 1;
	return 0;
}

long tawcroot_owners_chown(const struct stat *st, uint32_t uid, uint32_t gid)
{
	uint64_t cur = owner_of((uint64_t)st->st_dev, (uint64_t)st->st_ino);
	uint32_t cu = (uint32_t)cur, cg = (uint32_t)(cur >> 32);
	uint32_t nu = uid == (uint32_t)-1 ? cu : uid;
	uint32_t ng = gid == (uint32_t)-1 ? cg : gid;
	tawc_identity id;
	tawcroot_identity_get(&id);
	if (id.euid != 0) {
		/* Without CAP_CHOWN: the owner may only change the group, to
		 * one it belongs to. */
		if (nu != cu || id.fsuid != cu) return TAWC_EPERM;
		if (ng != cg && !in_groups(&id, ng)) return TAWC_EPERM;
	}
	if (nu == cu && ng == cg) return 0;
	return store((uint64_t)st->st_dev, (uint64_t)st->st_ino, ids_of(nu, ng));
}

static void forget(const struct stat *st)
{
	/* Skip the lock when there is nothing to drop (the common case). */
	if (owner_of((uint64_t)st->st_dev, (uint64_t)st->st_ino)) (void)store((uint64_t)st->st_dev, (uint64_t)st->st_ino, 0);
}

static void record_creator(const struct stat *st)
{
	tawc_identity id;
	tawcroot_identity_get(&id);
	uint64_t ids = ids_of(id.fsuid, id.fsgid);
	/* Root's files need no entry, but a reused inode may carry one. */
	if (!ids) forget(st);
	else (void)store((uint64_t)st->st_dev, (uint64_t)st->st_ino, ids);
}

void tawcroot_owners_created_fd(int fd)
{
	struct stat st;
	if (TAWC_RAW(TAWC_SYS_fstat, fd, (long)&st, 0, 0, 0, 0) == 0) record_creator(&st);
}

void tawcroot_owners_created_at(int dirfd, const char *path)
{
	struct stat st;
	if (TAWC_RAW(TAWC_SYS_fstatat, dirfd, (long)path, (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0) == 0)
		record_creator(&st);
}

int tawcroot_owners_pin(int dirfd, const char *path)
{
	if (!tawcroot_owners_on()) return -1;
	long fd = tawc_openat(dirfd, path, O_PATH | O_NOFOLLOW | O_CLOEXEC, 0);
	return fd < 0 ? -1 : (int)fd;
}

void tawcroot_owners_unpin(int pin)
{
	struct stat st;
	if (pin < 0) return;
	if (!TAWC_RAW(TAWC_SYS_fstat, pin, (long)&st, 0, 0, 0, 0) && !st.st_nlink) forget(&st);
	tawc_close(pin);
}

long tawcroot_owners_unlink(int dirfd, const char *path, int flags)
{
	int pin = (tawcroot_tune & TAWC_TUNE_OWNERS_GONE) ? tawcroot_owners_pin(dirfd, path) : -1;
	long rv = TAWC_RAW(TAWC_SYS_unlinkat, dirfd, (long)path, flags, 0, 0, 0);
	tawcroot_owners_unpin(pin);
	return rv;
}

/* ---- apps ----------------------------------------------------------------- */

#define USER_RANGE_   100000u  /* uid = user * 100000 + app id */
#define FIRST_APP_ID_ 10000u
#define AID_MEDIA_RW_ 1023u
#define AID_ALL_FILES_ 1077u  /* external_storage: MANAGE_EXTERNAL_STORAGE */
#define AID_ANY_DATA_ 1078u   /* ext_data_rw */
#define AID_ANY_OBB_ 1079u    /* ext_obb_rw */

static int is_app(const tawc_identity *id)
{
	return id->fsuid % USER_RANGE_ >= FIRST_APP_ID_ && !in_groups(id, AID_MEDIA_RW_);
}

int tawcroot_owners_confined(void)
{
	int programs = (tawcroot_tune & TAWC_TUNE_APPS_RO) != 0;
	if (!programs && !tawcroot_view_has_shared()) return 0;
	tawc_identity id;
	tawcroot_identity_get(&id);
	return programs ? id.fsuid % USER_RANGE_ >= FIRST_APP_ID_ : is_app(&id);
}

/* An app looks into a public folder of its user. Android filters the list: an app without a media permission sees the files
 * it made itself, and those we do not tell apart, so here it sees none. A refusal is not what apps expect there; some end.
 * The empty folder lies in the storage itself, beside the users' folders: whoever holds it is under the rule as before. */
static long as_empty(int base_fd, char *suffix, size_t cap)
{
	struct stat st;
	if (cap < sizeof TAWCROOT_SHARED_EMPTY ||
	    TAWC_RAW(TAWC_SYS_fstatat, base_fd, (long)suffix, (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0) || !S_ISDIR(st.st_mode) ||
	    TAWC_RAW(TAWC_SYS_fstatat, base_fd, (long)TAWCROOT_SHARED_EMPTY, (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0) ||
	    !S_ISDIR(st.st_mode))
		return TAWC_EACCES;
	memcpy(suffix, TAWCROOT_SHARED_EMPTY, sizeof TAWCROOT_SHARED_EMPTY);
	return 0;
}

long tawcroot_owners_shared(int base_fd, char *suffix, size_t cap, int write)
{
	tawc_identity id;
	tawcroot_identity_get(&id);
	if (!is_app(&id)) return 0;

	/* USER / Android / KIND / NAME: the ends of the first four names. */
	size_t end[4], n = 0, i = 0;
	while (n < 4 && suffix[i]) {
		while (suffix[i] && suffix[i] != '/') i++;
		end[n++] = i;
		while (suffix[i] == '/') i++;
	}
	if (n >= 1) {
		uint32_t user = 0;
		for (size_t k = 0; k < end[0]; k++) {
			if (suffix[k] < '0' || suffix[k] > '9' || k > 5) return TAWC_EACCES;
			user = user * 10 + (uint32_t)(suffix[k] - '0');
		}
		if (user != id.fsuid / USER_RANGE_) return TAWC_EACCES;
	}
	/* Android puts an app in this group when it holds "access to all files": the storage and the download provider. */
	int all = n && in_groups(&id, AID_ALL_FILES_);
	if (n >= 2 && !(end[1] - end[0] == 8 && tawc_starts_with(suffix + end[0], "/Android")))
		return all ? 0 : write ? TAWC_EACCES : as_empty(base_fd, suffix, cap);
	if (n < 3) return write ? TAWC_EACCES : 0;   /* "Android" under another name would have no rule */
	const char *kind = suffix + end[1];
	size_t kl = end[2] - end[1];
	int data = kl == 5 && tawc_starts_with(kind, "/data"), obb = kl == 4 && tawc_starts_with(kind, "/obb");
	if (all && ((!data && !obb) || in_groups(&id, data ? AID_ANY_DATA_ : AID_ANY_OBB_))) return 0;
	if (n < 4 || !(data || obb || (kl == 6 && tawc_starts_with(kind, "/media")))) return TAWC_EACCES;

	char own[320];
	if (end[3] >= sizeof own) return TAWC_EACCES;
	memcpy(own, suffix, end[3]);
	own[end[3]] = 0;
	struct stat st;
	if (TAWC_RAW(TAWC_SYS_fstatat, base_fd, (long)own, (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0)) return TAWC_EACCES;
	if (!S_ISDIR(st.st_mode)) return TAWC_EACCES;
	return (uint32_t)owner_of((uint64_t)st.st_dev, (uint64_t)st.st_ino) == id.fsuid ? 0 : TAWC_EACCES;
}

long tawcroot_owners_apps(void)
{
	if (!(tawcroot_tune & TAWC_TUNE_APPS_RO)) return 0;
	tawc_identity id;
	tawcroot_identity_get(&id);
	return id.fsuid == 0 || id.fsuid == 1000 /* system */ || id.fsuid == 1082 /* artd */ ? 0 : TAWC_EACCES;
}

int tawcroot_owners_mine(int fd)
{
	struct stat st;
	if (TAWC_RAW(TAWC_SYS_fstat, fd, (long)&st, 0, 0, 0, 0)) return 0;
	tawc_identity id;
	tawcroot_identity_get(&id);
	return (uint32_t)owner_of((uint64_t)st.st_dev, (uint64_t)st.st_ino) == id.fsuid;
}

/* ---- the folders of a user ------------------------------------------------ */

#define PR_GET_NAME_ 16
#define NOTES_ 8   /* lines of one process */

static const char *const user_places[] = {
	"data/user", "data/user_de", "data/system_ce", "data/system_de", "data/misc_ce", "data/misc_de", "data/vendor_ce", "data/vendor_de",
};

/* What another program says about itself: at most `cap` bytes, one word. */
static void add_name(char *line, size_t cap, size_t *n, const char *s, size_t len)
{
	size_t from = *n;
	for (size_t i = 0; i < len && s[i] && *n + 1 < cap; i++) line[(*n)++] = s[i] > ' ' && s[i] < 127 ? s[i] : '_';
	if (*n == from && *n + 1 < cap) line[(*n)++] = '-';
	line[*n] = 0;
}

static void note(const char *what, long error, const struct tawcroot_user_dir *u)
{
	static uint32_t pid_, seen[NOTES_];
	uint32_t pid = (uint32_t)TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0), key = 2166136261u;
	if (__atomic_exchange_n(&pid_, pid, __ATOMIC_ACQ_REL) != pid) memset(seen, 0, sizeof seen);   /* a child has its own */
	for (const char *c = u->user; *c; c++) key = (key ^ (uint8_t)*c) * 16777619u;
	for (const char *c = what; *c; c++) key = (key ^ (uint8_t)*c) * 16777619u;
	key = (key ^ (uint32_t)(u->place + 1) << 8) * 16777619u | 1;
	int k = 0;
	while (k < NOTES_) {
		uint32_t was = 0;
		if (__atomic_compare_exchange_n(&seen[k], &was, key, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) break;
		if (was == key) return;
		k++;
	}
	if (k == NOTES_) return;

	char line[320], name[64];
	size_t n = 0;
	long now[2] = { 0, 0 };
	tawc_identity id;
	tawcroot_identity_get(&id);
	(void)TAWC_RAW(TAWC_SYS_clock_gettime, 0 /* CLOCK_REALTIME */, (long)now, 0, 0, 0, 0);
	(void)tawc_str_append_dec(line, sizeof line, &n, now[0]);
	(void)tawc_str_append(line, sizeof line, &n, " ");
	(void)tawc_str_append(line, sizeof line, &n, what);
	if (error) (void)tawc_str_append_dec(line, sizeof line, &n, error);
	(void)tawc_str_append(line, sizeof line, &n, " /");
	(void)tawc_str_append(line, sizeof line, &n, user_places[u->place]);
	(void)tawc_str_append(line, sizeof line, &n, "/");
	(void)tawc_str_append(line, sizeof line, &n, u->user);
	(void)tawc_str_append(line, sizeof line, &n, " uid ");
	(void)tawc_str_append_dec(line, sizeof line, &n, (long)id.fsuid);
	(void)tawc_str_append(line, sizeof line, &n, " pid ");
	(void)tawc_str_append_dec(line, sizeof line, &n, (long)pid);
	(void)tawc_str_append(line, sizeof line, &n, " program ");
	long fd = tawc_openat(AT_FDCWD, "/proc/self/cmdline", O_RDONLY | O_CLOEXEC, 0), got = 0;
	if (fd >= 0) {
		got = tawc_read((int)fd, name, sizeof name);
		tawc_close((int)fd);
	}
	add_name(line, sizeof line - 40, &n, name, got > 0 ? (size_t)got : 0);
	(void)tawc_str_append(line, sizeof line, &n, " thread ");
	memset(name, 0, sizeof name);
	(void)TAWC_RAW(TAWC_SYS_prctl, PR_GET_NAME_, (long)name, 0, 0, 0, 0);
	add_name(line, sizeof line - 2, &n, name, 16);
	(void)tawc_str_append(line, sizeof line, &n, k == NOTES_ - 1 ? "+\n" : "\n");

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct stat st;
	if (in_store(scratch->buf[0], TAWCROOT_USER_DIRS_LOG)) return;
	fd = tawc_openat(AT_FDCWD, scratch->buf[0], O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) return;
	if (!TAWC_RAW(TAWC_SYS_fstat, fd, (long)&st, 0, 0, 0, 0) && st.st_size < TAWCROOT_USER_DIRS_MAX) tawc_write((int)fd, line, n);
	tawc_close((int)fd);
}

long tawcroot_user_dir_ask(int dirfd, const char *path, char *buf, struct tawcroot_user_dir *u)
{
	u->place = -1;
	if (!(tawcroot_tune & TAWC_TUNE_USER_DIRS)) return 0;
	size_t end = tawc_strlen(path);
	while (end && path[end - 1] == '/') end--;
	size_t at = end;
	while (at && path[at - 1] >= '0' && path[at - 1] <= '9') at--;
	if (at == end || (at && path[at - 1] != '/') || end >= TAWCROOT_PATH_SCRATCH_SIZE) return 0;

	struct stat up, st;
	memcpy(buf, path, at);
	buf[at] = 0;
	if (TAWC_RAW(TAWC_SYS_fstatat, dirfd, (long)(at ? buf : "."), (long)&up, 0, 0, 0)) return 0;
	int place = -1;
	for (size_t i = 0; place < 0 && i < sizeof user_places / sizeof *user_places; i++)
		if (!TAWC_RAW(TAWC_SYS_fstatat, tawcroot_rootfs_fd, (long)user_places[i], (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0) &&
		    st.st_ino == up.st_ino && st.st_dev == up.st_dev)
			place = (int)i;
	if (place < 0) return 0;

	memcpy(buf, path, end);
	buf[end] = 0;
	if (!TAWC_RAW(TAWC_SYS_fstatat, dirfd, (long)buf, (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0)) return TAWC_EEXIST;
	size_t n = end - at < sizeof u->user ? end - at : sizeof u->user - 1;
	memcpy(u->user, path + at, n);
	u->user[n] = 0;
	u->place = place;
	tawc_identity id;
	tawcroot_identity_get(&id);
	if (!id.fsuid) return 0;
	note("refused", 0, u);
	return TAWC_EACCES;
}

void tawcroot_user_dir_made(const struct tawcroot_user_dir *u)
{
	/* User 0 is made before Android writes down any user. */
	if (u->place < 0 || (u->user[0] == '0' && !u->user[1])) return;
	/* Android replaces the first file by way of the two others: a moment without it is no removal. */
	static const char *const files[] = { ".xml", ".xml.backup", ".xml.reservecopy" };
	long error = 0;
	for (size_t i = 0; i < sizeof files / sizeof *files; i++) {
		char path[96];
		size_t n = 0;
		struct stat st;
		if (tawc_str_append(path, sizeof path, &n, "data/system/users/") || tawc_str_append(path, sizeof path, &n, u->user) ||
		    tawc_str_append(path, sizeof path, &n, files[i]))
			return;
		long e = TAWC_RAW(TAWC_SYS_fstatat, tawcroot_rootfs_fd, (long)path, (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0);
		if (!e) return;
		if (e != TAWC_ENOENT) error = e;
	}
	note(error ? "made-user-unknown" : "made-user-gone", error, u);
}
