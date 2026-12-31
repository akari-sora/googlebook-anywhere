/* Filesystem syscall handlers — phase 1.
 *
 * Path-bearing syscall handlers, dispatched from the SIGSYS handler.
 * Each handler:
 *   1. Pulls the guest path through `process_vm_readv` (EFAULT-safe).
 *   2. Translates via tawcroot_path_translate(...mode), which folds
 *      `..`, clamps at root, applies the well-known-symlink memo
 *      (mode-gated for sole-component leaves), and resolves bind
 *      mounts.
 *   3. Issues the host syscall against (base_fd, suffix). Symlink
 *      resolution is left to the kernel for the leaf component, with
 *      tawcroot_path_resolve_symlinks pre-walking non-leaf in-rootfs
 *      symlinks so absolute targets fold back through the bind table.
 *      We deliberately do NOT use openat2 with RESOLVE_IN_ROOT: when
 *      base_fd is a bind src dirfd, RESOLVE_IN_ROOT re-roots an
 *      absolute symlink target at the bind src, breaking symlinks
 *      whose target lives in a different bind (e.g. Android's
 *      /system/lib64/libc.so → /apex/com.android.runtime/lib64/bionic/
 *      libc.so).
 *
 * Argument shape per arch is in tawcroot_syscall_args (see arch.h):
 *   args.a = arg0 (kernel reg 0), .b = arg1, ...
 *
 * Dirfd handling: for *at variants with a non-AT_FDCWD `dirfd` and a
 * relative path, we pass `dirfd` through to the kernel verbatim
 * (see translate_at) so resolution honours the dirfd's
 * inode — needed for gpg/pacman-key-style openat(homedir_fd, "name").
 * Relative paths containing `..` are first lifted to guest-absolute
 * via /proc/self/fd/<dirfd> so the rootfs prefix clamps the escape.
 */

#include <stddef.h>
#include <stdint.h>

#include <sys/stat.h>

#include "cgroup.h"
#include "mounts.h"
#include "uts.h"
#include "dispatch.h"
#include "errno_neg.h"
#include "binder.h"
#include "gamepad.h"
#include "rhkbd.h"
#include "fdtab.h"
#include "handler.h"
#include "identity.h"
#include "namespace.h"
#include "owners.h"
#include "io.h"
#include "linkobjs.h"
#include "linkstore.h"
#include "path.h"
#include "pathcache.h"
#include "path_scratch.h"
#include "proc_shadow.h"
#include "raw_sys.h"
#include "rescue.h"
#include "shm.h"
#include "syscalls_fs.h"
#include "stats.h"
#include "sysnr.h"
#include "tawc_string.h"
#include "tawc_uapi.h"
#include "tune.h"
#include "usercopy.h"

/* Classify an already-fetched local path as a `/dev/shm` intercept.
 *   NONE — not shm (fall through to normal translation)
 *   NAME — `/dev/shm/<name>` (*name_out points into `local_path`)
 *   DIR  — `/dev/shm` directory itself
 * Callers fetch the guest string once (fetch_guest_path) and classify
 * that copy — the same bytes later reach the translator, so a racing
 * guest thread can't swap the path between classification and use. */
enum { SHM_PEEK_NONE = 0, SHM_PEEK_NAME = 1, SHM_PEEK_DIR = 2 };
static int classify_shm(const char *local_path, const char **name_out)
{
	*name_out = tawcroot_shm_match(local_path);
	if (*name_out || tawcroot_shm_is_dir(local_path)) {
		/* An explicit host bind owns the complete filesystem namespace,
		 * including directory walks, linkat and independent processes.
		 * Do not split it between real files and the private memfd table. */
		for (size_t i = 0; i < tawcroot_n_binds; ++i)
			if (tawcroot_binds[i].active &&
			    tawc_streq(tawcroot_binds[i].dst, "dev/shm"))
				return SHM_PEEK_NONE;
	}
	if (*name_out) return SHM_PEEK_NAME;
	if (tawcroot_shm_is_dir(local_path)) return SHM_PEEK_DIR;
	return SHM_PEEK_NONE;
}

/* Classify an already-fetched guest path as a /proc shadow, retrying
 * through fd-relative composition when the absolute form missed —
 * without it, fstatat(proc_dirfd, "version", ...) still reaches the
 * denied inode. `path` is the fetched copy (scratch->buf[0]); the
 * composed form lands in scratch->buf[2], untouched by translate_local
 * (which uses slots 0 and 1). Returns a TAWCROOT_PROC_SHADOW_* kind.
 *
 * One helper, four call sites (openat + the three metadata handlers),
 * so the open and metadata surfaces cannot drift on the fd-relative
 * form the way they once drifted on the absolute one. */
static int proc_shadow_classify_at(struct tawcroot_path_scratch *scratch,
				   int dirfd, const char *path)
{
	int kind = tawcroot_proc_shadow_classify(path);
	if (kind != TAWCROOT_PROC_SHADOW_NONE) return kind;
	if (dirfd == AT_FDCWD || path[0] == '/' ||
	    !tawcroot_could_be_proc_relative(path))
		return TAWCROOT_PROC_SHADOW_NONE;
	char *composed = scratch->buf[2];
	if (tawcroot_compose_fd_relative(dirfd, path, composed,
					 TAWCROOT_PATH_SCRATCH_SIZE) <= 0)
		return TAWCROOT_PROC_SHADOW_NONE;
	return tawcroot_proc_shadow_classify(composed);
}

/* Classify /proc/<ours>/exe through the same fd-relative surface as the
 * shadow files. Android's realpath() opens /proc/self/exe with O_PATH,
 * fstats that fd, then readlinks /proc/self/fd/<n> and stats the result.
 * Returning an fd for tawcroot's kernel executable while only rewriting the
 * link text makes that inode comparison fail, so Android's linker falls back
 * to the literal "/proc/self/exe" and misses its linkerconfig section. */
static int proc_exe_classify_at(struct tawcroot_path_scratch *scratch,
				int dirfd, const char *path)
{
	int kind = tawcroot_proc_exe_classify(path);
	if (kind != TAWCROOT_PROC_EXE_NONE) return kind;
	if (dirfd == AT_FDCWD || path[0] == '/' ||
	    !tawcroot_could_be_proc_relative(path))
		return TAWCROOT_PROC_EXE_NONE;
	char *composed = scratch->buf[2];
	if (tawcroot_compose_fd_relative(dirfd, path, composed,
					 TAWCROOT_PATH_SCRATCH_SIZE) <= 0)
		return TAWCROOT_PROC_EXE_NONE;
	return tawcroot_proc_exe_classify(composed);
}

/* Fetch the guest path once into scratch->buf[slot] for a handler that
 * classifies intercepts before translating. Returns 0 / -errno. */
static long fetch_guest_path(struct tawcroot_path_scratch *scratch, int slot,
			     const char *guest_path)
{
	long n = tawc_copy_string_from_guest(scratch->buf[slot],
					     TAWCROOT_PATH_SCRATCH_SIZE,
					     guest_path);
	return n < 0 ? n : 0;
}

/* AT_EMPTY_PATH support: returns 1 when `gpath` is NULL or "", 0 when
 * non-empty, -EFAULT on an unreadable guest pointer. Peeks a single
 * byte — tawc_copy_string_from_guest with a tiny cap would return
 * -ENAMETOOLONG for any real path, mis-firing on legitimate input. */
static long guest_path_is_empty(const char *gpath)
{
	if (!gpath) return 1;
	char first = -1;
	long pe = tawc_copy_from_guest(&first, 1, gpath);
	if (pe < 0) return pe;
	return first == 0;
}

/* A translated guest path, ready to issue against the host: pass `fd`
 * as the *at dirfd and `path` as the pathname. `is_root` is set when
 * the guest path resolved to the directory `fd` itself; `path` is then
 * "" and the caller picks its syscall's semantics for that case ("."
 * for most, AT_EMPTY_PATH, or a direct errno). */
struct fs_path {
	int         fd;
	int         is_root;
	int         ro;    /* result.ro mirror — fidelity only (statfs,
	                    * linkat src), never enforcement. 0 on the
	                    * dirfd-passthrough branch (outside-view fds
	                    * aren't ours to police). */
	const char *path;
};

/* Forward decl — body later in the file. Uses scratch buffers `slot`
 * and `slot + 1`; `out->path` points into `slot + 1`. */
static long translate_at(struct tawcroot_path_scratch *scratch, int slot,
			 int dirfd, const char *guest_path,
			 tawcroot_path_mode mode, tawcroot_path_intent intent,
			 struct fs_path *out);
static long translate_local(struct tawcroot_path_scratch *scratch, int slot,
			    int dirfd, tawcroot_path_mode mode,
			    tawcroot_path_intent intent,
			    struct fs_path *out);
static void decorate_stat(struct stat *st);

static inline int cgroup_on(void)
{
	return (tawcroot_namespace.session & TAWC_NS_CGROUP) != 0;
}

/* Cheap pre-check before tawcroot_cgroup_locate: a "cgroup.*" leaf. */
static int is_cgroup_leaf(const char *p)
{
	const char *leaf = p;
	for (const char *q = p; *q; ++q) if (*q == '/') leaf = q + 1;
	return tawc_starts_with(leaf, "cgroup.");
}

/* Pick the resolution mode for an openat based on the kernel flags.
 * O_NOFOLLOW + O_PATH means "don't follow the leaf even if it's a
 * symlink". Kernel O_CREAT semantics split on O_EXCL:
 *   - O_CREAT|O_EXCL never follows the leaf (an existing symlink —
 *     even dangling — is EEXIST), so the leaf must reach the kernel
 *     un-resolved: PARENT_CREATE.
 *   - plain O_CREAT FOLLOWS an existing leaf symlink (and creates at
 *     the target of a dangling one). PARENT_CREATE here let the host
 *     kernel chase an absolute symlink target against the HOST root —
 *     `open("/etc/resolv.conf", O_WRONLY|O_CREAT)` with the usual
 *     resolv.conf → /run/... symlink wrote outside the rootfs view.
 *     FOLLOW makes our resolver walk (and clamp) the leaf; a missing
 *     leaf stops the resolver early and the kernel creates it.
 * (O_NOFOLLOW / O_CREAT are arch-specific bits — pulled from
 * <linux/fcntl.h> at the top of this file.) */
static tawcroot_path_mode openat_mode(int flags)
{
	if (flags & O_NOFOLLOW) return TAWCROOT_PATH_NOFOLLOW;
	if (flags & O_CREAT)
		return (flags & O_EXCL) ? TAWCROOT_PATH_PARENT_CREATE
					: TAWCROOT_PATH_FOLLOW;
	return TAWCROOT_PATH_FOLLOW;
}

/* See syscalls_fs.h. Non-static so the cleat unit table can exercise
 * it directly. */
tawcroot_path_intent tawcroot_openat_intent(int flags)
{
	if (flags & O_PATH) return TAWCROOT_PATH_INTENT_READ;
	if (flags & O_CREAT) return TAWCROOT_PATH_INTENT_CREATE;
	if ((flags & O_ACCMODE) != O_RDONLY)
		return TAWCROOT_PATH_INTENT_WRITE;
	if (flags & O_TRUNC)
		return TAWCROOT_PATH_INTENT_WRITE;
	return TAWCROOT_PATH_INTENT_READ;
}

/* ---- Read-only binds, stage 2: fd-based metadata residue ----------
 *
 * Path-layer enforcement (the central check in path_orchestrate.c,
 * plus its impure companions in tawcroot_path_translate — the /proc
 * magic-link check and the missing-target errno fidelity, see path.c)
 * and the kernel's fd-access-mode backstop cover every write spelled
 * as an in-view path. What's left is syscalls that mutate METADATA
 * through an fd legitimately opened read-only through an RO bind
 * (fchmod/fchown/futimens/f*xattr). All cold; the verdict is kernel
 * ground truth at call time — readlink /proc/self/fd/<n>, longest-
 * prefix-match against the RO bind srcs — no taint table, nothing to
 * propagate, works for inherited and SCM_RIGHTS-passed fds. */

/* 1 iff `fd`'s kernel-side path lies in an RO part of the view.
 * `opath_passes`: the callers whose raw syscall EBADFs an O_PATH fd
 * (fchmod/fchown/f*xattr) pass 1 so the kernel produces that errno
 * instead of a wrong EROFS; utimensat(fd, NULL) is the one metadata
 * write that legitimately operates on O_PATH fds and passes 0. */
static int fd_in_ro_bind(int fd, int opath_passes)
{
	if (!tawcroot_view_has_ro()) return 0;
	if (opath_passes) {
		long fl = tawc_fcntl(fd, F_GETFL, 0);
		if (fl >= 0 && (fl & O_PATH)) return 0;
	}
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *hostp = scratch->buf[0];
	tawcroot_stats_event(TAWCROOT_EV_RO_BIND_FD);
	long n = tawcroot_proc_fd_to_host_path(fd, hostp,
					       TAWCROOT_PATH_SCRATCH_SIZE);
	if (n <= 0) return 0;
	return tawcroot_host_path_in_ro_bind(hostp, (size_t)n);
}

/* 0, or why this descriptor does not change its file's mode, times or
 * attributes: a read-only bind, or a file lent to an app to be read. */
static long fd_change_refused(int fd, int opath_passes)
{
	if (fd_in_ro_bind(fd, opath_passes)) return TAWC_EROFS;
	return tawcroot_fd_only_lent(fd) ? TAWC_EPERM : 0;
}

/* Probe (dirfd, path)'s leaf for an emulated name and open the OBJECT
 * with the guest's flags. One helper for handle_openat's two NOFOLLOW
 * shapes (O_PATH pre-probe / reactive post-ELOOP) so their flag
 * handling can't diverge. O_CREAT/O_EXCL are masked off the object
 * open — resolver-side store writes don't exist in any mode; -ENOENT
 * (not a token, or a dangling one) tells the caller to keep the name's
 * plain-symlink behavior, visible and unlinkable for cleanup. */
static long open_emulated_leaf(int dirfd, const char *path, int flags,
			       int mode)
{
	char tok[TAWCROOT_LINK_TOKEN_MAX];
	if (tawcroot_link_leaf_token(dirfd, path, tok, sizeof tok) != 1)
		return TAWC_ENOENT;
	return tawc_openat(tawcroot_store_link_fd, tok,
			   flags & ~(O_CREAT | O_EXCL), mode);
}

static long handle_openat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	int flags = (int)args->c;
	int mode  = (int)args->d;
	if (!gpath) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *path = scratch->buf[0];
	long fe = fetch_guest_path(scratch, 0, gpath);
	if (fe) return fe;
	/* Following /proc/<ours>/exe must open the guest executable inode, not
	 * libtawcroot.so (the kernel executable of the manual-loader process).
	 * Keep O_NOFOLLOW untouched: O_PATH|O_NOFOLLOW must still describe the
	 * procfs magic-link object itself, and plain O_NOFOLLOW keeps the kernel's
	 * normal ELOOP behavior. The replacement then follows the ordinary open
	 * path below, preserving flags, RO checks and ownership decoration. */
	if (!(flags & O_NOFOLLOW) && tawcroot_guest_exe_path_len > 0 &&
	    proc_exe_classify_at(scratch, dirfd, path) ==
		    TAWCROOT_PROC_EXE_SELF) {
		long n = tawc_str_copy(path, TAWCROOT_PATH_SCRATCH_SIZE,
				       tawcroot_guest_exe_path);
		if (n < 0) return n;
		dirfd = AT_FDCWD;
	}
	long rhkbd = tawcroot_rhkbd_open(dirfd, path, flags);
	if (rhkbd != TAWC_ENOSYS) return rhkbd;
	long gamepad = tawcroot_gamepad_open(dirfd, path, flags);
	if (gamepad != TAWC_ENOSYS) return gamepad;
	long binder = tawcroot_binder_open(dirfd, path, flags);
	if (binder != TAWC_ENOSYS) return binder;
	long nsfd = tawcroot_namespace_open(path, flags);
	if (nsfd != TAWC_ENOSYS) return nsfd;
	long pf = tawcroot_namespace_proc_open(path, flags);
	if (pf != TAWC_ENOSYS) return pf;
	if (tawcroot_namespace.init_pid) {
		pf = tawcroot_mounts_proc_open(path, flags);
		if (pf != TAWC_ENOSYS) return pf;
		pf = tawcroot_uts_proc_open(path, flags);
		if (pf != TAWC_ENOSYS) return pf;
	}
	if (cgroup_on()) {
		long cg = tawcroot_cgroup_proc_open(path, flags);
		if (cg != TAWC_ENOSYS) return cg;
	}

	/* /proc/self/maps and /proc/<our-pid>/maps: synthesize a shadow fd
	 * backed by a memfd containing the kernel's maps output with each
	 * path field reverse-translated through the rootfs/bind tables.
	 * Without this, sandboxes that grep their own maps (Mozilla's, ld.so
	 * $ORIGIN resolvers, crash handlers) see host paths the guest's
	 * world view doesn't contain.
	 *
	 * /proc/sys/kernel/overflow{uid,gid}: synthesize a memfd holding
	 * the Linux-conventional "65534\n". Android's SELinux denies the
	 * untrusted_app domain any read under /proc/sys/kernel, so bwrap
	 * (which reads both sysctls before unshare(CLONE_NEWUSER) to set up
	 * its uid/gid maps) bails with a stderr message that doesn't match
	 * glycin's "namespace setup failed" autodetect substrings.
	 * Synthesizing here lets bwrap proceed to the unshare, fail with
	 * the substring glycin recognizes, and trigger its NotSandboxed
	 * fallback. See docs/tawcroot/path-translation.md "More /proc reverse-translation
	 * paths" for the wider context.
	 *
	 * /proc/stat, /proc/version, /proc/uptime, /proc/loadavg: same
	 * SELinux story, different casualties — procps needs `btime`,
	 * LibreOffice's oosplash hard-exits when /proc/version is missing,
	 * `uptime`/`w`/`top` want the other two. See the synthesizers.
	 *
	 * /proc/bus/pci/devices: synthesize an empty memfd. Android exposes
	 * the file as an unreadable placeholder (`-?????????`); opening it
	 * returns EACCES. libpci's procfs back-end calls its default
	 * error handler — `exit(1)` — on that, killing whatever dlopen'd
	 * libpci.so.3. Mozilla's `glxtest` probe is the proximate consumer
	 * (called once per Firefox start to sniff the GPU); its non-zero
	 * exit force-disables HW_COMPOSITING and Firefox falls back to
	 * software WebRender + SHM. An empty file is the legitimate
	 * "no PCI devices visible" state libpci handles cleanly: callers
	 * see an empty device list, log "no GPU found via PCI", and
	 * continue to whatever non-PCI probe they have (eglQueryString
	 * for Mozilla). See notes/firefox.md "libpci probe".
	 *
	 * Only intercept O_RDONLY (no O_DIRECTORY, no O_PATH). Other flag
	 * combos fall through to normal translation so the kernel produces
	 * the conventional -ENOTDIR / O_PATH-fd behavior.
	 *
	 * Fd-relative form (proc_shadow_classify_at): openat(proc_dir_fd,
	 * "self/maps", ...) or openat(proc_dir_fd, "sys/kernel/overflowuid",
	 * ...). One extra readlinkat per non-AT_FDCWD relative O_RDONLY-ish
	 * open; only fires when the absolute classify didn't match. */
	if ((flags & O_ACCMODE) == O_RDONLY &&
	    (flags & O_DIRECTORY) == 0 &&
	    (flags & O_PATH) == 0) {
		int kind = proc_shadow_classify_at(scratch, dirfd, path);
		if (kind != TAWCROOT_PROC_SHADOW_NONE) {
			long shadow = tawcroot_proc_shadow_open(kind);
			/* The shadow memfds are created MFD_CLOEXEC.
			 * If the guest didn't ask for O_CLOEXEC, clear
			 * FD_CLOEXEC so the fd survives the guest's next
			 * exec like a real /proc file would. */
			if (shadow >= 0 && (flags & O_CLOEXEC) == 0)
				(void)tawc_fcntl((int)shadow, F_SETFD, 0);
			return shadow;
		}
	}

	const char *shm_name;
	if (classify_shm(path, &shm_name) == SHM_PEEK_NAME)
		return tawcroot_shm_open(shm_name, flags, mode);
	/* SHM_PEEK_DIR (open of /dev/shm itself) falls through; the
	 * translator returns -ENOENT, matching what a host with no
	 * /dev/shm dir would do. */

	/* Narrower-mode reopen of our own memfd via /proc/self/fd/<n>:
	 * SELinux denies it; see the retry below. Parsed before
	 * translation reuses the scratch. */
	int self_fd = -1;
	if ((flags & O_ACCMODE) != O_RDWR && tawc_starts_with(path, "/proc/"))
		self_fd = tawcroot_proc_self_fd_num(path);

	struct fs_path t;
	long e = translate_local(scratch, 0, dirfd, openat_mode(flags),
				 tawcroot_openat_intent(flags), &t);

	/* O_CREAT-on-existing-file fidelity: POSIX/Linux allow
	 * open(existing, O_RDONLY|O_CREAT) on an RO fs — the create is a
	 * no-op when the file exists. The classifier calls any O_CREAT a
	 * CREATE (refused like a write), so the central check EROFSes it;
	 * retry with O_CREAT dropped and READ intent when the flags are a
	 * write-free accmode without O_EXCL/O_TRUNC. A resulting ENOENT
	 * (nothing to open — the create WOULD have been needed) is
	 * rewritten to EROFS below, matching the kernel's create-on-RO-fs
	 * answer. The same retry also covers a magic-link EROFS from
	 * ro_check_proc_magic_link: O_RDONLY|O_CREAT on /proc/self/fd/<n>
	 * legitimately re-opens read-only once O_CREAT is dropped. The rule
	 * for installed apps (tune.h) refuses with EACCES: the same. */
	long creat_refused = 0;
	if ((e == TAWC_EROFS || e == TAWC_EACCES) && (flags & O_CREAT) && !(flags & O_EXCL) &&
	    (flags & O_ACCMODE) == O_RDONLY && !(flags & O_TRUNC)) {
		creat_refused = e;
		flags &= ~O_CREAT;
		e = translate_local(scratch, 0, dirfd, openat_mode(flags),
				    TAWCROOT_PATH_INTENT_READ, &t);
		if (e == TAWC_ENOENT) return creat_refused;
	}
	if (e) return e;

	/* Empty t.path → guest asked for "/" or for a bind dst's root.
	 * Pass "." so the kernel resolves it to the dir t.fd points at;
	 * this works on every kernel we target (AT_EMPTY_PATH on openat
	 * only landed in 6.6, kernel 5.4 device doesn't have it). */
	const char *p = t.is_root ? "." : t.path;

	/* Fake cgroupfs interface files (cgroup.h). */
	if (cgroup_on() && is_cgroup_leaf(p)) {
		char *rel = scratch->buf[2];
		if (tawcroot_cgroup_locate(t.fd, p, rel, TAWCROOT_PATH_SCRATCH_SIZE)) {
			long cg = tawcroot_cgroup_open(t.fd, p, flags, rel);
			if (cg != TAWC_ENOSYS) return cg;
		}
	}

	/* O_TMPFILE (plan stage 4). With O_EXCL ("will never be linked"):
	 * pure passthrough — anonymous file creation is allowed (only
	 * link is denied), fstat nlink 0 is exact, and a later linkat
	 * fails ENOENT in-kernel like the real thing. The linkable form
	 * needs a NAME the publish rename can move, so the file is
	 * created at <store>/tmp/<ino> and its fd returned; linkat
	 * detects tmp-resident sources by host path and publishes with
	 * one atomic NOREPLACE rename. O_CREAT alongside stays on the
	 * passthrough (kernel EINVAL); no store (EAGAIN sentinel) falls
	 * through too — scratch keeps working, publish degrades to the
	 * documented EXDEV. */
	if ((flags & TAWC_O_TMPFILE) == TAWC_O_TMPFILE &&
	    !(flags & (O_EXCL | O_CREAT)) &&
	    tawcroot_linkstore_state() != TAWCROOT_STORE_OFF &&
	    tawcroot_linkstore_state() != TAWCROOT_STORE_DEGRADED) {
		long tf = tawcroot_link_tmpfile_open(t.fd, p,
						     flags & ~TAWC_O_TMPFILE,
						     mode);
		if (tf != TAWC_EAGAIN) {
			/* It may get a name later (linkat): the entry has to be there by then.
			 * Behind the switch that also takes the entry of one that never gets one;
			 * with the switch off such a file has no owner of its own, as before. */
			if (tf >= 0 && (tawcroot_tune & TAWC_TUNE_OWNERS_GONE) && tawcroot_owners_on())
				tawcroot_owners_created_fd((int)tf);
			return tf;
		}
	}

	/* Hardlink emulation: the resolver followed an emulated name into
	 * the store. Plain O_CREAT through a *dangling* token (object lost
	 * to a partial host copy, a crashed-NEW window, or degraded mode)
	 * must NOT create a fresh uncounted object in link/ — return
	 * ENOENT, matching "not linked yet". A live object drops O_CREAT
	 * (it exists; a concurrent teardown then surfaces as ENOENT, same
	 * story). O_CREAT|O_EXCL never reaches here: PARENT_CREATE mode
	 * keeps the leaf un-resolved and the kernel EEXISTs the symlink. */
	if (t.fd == tawcroot_store_link_fd && tawcroot_store_link_fd >= 0 &&
	    (flags & O_CREAT)) {
		struct stat probe;
		if (TAWC_RAW(TAWC_SYS_fstatat, t.fd, (long)p, (long)&probe,
			     AT_SYMLINK_NOFOLLOW, 0, 0) != 0)
			return TAWC_ENOENT;
		flags &= ~(O_CREAT | O_EXCL);
	}

	/* Hardlink emulation, NOFOLLOW leaf. O_PATH|O_NOFOLLOW must be
	 * pre-probed: the kernel opens the token symlink itself (O_PATH
	 * opens symlinks — no ELOOP to react to), where the guest expects
	 * an O_PATH fd to the shared file. Opening the object instead is
	 * right for symlink objects too: an O_PATH fd to the symlink,
	 * exactly what a real hardlinked symlink gives. Plain O_NOFOLLOW
	 * is reactive (below): non-symlink hot paths pay nothing. */
	if ((flags & O_NOFOLLOW) && (flags & O_PATH) &&
	    tawcroot_store_link_fd >= 0 && !t.is_root) {
		long ofd = open_emulated_leaf(t.fd, p, flags, mode);
		if (ofd != TAWC_ENOENT) return ofd;
	}

	/* Plain openat — the kernel chases a leaf symlink against the
	 * process's actual fs root. Non-leaf in-rootfs symlinks are
	 * pre-folded by tawcroot_path_resolve_symlinks during translate
	 * (path_orchestrate.c), so by here `t.path` no longer contains
	 * unresolved rootfs-side directory components.
	 *
	 * We don't use openat2 with RESOLVE_IN_ROOT: that would clamp
	 * absolute symlink targets at t.fd, but when t.fd is a
	 * bind src dirfd a leaf symlink whose target points into a
	 * *different* bind (e.g. /system/lib64/libc.so →
	 * /apex/com.android.runtime/lib64/bionic/libc.so on Android)
	 * needs the kernel to follow through the host root, not the
	 * bind src. See test_prod_rootfs.c::prod_rootfs_cross_bind_abs_symlink
	 * and docs/tawcroot/path-translation.md "Cross-bind absolute symlinks". */
	/* --owners: an O_CREAT that actually creates records the creator. */
	int creating = 0;
	if (tawcroot_owners_on() && (flags & O_CREAT)) {
		struct stat probe;
		creating = (flags & O_EXCL) ||
			TAWC_RAW(TAWC_SYS_fstatat, t.fd, (long)p, (long)&probe,
				 AT_SYMLINK_NOFOLLOW, 0, 0) == TAWC_ENOENT;
	}
	long fd = tawc_openat(t.fd, p, flags, mode);
	if (creating && fd >= 0) tawcroot_owners_created_fd((int)fd);

	/* Android SELinux denies `open` on the app's memfds, so a guest
	 * can't get a read-only description of its own memfd (Firefox's
	 * HaveMemfd probe and freezable regions). Move a still-private
	 * memfd to a file and retry (shm.h). */
	if (fd == TAWC_EACCES && self_fd >= 0 &&
	    tawcroot_shm_migrate_guest_memfd(self_fd) == 0)
		fd = tawc_openat(t.fd, p, flags, mode);

	/* Reactive O_NOFOLLOW: the kernel just ELOOPed a leaf symlink; if
	 * it is an emulated name, open the object KEEPING O_NOFOLLOW — a
	 * regular object opens (the name "is" a regular file), a symlink
	 * object still ELOOPs, correctly. Dangling (ENOENT) returns the
	 * original ELOOP, matching a plain dangling symlink. */
	if (fd == TAWC_ELOOP && (flags & O_NOFOLLOW) &&
	    tawcroot_store_link_fd >= 0 && !t.is_root) {
		long ofd = open_emulated_leaf(t.fd, p, flags, mode);
		if (ofd != TAWC_ENOENT) return ofd;
	}
	/* See the O_CREAT retry above: the leaf turned out not to exist,
	 * so the create the guest asked for would have been real — refused. */
	if (creat_refused && fd == TAWC_ENOENT) return creat_refused;
	return fd;
}

/* Hardlink emulation, stat side. An emulated name is a symlink whose
 * target is the opaque `tawcroot:link:<token>` literal (linkstore.h).
 * NOFOLLOW stats must report the *object*: real mode, shared st_ino,
 * st_nlink from the sidecar count. Detection is reactive — only paid
 * when the leaf actually stat'd as a symlink (+1 readlinkat), so
 * non-symlink hot paths pay nothing.
 *
 * Returns 1 when `local` was replaced with the object's stat, 0 when
 * the entry is not an emulated name (or the object is missing — the
 * dangling name then keeps behaving as a plain symlink, which keeps it
 * visible and unlinkable for cleanup). */
static int stat_fixup_emulated(int fd, const char *path, struct stat *local)
{
	if (tawcroot_store_link_fd < 0) return 0;
	if (!S_ISLNK(local->st_mode)) return 0;
	char tok[TAWCROOT_LINK_TOKEN_MAX];
	if (tawcroot_link_leaf_token(fd, path, tok, sizeof tok) != 1)
		return 0;
	struct stat ost;
	long rv = TAWC_RAW(TAWC_SYS_fstatat, tawcroot_store_link_fd,
			   (long)tok, (long)&ost, AT_SYMLINK_NOFOLLOW, 0, 0);
	if (rv != 0) return 0;
	ost.st_nlink = (__typeof__(ost.st_nlink))
		tawcroot_link_count_for_stat(tok);
	*local = ost;
	return 1;
}

/* FOLLOW stats that landed in the store (the resolver mapped a token):
 * the kernel already stat'd the object; only st_nlink needs the
 * sidecar count. */
static void stat_fix_nlink_in_store(int fd, const char *path,
				    struct stat *local)
{
	if (fd != tawcroot_store_link_fd || tawcroot_store_link_fd < 0)
		return;
	local->st_nlink = (__typeof__(local->st_nlink))
		tawcroot_link_count_for_stat(path);
}

/* fd-based stats (fstat, AT_EMPTY_PATH fstatat/statx) of an open link
 * OBJECT need the sidecar count too. The plan first accepted fd-nlink
 * staying 1 ("no known consumer compares fd-nlink to path-nlink...
 * revisit only on evidence") — the evidence arrived immediately: GNU
 * tar CREATE registers hardlinks from the fstat of the fd it just
 * opened, not the fstatat it walked with, so an object fd reporting
 * nlink 1 silently dissolves hardlink structure at archive time (tar
 * stored both names with full data). Cost gates: only S_ISREG/S_ISLNK
 * with kernel nlink 1 ON THE STORE'S OWN FILESYSTEM (objects cannot
 * live elsewhere — skips /system binds, memfds) while a store is open,
 * and that the object inode set (linkobjs.h) cannot rule out, pays one
 * /proc/self/fd readlink; the sidecar read happens on actual store hits
 * only. Returns the count, or 0 for "not an object". */
static unsigned long fd_object_nlink(int fd, unsigned int mode,
				     unsigned long nlink, unsigned long dev,
				     uint64_t ino)
{
	if (tawcroot_store_link_fd < 0) return 0;
	if (nlink != 1 || dev != tawcroot_store_dev) return 0;
	if (!S_ISREG(mode) && !S_ISLNK(mode)) return 0;
	if (!tawcroot_linkobjs_maybe(ino)) return 0;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *hostp = scratch->buf[0];
	tawcroot_stats_event(TAWCROOT_EV_FSTAT_NLINK);
	long n = tawcroot_proc_fd_to_host_path(fd, hostp,
					       TAWCROOT_PATH_SCRATCH_SIZE);
	if (n <= 0) return 0;
	char tok[TAWCROOT_LINK_TOKEN_MAX];
	if (!tawcroot_link_host_path_token(hostp, tok, sizeof tok)) return 0;
	return tawcroot_link_count_for_stat(tok);
}

/* Decorate uid/gid in a kernel `struct stat` to look root-owned. The
 * member layout differs between x86_64 and aarch64 (see bionic's
 * __STAT64_BODY in <sys/stat.h>), but `st_uid` / `st_gid` are valid
 * member references on both. The struct is the kernel's `newfstatat`
 * output layout — bionic's `struct stat` is defined to match. */
static void decorate_stat(struct stat *st)
{
	if (tawcroot_owners_on()) {
		tawcroot_owners_stat(st);
		return;
	}
	if (tawcroot_identity_euid() != 0 && !(st->st_mode & 06000)) return;
	st->st_uid = 0;
	st->st_gid = 0;
}

/* Shared tail for the stat-shaped handlers: on kernel success,
 * decorate the kernel-filled `local` as root-owned and copy it to the
 * guest's out-pointer. Returns `rv` or the copy's -EFAULT. */
static long finish_stat(long rv, struct stat *local, struct stat *guest_out)
{
	if (rv != 0) return rv;
	decorate_stat(local);
	long ce = tawc_copy_to_guest(guest_out, local, sizeof *local);
	return ce < 0 ? ce : 0;
}

/* Hot stat paths let the kernel write the guest's buffer itself (it
 * validates the pointer and EFAULTs exactly as a native call would)
 * and fix the few faked fields in place, saving the process_vm_writev
 * per call. Touching the buffer right after a successful kernel write
 * is safe; only a sibling thread unmapping it in between could fault,
 * and that guest is racing its own syscall. */
static long finish_stat_direct(long rv, struct stat *guest_out)
{
	if (rv != 0) return rv;
	decorate_stat(guest_out);
	return 0;
}

static long handle_newfstatat(const tawcroot_syscall_args *args,
			      ucontext_t *uc)
{
	(void)uc;
	int    dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	struct stat *out = (struct stat *)(uintptr_t)args->c;
	int    flags = (int)args->d;

	if (!out) return TAWC_EFAULT;

	struct stat local;

	/* AT_EMPTY_PATH (kernel 6+ — used by io_uring + glibc fstat) means
	 * "stat the file referred to by dirfd". glibc's fstat() implements
	 * this as fstatat(fd, "", &st, AT_EMPTY_PATH) with a NON-NULL empty
	 * string, NOT a NULL pointer. Earlier we only short-circuited
	 * gpath==0; the gpath="" case fell through to translate_at
	 * which then translates the empty string against the kernel cwd
	 * and stats the wrong inode (cwd dir instead of dirfd). wc, which
	 * uses fstat() on its input fd to decide buffer strategy, then read
	 * stale size and segfaulted. We pass through as-is (the dirfd is
	 * the guest's, but we don't yet track guest fd
	 * provenance — the kernel will see whatever fd it is and stat the
	 * corresponding inode). */
	if (flags & AT_EMPTY_PATH) {
		long empty = guest_path_is_empty(gpath);
		if (empty < 0) return empty;
		if (empty) {
			if (tawcroot_fd_is_reserved(dirfd)) return TAWC_EBADF;
			long rv = TAWC_RAW(TAWC_SYS_fstatat, dirfd, (long)"",
					   (long)out, flags, 0, 0);
			if (rv == 0) {
				int pad = S_ISSOCK(out->st_mode)
					? tawcroot_gamepad_fd_slot(dirfd) : -1;
				if (pad >= 0) tawcroot_gamepad_stat(out, pad);
				unsigned long c = fd_object_nlink(
					dirfd, out->st_mode, out->st_nlink,
					(unsigned long)out->st_dev,
					(uint64_t)out->st_ino);
				if (c) out->st_nlink =
					(__typeof__(out->st_nlink))c;
			}
			return finish_stat_direct(rv, out);
		}
	}

	if (!gpath) return TAWC_EFAULT;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	long fe = fetch_guest_path(scratch, 0, gpath);
	if (fe) return fe;

	{
		const char *shm_name;
		int kind = classify_shm(scratch->buf[0], &shm_name);
		if (kind != SHM_PEEK_NONE) {
			long r = (kind == SHM_PEEK_NAME)
				? tawcroot_shm_stat_name(shm_name, &local)
				: (tawcroot_shm_stat_dir(&local), 0L);
			if (r < 0) return r;
			long ce = tawc_copy_to_guest(out, &local, sizeof local);
			if (ce < 0) return ce;
			return 0;
		}
	}

	/* /proc shadows. Without this the path would be translated and
	 * handed to the kernel, hitting the real (SELinux-denied) inode —
	 * so /proc/stat read fine but stat'ed EACCES, and LibreOffice,
	 * which only ever STATS /proc/version, never started. Flags don't
	 * matter: every shadowed path is a regular file, so
	 * AT_SYMLINK_NOFOLLOW makes no difference. */
	{
		int kind = proc_shadow_classify_at(scratch, dirfd,
						   scratch->buf[0]);
		if (kind != TAWCROOT_PROC_SHADOW_NONE) {
			long r = tawcroot_proc_shadow_stat(kind, &local);
			if (r < 0) return r;
			return finish_stat(0, &local, out);
		}
	}

	tawcroot_path_mode pmode = (flags & AT_SYMLINK_NOFOLLOW)
		? TAWCROOT_PATH_NOFOLLOW
		: TAWCROOT_PATH_FOLLOW;

	struct fs_path t;
	long e = translate_local(scratch, 0, dirfd, pmode,
				 TAWCROOT_PATH_INTENT_READ, &t);
	if (e) return e;

	const char *resolved = t.path;
	int         rv_flags = flags;
	if (t.is_root) {
		resolved = "";
		rv_flags |= AT_EMPTY_PATH;
	}

	long rv = TAWC_RAW(TAWC_SYS_fstatat, t.fd, (long)resolved,
			   (long)out, rv_flags, 0, 0);
	if (rv == 0) {
		int pad = tawcroot_gamepad_path_slot(dirfd, scratch->buf[0]);
		if (pad >= 0) tawcroot_gamepad_stat(out, pad);
		if (tawcroot_namespace_is_userns_link(scratch->buf[0]))
			out->st_ino = TAWCROOT_FAKE_USERNS_INO;
		if (pmode == TAWCROOT_PATH_NOFOLLOW)
			(void)stat_fixup_emulated(t.fd, t.path, out);
		else
			stat_fix_nlink_in_store(t.fd, t.path, out);
	}
	return finish_stat_direct(rv, out);
}

/* Fetch a guest-pointer path string into a stack-local buffer through
 * the EFAULT-safe usercopy helper, then translate. This is the front
 * door for every path-bearing handler — the path string is fetched
 * ONCE into scratch->buf[slot] and every later step (shm / proc-shadow
 * classification via translate_local callers, translation, *at issue)
 * works on that copy, so the guest cannot swap the string between
 * classification and use.
 *
 * `dirfd` is the *at-syscall's directory fd. When the guest passes a
 * non-AT_FDCWD dirfd AND the path is relative, the kernel's intent is
 * "resolve this relative to the dirfd's inode." The dirfd is one we
 * previously handed back from a translated openat, so its inode is
 * already inside the rootfs view — pass it through unchanged and let
 * the kernel do the resolution. Without this, `tawcroot_path_translate`
 * would resolve the relative path via the kernel's CWD and ignore the
 * dirfd, which gpg/pacman-key trips when they walk a homedir's contents
 * via openat(homedir_fd, "pubring.gpg", ...).
 *
 * Pass dirfd = -100 (AT_FDCWD) for non-*at syscalls (e.g. the legacy
 * x86_64 wrappers) — the relative-path branch then treats them as
 * "relative to cwd" and routes through full translation as before.
 *
 * `..` traversal in a fd-relative path is intercepted in
 * translate_at: the path is lifted to guest-absolute via
 * the dirfd's /proc/self/fd link, then path_translate's fold clamps
 * `..` at the rootfs root. Without that, the kernel walks `..` past
 * the dirfd freely and systemd's path_is_root_at probe (chase.c)
 * misclassifies the rootfs and aborts with
 * `Assertion 'path_is_absolute(p)' failed`. */
/* Honours the guest's dirfd for fd-relative resolution — see the big
 * comment above for why this matters. Returns `dirfd` itself in
 * `out->fd` and the literal guest-supplied path in `out->path` when
 * the kernel should resolve directly off `dirfd`.
 *
 * Special case: a relative path containing `..` would let the kernel
 * walk above the dirfd and leak the host filesystem when the dirfd
 * sits at the rootfs root.
 * Reproducer: systemd's `path_is_root_at(rootfs_fd, NULL)` opens
 * `(rootfs_fd, "..")`, gets the host's parent of the rootfs, compares
 * inodes against rootfs_fd, sees a mismatch, concludes "not at root",
 * and aborts with `Assertion 'path_is_absolute(p)' failed at chase.c`.
 * Lift these to the equivalent guest-absolute path via the dirfd's
 * /proc/self/fd link so tawcroot_path_fold_absolute clamps the `..`
 * at the rootfs boundary, mimicking real chroot(2) semantics. The lift
 * works for dirfds opened through a bind dst too: dirfd_to_guest_abs
 * reverse-translates bind-src host paths to /<bind.dst>/<remainder>,
 * and the second-pass tawcroot_path_translate routes back through the
 * bind so `..` clamps at the bind boundary. Outside-rootfs+outside-binds
 * fds (e.g. host /proc tree) still ENOENT and fall through to kernel
 * passthrough — there's nothing in our view to escape into. */
static int plain_name(const char *name)
{
	size_t n = 0;
	for (; name[n]; n++)
		if (name[n] == '/') return 0;
	return n && !(name[0] == '.' && (n == 1 || (n == 2 && name[1] == '.')));
}

/* With the switch fd_delete (tune.h) one plain name in a folder that is open is taken in that folder, as on Linux, also where the guest's
 * own tree is bound to a second place: /data/media, the shared storage. Not for a program that is held to a rule about paths (owners.h):
 * it keeps to the path the rule was asked about. Every other one gets it, the media provider too as long as tawc.apps_ro is off. */
static int by_handle_on(int dirfd, const char *name)
{
	return (tawcroot_tune & TAWC_TUNE_FD_DELETE) && dirfd != AT_FDCWD && plain_name(name) && !tawcroot_owners_confined();
}

/* Read access to one plain name under a dirfd the fd path cache vouches
 * for (fdpath.h): `abs` ("/" or "/a/b", from tawcroot_fd_to_guest_abs)
 * names a real directory of the current root reached without symlinks,
 * so resolving abs/name only concerns the leaf. When the leaf is not
 * followed, or the path cache knows it is not a symlink, and it lies
 * outside every bind, (dirfd, name) is what the full translation would
 * produce relative to the root — minus a userland walk over every
 * prefix and the kernel's re-walk from the root. Writes keep the root-
 * based route so mutations stamp the path cache. Returns 1 when `out`
 * was filled.
 *
 * `binds`: a leaf that is not followed may also lie in a bind of the
 * guest's own tree, but not be one's place itself. */
static int dirfd_leaf_shortcut(int dirfd, char *abs, size_t al,
			       const char *name, tawcroot_path_mode mode,
			       tawcroot_path_intent intent, int binds, char *suffix,
			       size_t suffix_cap, struct fs_path *out)
{
	if (intent != TAWCROOT_PATH_INTENT_READ ||
	    (mode != TAWCROOT_PATH_FOLLOW && mode != TAWCROOT_PATH_NOFOLLOW))
		return 0;
	size_t nl = 0;
	for (; name[nl]; nl++)
		if (name[nl] == '/') return 0;
	if (nl == 0 || nl >= suffix_cap ||
	    (name[0] == '.' && (nl == 1 || (nl == 2 && name[1] == '.'))))
		return 0;
	/* abs becomes the leaf's root-relative key. */
	size_t pos = al;
	if (abs[pos - 1] != '/' &&
	    tawc_str_append(abs, TAWCROOT_PATH_SCRATCH_SIZE, &pos, "/"))
		return 0;
	if (tawc_str_append(abs, TAWCROOT_PATH_SCRATCH_SIZE, &pos, name))
		return 0;
	const char *key = abs + 1;
	size_t kl = pos - 1;
	for (size_t i = 0; i < tawcroot_n_binds; i++) {
		const struct tawcroot_bind *b = &tawcroot_binds[i];
		if (!b->active) continue;
		if (b->dst_len == 0) return 0;
		if (kl >= b->dst_len && tawc_starts_with(key, b->dst) &&
		    (kl == b->dst_len ||
		     (key[b->dst_len] == '/' &&
		      !(binds && b->own && mode == TAWCROOT_PATH_NOFOLLOW && by_handle_on(dirfd, name)))))
			return 0;
	}
	if (mode == TAWCROOT_PATH_FOLLOW && !tawcroot_pathcache_known_plain(key))
		return 0;
	for (size_t i = 0; i <= nl; i++) suffix[i] = name[i];
	out->fd      = dirfd;
	out->is_root = 0;
	out->ro      = 0;
	tawcroot_rescue_note(dirfd, suffix);
	return 1;
}

static long translate_leaf(struct tawcroot_path_scratch *scratch, int slot,
			   int dirfd, tawcroot_path_mode mode,
			   tawcroot_path_intent intent, int binds,
			   struct fs_path *out)
{
	char  *path_buf   = scratch->buf[slot];
	char  *suffix     = scratch->buf[slot + 1];
	size_t suffix_cap = TAWCROOT_PATH_SCRATCH_SIZE;
	out->path = suffix;
	out->ro   = 0;

	if (dirfd != AT_FDCWD) {
		if (path_buf[0] != '/') {
			/* Reserved fds must behave as EBADF (fdtab.h
			 * contract) — without this, a guest could use our
			 * rootfs/bind O_PATH fds as resolution anchors.
			 * Absolute paths fall through: the kernel ignores
			 * dirfd entirely for those, even invalid ones. */
			if (tawcroot_fd_is_reserved(dirfd)) return TAWC_EBADF;
			/* Lift EVERY non-empty fd-relative path to guest-
			 * absolute via the dirfd's /proc/self/fd link, then
			 * run the full translator so the `..` clamp AND the
			 * symlink resolver apply (docs/tawcroot/path-translation.md
			 * §"Translation rules" item 4: escapes blocked for
			 * both absolute and relative requests). Earlier only
			 * paths containing `..` were lifted; a dotdot-free
			 * relative path went to the kernel verbatim, and any
			 * in-rootfs symlink with an absolute target along it
			 * was chased against the HOST root — e.g.
			 * openat(etc_fd, "resolv.conf") with resolv.conf →
			 * /run/resolv.conf landed on the host's /run.
			 * Cost: one fstat per *at call with a relative path
			 * and real dirfd once fdpath.h has the dirfd cached;
			 * a /proc/self/fd readlink otherwise.
			 *
			 * The lift resolves via the dirfd's CURRENT path, so
			 * a dirfd whose directory was renamed/unlinked after
			 * open diverges from kernel inode-based resolution —
			 * same trade proot makes. */
			if (path_buf[0] != 0) {
				TAWCROOT_PATH_SCRATCH_AUTO(lift);
				char *abs = lift->buf[0];
				tawcroot_stats_event(TAWCROOT_EV_DIRFD_LIFT);
				long al = tawcroot_fd_to_guest_abs(dirfd, abs,
				                                   TAWCROOT_PATH_SCRATCH_SIZE);
				if (al > 0 && dirfd_leaf_shortcut(
						dirfd, abs, (size_t)al,
						path_buf, mode, intent, binds,
						suffix, suffix_cap, out))
					return 0;
				if (al >= 0) {
					abs[al] = 0;
					size_t pos = (size_t)al;
					long je = 0;
					if (abs[pos - 1] != '/')
						je = tawc_str_append(
							abs,
							TAWCROOT_PATH_SCRATCH_SIZE,
							&pos, "/");
					if (!je) je = tawc_str_append(
							abs,
							TAWCROOT_PATH_SCRATCH_SIZE,
							&pos, path_buf);
					if (je) return je;
					tawcroot_path_result r =
						tawcroot_path_translate(
							abs, suffix,
							suffix_cap, mode,
							intent);
					if (r.err) return r.err;
					out->fd      = r.base_fd;
					out->is_root = (suffix[0] == 0);
					out->ro      = r.ro;
					return 0;
				}
				/* Outside-rootfs dirfd (-ENOENT) or readlink
				 * failure: fall through to kernel-resolved
				 * passthrough. The kernel's resolution can't
				 * escape into the rootfs from outside it, so
				 * the leak this branch protects against
				 * doesn't apply. */
			}
			/* Empty path (kernel empty-path semantics must apply
			 * verbatim) or outside-view dirfd: kernel resolves
			 * off the dirfd. Copy path_buf into suffix so callers
			 * with one output buffer still work.
			 *
			 * is_root stays 0 even for an empty input: that flag
			 * means "the guest path TRANSLATED to the base_fd
			 * itself" (e.g. "/" or a bind root) and makes callers
			 * substitute "." / AT_EMPTY_PATH. A literally-empty
			 * guest path must instead reach the kernel verbatim so
			 * the kernel's own empty-path semantics apply: -ENOENT
			 * for most syscalls, the O_PATH-symlink magic for
			 * readlinkat(fd, ""). */
			long ce = tawc_str_copy(suffix, suffix_cap, path_buf);
			if (ce < 0) return ce;
			out->fd      = dirfd;
			out->is_root = 0;
			/* The one route the translator never sees, so record
			 * it for the DAC-override rescue here. */
			tawcroot_rescue_note(dirfd, suffix);
			return 0;
		}
		/* Absolute path: dirfd is ignored by the kernel; fall
		 * through to the normal translation. */
	}

	tawcroot_path_result r =
		tawcroot_path_translate(path_buf, suffix, suffix_cap, mode,
					intent);
	if (r.err) return r.err;
	out->fd      = r.base_fd;
	out->is_root = (suffix[0] == 0);
	out->ro      = r.ro;
	return 0;
}

static long translate_local(struct tawcroot_path_scratch *scratch, int slot,
			    int dirfd, tawcroot_path_mode mode,
			    tawcroot_path_intent intent,
			    struct fs_path *out)
{
	return translate_leaf(scratch, slot, dirfd, mode, intent, 1, out);
}

static long translate_at(struct tawcroot_path_scratch *scratch, int slot,
			 int dirfd, const char *guest_path,
			 tawcroot_path_mode mode, tawcroot_path_intent intent,
			 struct fs_path *out)
{
	long n = tawc_copy_string_from_guest(scratch->buf[slot],
					     TAWCROOT_PATH_SCRATCH_SIZE,
					     guest_path);
	if (n < 0) return n;
	return translate_local(scratch, slot, dirfd, mode, intent, out);
}


static long handle_readlinkat(const tawcroot_syscall_args *args,
			      ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	char       *buf   = (char *)(uintptr_t)args->c;
	int         size  = (int)args->d;
	/* Kernel checks bufsiz first: <= 0 is EINVAL, not EFAULT. */
	if (size <= 0) return TAWC_EINVAL;
	if (!gpath || !buf) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);

	/* Phase 2e: synthesize the /proc self-magic links.
	 *
	 *   - exe: the kernel's view points at libtawcroot.so; the guest
	 *     wants the path it originally asked us to exec.
	 *   - cwd: the kernel's link target is the HOST cwd; reverse-
	 *     translate through the same walk getcwd uses (and like
	 *     getcwd, refuse with -ENOENT rather than leak a host path
	 *     when the kernel cwd is outside the view).
	 *   - root is left to the kernel: we never kernel-chroot, so its
	 *     "/" answer is already what a guest expects, emulated
	 *     chroot included.
	 *
	 * The fd-relative case (readlinkat(proc_self_fd, "exe", ...)) is
	 * caught by re-composing through the dirfd's /proc/self/fd/<n>
	 * link. `link_cls` also remembers when the guest asked for some
	 * OTHER process's exe link, so the result-equality substitution
	 * below doesn't fire for it (every guest's kernel exe is the same
	 * libtawcroot.so — substituting would return the CALLER's exe
	 * path for a different process's link). */
	char *path = scratch->buf[0];
	long fe = fetch_guest_path(scratch, 0, gpath);
	if (fe) return fe;
	const char *cls = path;
	char *composed = scratch->buf[1];
	if (dirfd != AT_FDCWD && path[0] != '/' &&
	    tawcroot_could_be_proc_relative(path) &&
	    tawcroot_compose_fd_relative(dirfd, path, composed,
					 TAWCROOT_PATH_SCRATCH_SIZE) > 0)
		cls = composed;
	int link_cls = tawcroot_proc_link_classify(cls);
	if (link_cls == TAWCROOT_PROC_LINK_EXE_SELF &&
	    tawcroot_guest_exe_path_len > 0) {
		size_t len = tawcroot_guest_exe_path_len;
		if (len > (size_t)size) len = (size_t)size;
		long ce = tawc_copy_to_guest(buf,
			tawcroot_guest_exe_path, len);
		if (ce < 0) return ce;
		return (long)len;
	}
	if (link_cls == TAWCROOT_PROC_LINK_CWD) {
		/* `cls` may point into buf[1]; dead from here on. */
		char *cwd = scratch->buf[1];
		long cn = tawcroot_cwd_to_guest_abs(cwd,
					TAWCROOT_PATH_SCRATCH_SIZE);
		if (cn < 0) return cn;
		if (cn > (long)size) cn = size;
		long ce = tawc_copy_to_guest(buf, cwd, (size_t)cn);
		if (ce < 0) return ce;
		return cn;
	}

	struct fs_path t;
	long e = translate_local(scratch, 0, dirfd,
				 TAWCROOT_PATH_NOFOLLOW,
				 TAWCROOT_PATH_INTENT_READ, &t);
	if (e) return e;
	/* When the guest path resolves exactly to a bind dst (or rootfs root),
	 * translate_at gives us (reserved_dir_fd, ""). The kernel
	 * answers `readlinkat(dir_fd, "", ...)` with ENOENT, but the
	 * semantically correct error is EINVAL — those paths are directories,
	 * not symlinks. Without this, glibc realpath aborts canonicalisation
	 * the moment it hits /proc/self (it readlinkats "/proc" first to
	 * check, gets ENOENT instead of EINVAL, and gives up before reaching
	 * the /proc/self/exe synthesis). The guest-supplied dirfd case
	 * (empty path on a guest O_PATH symlink fd) keeps the kernel call —
	 * those fds are not in our reserved range. */
	if (t.is_root && tawcroot_fd_is_reserved(t.fd)) return TAWC_EINVAL;
	const char *p = t.is_root ? "" : t.path;

	/* Read into a kernel-side scratch so we can post-process the result
	 * before forwarding it. We reuse translate_at's path buffer (dead
	 * from here on) as the scratch — a fresh PATH_MAX buffer would
	 * push the handler frame past the stack budget noted in
	 * docs/tawcroot/sigsys-handler.md "Threading and `vfork` invariants". Cost vs.
	 * the pre-fix direct
	 * kernel→guest write: every readlinkat now pays a process_vm_writev
	 * round-trip even when no substitution fires; the equality test
	 * itself is gated by a length pre-check and is free.
	 *
	 * The substitution catches two surfaces that both leak
	 * libtawcroot.so's host path upward:
	 *   - readlinkat(O_PATH-fd, "") — glibc realpath opens
	 *     /proc/self/exe with O_PATH|O_NOFOLLOW (kernel fd lands on
	 *     libtawcroot.so) then queries the empty-path symlink target.
	 *   - readlink("/proc/self/fd/<n>") — same /proc/self/fd trick used
	 *     by alternate realpath paths and by anything resolving its
	 *     own binary location ($ORIGIN, Firefox XPCOM lookup).
	 * In both, the kernel returns libtawcroot.so's path; the guest's
	 * view doesn't contain it, so a follow-up stat()/open() ENOENTs.
	 *
	 * The read uses the FULL scratch cap regardless of the guest's
	 * `size`, clamping only at copy time: every post-processing step
	 * needs the untruncated target — a guest-sized read could truncate
	 * an emulated name's token literal mid-token, miss the object
	 * lookup, and leak the half-token into guest-readable output
	 * (which the forgery guard's cleanliness argument forbids), and
	 * the exe-substitution equality test would silently fail the same
	 * way. The kernel's own contract (return min(bufsiz, len) bytes,
	 * silent truncation) is reproduced by the final clamp. */
	char *readlink_scratch = scratch->buf[0];
	long n = tawc_readlinkat(t.fd, p, readlink_scratch,
				 TAWCROOT_PATH_SCRATCH_SIZE);
	if (n < 0) return n;

	/* Hardlink emulation: an emulated name is "a regular file" to the
	 * guest — readlink answers EINVAL, and the opaque token literal
	 * must never appear in guest-readable output (that's what keeps
	 * legit tar archives free of forgeable targets). Exceptions: a
	 * symlink *object* (hardlink-of-a-symlink) forwards the object's
	 * real target; a dangling token (object lost) keeps plain-symlink
	 * behavior so the name stays visible and unlinkable. */
	if (tawcroot_store_link_fd >= 0 && n > 0 &&
	    n < (long)TAWCROOT_PATH_SCRATCH_SIZE) {
		readlink_scratch[n] = 0;
		const char *tokp;
		if (tawcroot_link_target_is_token(readlink_scratch, &tokp)) {
			struct stat ost;
			long orv = TAWC_RAW(TAWC_SYS_fstatat,
					    tawcroot_store_link_fd,
					    (long)tokp, (long)&ost,
					    AT_SYMLINK_NOFOLLOW, 0, 0);
			if (orv == 0 && S_ISLNK(ost.st_mode)) {
				char tok[TAWCROOT_LINK_TOKEN_MAX];
				long ce2 = tawc_str_copy(tok, sizeof tok,
							 tokp);
				if (ce2 < 0) return TAWC_EINVAL;
				n = tawc_readlinkat(tawcroot_store_link_fd,
						    tok, readlink_scratch,
						    TAWCROOT_PATH_SCRATCH_SIZE);
				if (n < 0) return n;
			} else if (orv == 0) {
				return TAWC_EINVAL;
			}
		}
	}
	if (link_cls != TAWCROOT_PROC_LINK_EXE_OTHER &&
	    tawcroot_guest_exe_path_len > 0 &&
	    tawcroot_self_host_path_len > 0 &&
	    (size_t)n == tawcroot_self_host_path_len &&
	    memcmp(readlink_scratch, tawcroot_self_host_path,
	           tawcroot_self_host_path_len) == 0) {
		size_t glen = tawcroot_guest_exe_path_len;
		if (glen > (size_t)size) glen = (size_t)size;
		long ce = tawc_copy_to_guest(buf, tawcroot_guest_exe_path, glen);
		if (ce < 0) return ce;
		return (long)glen;
	}
	/* /proc/<pid>/fd/<n> magic links resolve to HOST paths for fds
	 * inside the rootfs/bind view. Bun's realpath (Claude Code et al.)
	 * canonicalizes via open(dir) + readlink(/proc/self/fd/<n>), then
	 * ENOENTs on the leaked host path. Reverse-translate through the
	 * same longest-prefix walk as getcwd. Outside-view targets
	 * (sockets, memfds, pipes) pass through verbatim — fd links
	 * legitimately point outside the view, and "socket:[...]" isn't
	 * a path at all. buf[0] holds the kernel result and buf[1] the
	 * dead translated path; buf[2] is free for the guest rewrite. */
	if (link_cls == TAWCROOT_PROC_LINK_FD && n > 0 &&
	    readlink_scratch[0] == '/') {
		char *guest = scratch->buf[2];
		long gn = tawcroot_host_path_to_guest_abs(
			readlink_scratch, (size_t)n,
			guest, TAWCROOT_PATH_SCRATCH_SIZE);
		if (gn > 0) {
			if (gn > (long)size) gn = size;
			long ge = tawc_copy_to_guest(buf, guest, (size_t)gn);
			if (ge < 0) return ge;
			return gn;
		}
	}
	if (n > (long)size) n = size;
	long ce = tawc_copy_to_guest(buf, readlink_scratch, (size_t)n);
	if (ce < 0) return ce;
	return n;
}

static long handle_faccessat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	int mode  = (int)args->c;
	if (!gpath) return TAWC_EFAULT;

	/* Plain faccessat is a THREE-argument syscall — args->d is
	 * whatever the guest left in the 4th arg register; reading it as
	 * flags would randomly flip resolution mode. Only faccessat2
	 * carries real flags. We can't forward those: Android RET_TRAPs
	 * faccessat2 (recursive SIGSYS, see the "." comment below) and
	 * plain faccessat ignores flags. -ENOSYS makes glibc/musl fall
	 * back to their own AT_SYMLINK_NOFOLLOW / AT_EACCESS emulation
	 * on top of syscalls we do translate. */
	if (args->nr == TAWC_SYS_faccessat2 && (int)args->d != 0)
		return TAWC_ENOSYS;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	long fe = fetch_guest_path(scratch, 0, gpath);
	if (fe) return fe;
	if (!mode && tawcroot_namespace_probe(scratch->buf[0])) return 0;

	{
		const char *shm_name;
		int kind = classify_shm(scratch->buf[0], &shm_name);
		if (kind == SHM_PEEK_NAME) return tawcroot_shm_access_name(shm_name);
		if (kind == SHM_PEEK_DIR)  return tawcroot_shm_access_dir();
	}

	/* /proc shadows — see the same block in handle_newfstatat. The
	 * shadows are 0444 regular files, so R_OK/F_OK pass and any
	 * W_OK/X_OK bit is EACCES. */
	{
		int kind = proc_shadow_classify_at(scratch, dirfd,
						   scratch->buf[0]);
		if (kind != TAWCROOT_PROC_SHADOW_NONE)
			return tawcroot_proc_shadow_access(kind, mode);
	}

	/* W_OK probes declare write intent: the kernel answers EROFS for
	 * access(W_OK) on a read-only fs, which is exactly what the
	 * central check produces. R_OK/X_OK/F_OK observe only. */
	struct fs_path t;
	long e = translate_local(scratch, 0, dirfd, TAWCROOT_PATH_FOLLOW,
				 (mode & 2 /*W_OK*/)
					 ? TAWCROOT_PATH_INTENT_WRITE
					 : TAWCROOT_PATH_INTENT_READ,
				 &t);
	if (e) return e;
	/* Empty t.path → guest asked for "/" or for a bind dst's root.
	 * Pass "." so the kernel resolves it to the dir t.fd points at;
	 * AT_EMPTY_PATH would be cleaner but faccessat (NR 269) ignores
	 * flags entirely (faccessat2 added them, but Android's
	 * untrusted_app filter RET_TRAPs that NR — calling it from inside
	 * our handler causes a recursive SIGSYS that gets routed to the
	 * default disposition and kills the process). The "." rewrite
	 * matches what handle_openat does for the same case. Without it,
	 * `access("/", ...)` translated to `faccessat(rootfd, "", ...)`
	 * and the kernel returned ENOENT for the empty path — which broke
	 * xbps's `xbps_pkgdb_lock`, observed as
	 * `[pkgdb] rootdir /: No such file or directory`. */
	const char *p = t.is_root ? "." : t.path;
	return TAWC_RAW(TAWC_SYS_faccessat, t.fd, (long)p,
	                mode, 0, 0, 0);
}

static long handle_chdir(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const char *gpath = (const char *)(uintptr_t)args->a;
	if (!gpath) return TAWC_EFAULT;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, AT_FDCWD, gpath,
			      TAWCROOT_PATH_FOLLOW,
			      TAWCROOT_PATH_INTENT_READ, &t);
	if (e) return e;

	/* Empty t.path → guest asked for "/", which is the directory the
	 * base fd already refers to. fchdir(t.fd) directly — avoids the
	 * AT_EMPTY_PATH-on-openat thing which only landed in kernel 6.6. */
	if (t.is_root) {
		return TAWC_RAW(TAWC_SYS_fchdir, t.fd, 0, 0, 0, 0, 0);
	}

	/* chdir does not allocate a descriptor on Linux. Keep that property
	 * when a sandbox has exhausted or lowered RLIMIT_NOFILE. */
	char *anchored = scratch->buf[2];
	e = tawc_proc_fd_path(anchored, TAWCROOT_PATH_SCRATCH_SIZE, t.fd, t.path);
	if (e < 0) return e;
	return TAWC_RAW(TAWC_SYS_chdir, (long)anchored, 0, 0, 0, 0, 0);
}

/* getcwd reverse-translation. Kernel returns the host cwd; we reverse-
 * translate via the shared longest-prefix walk (rootfs AND bind srcs —
 * `cd /system` into a bind leaves the kernel cwd at the bind src, and
 * matching only the rootfs prefix made getcwd fail ENOENT after an
 * ordinary cd), copy to the guest's buffer, and return a length
 * matching the kernel's getcwd contract (INCLUDING the trailing NUL).
 *
 * If the kernel cwd is outside the view, return -ENOENT — proot leaks
 * the host path here, but exposing the host through a getcwd answer
 * the guest can read is exactly the kind of accidental escape we
 * close in §"Translation rules".
 *
 * The result is staged in a stack-local buffer and copied through the
 * guarded helper — a wild guest pointer must EFAULT, not crash the
 * SIGSYS handler (review finding B1+B6). */
static long handle_getcwd(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	char  *out = (char *)(uintptr_t)args->a;
	size_t cap = (size_t)args->b;
	if (!out) return TAWC_EFAULT;
	/* Kernel contract: a zero-size buffer is ERANGE, not EFAULT. */
	if (cap == 0) return TAWC_ERANGE;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *tmp = scratch->buf[1];
	long n = tawcroot_cwd_to_guest_abs(tmp, TAWCROOT_PATH_SCRATCH_SIZE);
	if (n < 0) return n;
	if ((size_t)n + 1 > cap) return TAWC_ERANGE;
	long ce = tawc_copy_to_guest(out, tmp, (size_t)n + 1);
	if (ce < 0) return ce;
	return n + 1;
}

/* Translate-and-pass-through wrappers for the simpler path-bearing
 * syscalls. These all take (dirfd, path, ...) at the kernel layer; the
 * guest's dirfd is currently passed through (fd provenance comes later)
 * and the path is translated. */

#define DECLARE_AT_PASS(name, sysnr, narg, pmode, pintent)                \
static long handle_##name(const tawcroot_syscall_args *args,             \
			  ucontext_t *uc)                                 \
{                                                                         \
	(void)uc;                                                         \
	int dirfd = (int)args->a;                                         \
	const char *gpath = (const char *)(uintptr_t)args->b;             \
	if (!gpath) return TAWC_EFAULT;                                       \
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);                                  \
	struct fs_path t;                                                     \
	long e = translate_at(scratch, 0, dirfd, gpath, pmode, pintent, &t);  \
	if (e) return e;                                                  \
	const char *p = t.is_root ? "." : t.path;                         \
	return TAWC_RAW(sysnr, t.fd, (long)p,                             \
			args->c, args->d,                                 \
			(narg) > 4 ? args->e : 0,                         \
			(narg) > 5 ? args->f : 0);                        \
}

/* mkdirat: translate and pass through; a new fake-cgroupfs directory
 * also gets its interface files (cgroup.h). */
static long handle_mkdirat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const char *gpath = (const char *)(uintptr_t)args->b;
	if (!gpath) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, (int)args->a, gpath,
			      TAWCROOT_PATH_PARENT_CREATE,
			      TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e == TAWC_EACCES) {
		/* The kernel looks the name up before it asks who may write,
		 * and `mkdir -p` relies on it for every folder on the way. A
		 * folder in one that is not there is ENOENT, not refused. */
		struct stat st;
		long there = translate_at(scratch, 0, (int)args->a, gpath, TAWCROOT_PATH_NOFOLLOW,
					  TAWCROOT_PATH_INTENT_READ, &t);
		if (there) return there == TAWC_ENOENT || there == TAWC_ENOTDIR ? there : e;
		if (!TAWC_RAW(TAWC_SYS_fstatat, t.fd, (long)(t.is_root ? "." : t.path),
			      (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0))
			return TAWC_EEXIST;
		char *up = scratch->buf[2];
		size_t cut = 0, n = 0;
		for (; t.path[n]; n++) {
			up[n] = t.path[n];
			if (t.path[n] == '/' && t.path[n + 1] && t.path[n + 1] != '/') cut = n;
		}
		up[cut] = 0;
		if (cut) {
			there = TAWC_RAW(TAWC_SYS_fstatat, t.fd, (long)up, (long)&st, 0, 0, 0);
			if (there == TAWC_ENOENT || there == TAWC_ENOTDIR) return there;
			if (!there && !S_ISDIR(st.st_mode)) return TAWC_ENOTDIR;
		}
	}
	if (e) return e;
	const char *p = t.is_root ? "." : t.path;
	struct tawcroot_user_dir user;
	e = tawcroot_user_dir_ask(t.fd, p, scratch->buf[2], &user);
	if (e) return e;
	long rv = TAWC_RAW(TAWC_SYS_mkdirat, t.fd, (long)p, args->c, 0, 0, 0);
	if (!rv) tawcroot_user_dir_made(&user);
	if (!rv && tawcroot_owners_on()) tawcroot_owners_created_at(t.fd, p);
	if (!rv && cgroup_on() &&
	    tawcroot_cgroup_locate(t.fd, p, scratch->buf[2], TAWCROOT_PATH_SCRATCH_SIZE))
		tawcroot_cgroup_mkdir(t.fd, p, scratch->buf[2]);
	return rv;
}

/* mknodat: translate and attempt the host call. FIFOs, sockets and
 * regular files succeed as the app uid; S_IFCHR/S_IFBLK needs
 * CAP_MKNOD, which untrusted_app never has, so device nodes get EPERM
 * in production (rooted test environments succeed and can't see this).
 * The concrete hit is distro postinst/makedev tooling and debootstrap
 * second stage populating /dev — a raw EPERM aborts package installs.
 *
 * Under virtual euid 0, degrade a refused device mknod to an empty
 * regular file at the name (proot's fake_id0 behaviour): the script
 * proceeds, later opens of the fake node fail at use time. A regular
 * file, not a FIFO — opening a peerless FIFO blocks, a regular file
 * fails benignly. If even the placeholder is refused (guest /dev is a
 * bind of host /dev, where the app can't create anything), report
 * success with nothing created — same swallow contract as fchmodat/
 * fchownat; common /dev names exist on the host side and return EEXIST
 * before reaching this point. Known limit: overlay-style whiteouts
 * (char 0:0) become plain files. Non-permission errors (EEXIST,
 * ENOENT, EROFS, ...) pass through from whichever attempt raised them. */
static long handle_mknodat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	unsigned int mode = (unsigned int)args->c;
	if (!gpath) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, dirfd, gpath,
			      TAWCROOT_PATH_PARENT_CREATE,
			      TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	const char *p = t.is_root ? "." : t.path;
	unsigned int ifmt = mode & S_IFMT;
	if (ifmt && ifmt != S_IFREG && tawcroot_fd_is_shared(t.fd)) return TAWC_EPERM;
	long rv = TAWC_RAW(TAWC_SYS_mknodat, t.fd, (long)p,
			   args->c, args->d, 0, 0);
	if (!rv && tawcroot_owners_on()) tawcroot_owners_created_at(t.fd, p);
	if ((rv != TAWC_EPERM && rv != TAWC_EACCES) ||
	    (ifmt != S_IFCHR && ifmt != S_IFBLK) ||
	    tawcroot_identity_euid() != 0)
		return rv;
	long fd = TAWC_RAW(TAWC_SYS_openat, t.fd, (long)p,
			   O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
			   mode & 07777, 0, 0);
	if (fd >= 0) {
		if (tawcroot_owners_on()) tawcroot_owners_created_fd((int)fd);
		TAWC_RAW(TAWC_SYS_close, fd, 0, 0, 0, 0, 0);
		return 0;
	}
	if (fd == TAWC_EPERM || fd == TAWC_EACCES)
		return 0;
	return fd;
}

/* fchmodat: translate and ATTEMPT the host chmod — modes matter inside
 * the rootfs (executable bits, go-w checks) and the app uid owns rootfs
 * files, so it normally succeeds for real. But when the host refuses
 * with EPERM/EACCES, report success: the guest believes it is root, and
 * root doesn't get permission errors from chmod. The concrete hit is
 * sshd's pty_setowner() chmod on /dev/pts/N (Android SELinux denies
 * setattr on app ptys), which is fatal() to every TTY login. Same
 * contract as the fchownat/fchown fakes, and what proot's fake_id0
 * does; non-permission errors (ENOENT, ENOTDIR, EROFS) pass through —
 * the translate step already keeps missing paths honest.
 *
 * The swallow is gated on virtual euid == 0: a guest that genuinely
 * dropped privileges should see real permission errors. */
static long handle_fchmodat2(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int flags = (int)args->d;
	if (flags & ~(AT_EMPTY_PATH | AT_SYMLINK_NOFOLLOW)) return TAWC_EINVAL;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	long e = fetch_guest_path(scratch, 0, (const char *)args->b);
	if (e) return e;
	int fd = (int)args->a;
	int owned = 0;
	if (scratch->buf[0][0] || fd == AT_FDCWD) {
		if (!scratch->buf[0][0]) {
			if (!(flags & AT_EMPTY_PATH)) return TAWC_ENOENT;
			scratch->buf[0][0] = '.'; scratch->buf[0][1] = 0;
		}
		struct fs_path t;
		e = translate_local(scratch, 0, fd,
			(flags & AT_SYMLINK_NOFOLLOW) ? TAWCROOT_PATH_NOFOLLOW : TAWCROOT_PATH_FOLLOW,
			TAWCROOT_PATH_INTENT_WRITE, &t);
		if (e) return e;
		long opened = tawc_openat(t.fd, t.is_root ? "." : t.path,
			O_PATH | O_NOFOLLOW | O_CLOEXEC, 0);
		if (opened < 0) return opened;
		fd = (int)opened;
		owned = 1;
	} else if (!(flags & AT_EMPTY_PATH)) return TAWC_ENOENT;
	else if (tawcroot_fd_is_reserved(fd)) return TAWC_EBADF;
	struct stat st;
	long result = TAWC_RAW(TAWC_SYS_fstat, fd, (long)&st, 0, 0, 0, 0);
	if (!result && (st.st_mode & S_IFMT) == S_IFLNK) result = TAWC_EOPNOTSUPP;
	if (!result) result = owned ? (fd_in_ro_bind(fd, 1) ? TAWC_EROFS : 0) : fd_change_refused(fd, 1);
	if (!result) {
		char path[64]; size_t n = 0;
		result = tawc_str_append(path, sizeof path, &n, "/proc/self/fd/");
		if (!result) result = tawc_str_append_dec(path, sizeof path, &n, fd);
		if (!result) result = TAWC_RAW(TAWC_SYS_fchmodat, AT_FDCWD, (long)path, args->c, 0, 0, 0);
	}
	if (owned) tawc_close(fd);
	return result;
}

static long handle_fchmodat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	if (!gpath) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, dirfd, gpath,
			      TAWCROOT_PATH_FOLLOW,
			      TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	const char *p = t.is_root ? "." : t.path;
	long rv = TAWC_RAW(TAWC_SYS_fchmodat, t.fd, (long)p, args->c, 0, 0, 0);
	if ((rv == TAWC_EPERM || rv == TAWC_EACCES) &&
	    tawcroot_identity_euid() == 0)
		return 0;
	return rv;
}

/* unlinkat(fd, "name") with the switch fd_delete (tune.h). On Linux the folder is the one that is open, whatever it is called by now.
 * translate_local goes by its path, so whoever renames it between that look and the delete chooses what is deleted. Here the
 * delete itself takes the folder that is open.
 *
 * It is asked after the translation: what that refuses, and what is mounted on the name, stays as it is. The way by the path is left
 * only to a folder from outside (/proc, /dev, a folder of the host), and both have to say so: the path, by where it ended, and the kernel,
 * by where the open folder is now. Each of them alone is his choice who renames: he leads the path elsewhere, or he takes the folder out
 * of the guest's own tree after the path was looked up, and another one gets its name. The kernel is asked once, so that "read-only" and
 * "from outside" are answers about the same place.
 * 1: by the handle, 0: by the path as before, negative: that place is read-only. */
static long deletes_by_handle(const struct fs_path *t, int dirfd, const char *name)
{
	if (!by_handle_on(dirfd, name)) return 0;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *host = scratch->buf[0];
	long n = tawcroot_proc_fd_to_host_path(dirfd, host, TAWCROOT_PATH_SCRATCH_SIZE);
	if (n > 0 && tawcroot_host_path_in_ro_bind(host, (size_t)n)) return TAWC_EROFS;
	if (tawcroot_fd_only_lent(dirfd)) return TAWC_EPERM;
	return tawcroot_base_is_own(t->fd) || (n > 0 && tawcroot_host_path_is_own(host, (size_t)n));
}

/* The name `path` below `t->fd` is gone, and the path cache has to know. With `by_handle` it went from the open folder `dirfd`. If
 * that one is no longer where the path says, nobody knows under which name it went, and all that is cached goes. The kernel is asked, not
 * the memory of fdpath.h: that one hears only of renames by programs of the guest. And the host's paths are compared, for a folder of the
 * shared storage has two names in the guest. (Names in a bind are never cached.) */
static void deleted(const struct fs_path *t, int by_handle, int dirfd, const char *name)
{
	tawcroot_pathcache_mutated(t->fd, t->path);
	if (!by_handle) return;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *host = scratch->buf[0], *now = scratch->buf[1];
	long n = tawcroot_proc_fd_to_host_path(dirfd, host, TAWCROOT_PATH_SCRATCH_SIZE);
	const char *base = tawcroot_base_host_path(t->fd);
	if (n > 0 && base) {
		size_t at = (size_t)n, to = 0;
		if (!tawc_str_append(host, TAWCROOT_PATH_SCRATCH_SIZE, &at, "/") && !tawc_str_append(host, TAWCROOT_PATH_SCRATCH_SIZE, &at, name) &&
		    !tawc_str_append(now, TAWCROOT_PATH_SCRATCH_SIZE, &to, base) && !tawc_str_append(now, TAWCROOT_PATH_SCRATCH_SIZE, &to, "/") &&
		    !tawc_str_append(now, TAWCROOT_PATH_SCRATCH_SIZE, &to, t->path) && tawc_streq(host, now))
			return;
	}
	tawcroot_pathcache_mutated(tawcroot_rootfs_fd, "");
}

/* unlinkat with /dev/shm intercept. Routes /dev/shm/<name> through the
 * in-handler emulation; everything else through the standard
 * translate-and-pass-through path. */
static long handle_unlinkat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	int flag = (int)args->c;
	if (!gpath) return TAWC_EFAULT;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	long fe = fetch_guest_path(scratch, 0, gpath);
	if (fe) return fe;

	{
		const char *shm_name;
		int kind = classify_shm(scratch->buf[0], &shm_name);
		if (kind == SHM_PEEK_NAME) {
			if (flag & AT_REMOVEDIR) return TAWC_ENOTDIR;
			return tawcroot_shm_unlink(shm_name);
		}
		if (kind == SHM_PEEK_DIR)
			return (flag & AT_REMOVEDIR) ? TAWC_EBUSY : TAWC_EISDIR;
	}

	struct fs_path t;
	long e = translate_local(scratch, 0, dirfd,
				 TAWCROOT_PATH_PARENT_REMOVE,
				 TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	/* Path resolved to the rootfs/bind root itself: match kernel
	 * errno for operating on "/". rmdir("/") → EBUSY, unlink("/") →
	 * EISDIR (not the EINVAL an empty t.path would otherwise yield). */
	if (t.is_root)
		return (flag & AT_REMOVEDIR) ? TAWC_EBUSY : TAWC_EISDIR;

	/* What is asked about the name and what is deleted has to be the same thing: from here on (fd, name) is both. */
	long by_handle = deletes_by_handle(&t, dirfd, scratch->buf[0]);
	if (by_handle < 0) return by_handle;
	int fd = by_handle ? dirfd : t.fd;
	const char *name = by_handle ? scratch->buf[0] : t.path;
	if (by_handle) tawcroot_rescue_note_handle(fd);

	/* Hardlink emulation: unlinking an emulated name is a counted DEL
	 * (park → decrement → delete object at zero). Probe only when a
	 * store is open; AT_REMOVEDIR passes through (kernel ENOTDIRs a
	 * symlink leaf itself). A non-READY store (newer version) gets a
	 * plain unlink of the name symlink — object leaks, safe. */
	if (!(flag & AT_REMOVEDIR) && tawcroot_store_link_fd >= 0) {
		char tok[TAWCROOT_LINK_TOKEN_MAX];
		if (tawcroot_link_leaf_token(fd, name, tok,
					     sizeof tok) == 1 &&
		    tawcroot_linkstore_state() == TAWCROOT_STORE_READY) {
			long rv = tawcroot_link_del(tok, fd, name);
			deleted(&t, by_handle, dirfd, name);
			return rv;
		}
	}
	if ((flag & AT_REMOVEDIR) && cgroup_on()) {
		char *rel = scratch->buf[2];
		if (tawcroot_cgroup_locate(fd, name, rel, TAWCROOT_PATH_SCRATCH_SIZE)) {
			long rv = tawcroot_cgroup_rmdir(fd, name, rel);
			deleted(&t, by_handle, dirfd, name);
			return rv;
		}
	}
	int pin = tawcroot_owners_pin(fd, name);
	long rv = TAWC_RAW(TAWC_SYS_unlinkat, fd, (long)name, flag, 0, 0, 0);
	tawcroot_owners_unpin(pin);
	deleted(&t, by_handle, dirfd, name);
	return rv;
}

/* utimensat: translate path and pass through. Two special cases:
 *
 * - `pathname == NULL` (Linux extension: operate on dirfd directly) is
 *   forwarded unchanged; AT_PASS can't express it because it rejects
 *   null paths up front.
 * - AT_SYMLINK_NOFOLLOW must drive path translation too, otherwise
 *   the resolver walks through the final symlink and we end up
 *   utimensat-ing the link target instead of the link itself. That's
 *   what pacman's libarchive symlink-extraction path hits (`utimensat
 *   (AT_FDCWD, name, ts, AT_SYMLINK_NOFOLLOW)` against a freshly
 *   created symlink whose target doesn't exist yet → ENOENT → the
 *   "Can't restore time" warning that floods install logs).
 *
 * Without trapping this at all, the guest-visible path goes straight
 * to the host kernel and fails to resolve. */
static long handle_utimensat(const tawcroot_syscall_args *args,
			     ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	int flags = (int)args->d;
	if (!gpath) {
		/* Linux-extension: NULL pathname → operate on dirfd. The
		 * dirfd is one of ours (translated openat handed it back);
		 * forward unchanged — but reserved fds must answer EBADF
		 * (fdtab.h contract), like every other dirfd anchor. An
		 * RO-bind fd is a metadata write through the fd: EROFS
		 * (stage 2). */
		if (tawcroot_fd_is_reserved(dirfd)) return TAWC_EBADF;
		long refused = fd_change_refused(dirfd, 0);
		if (refused) return refused;
		return TAWC_RAW(TAWC_SYS_utimensat, dirfd, 0,
				args->c, flags, 0, 0);
	}
	tawcroot_path_mode pmode = (flags & AT_SYMLINK_NOFOLLOW)
		? TAWCROOT_PATH_NOFOLLOW
		: TAWCROOT_PATH_FOLLOW;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, dirfd, gpath,
			      pmode, TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	const char *p = t.is_root ? "." : t.path;
	if (!t.is_root && !t.path[0] && (flags & AT_EMPTY_PATH)) {   /* the descriptor itself; else the kernel says ENOENT */
		long refused = fd_change_refused(t.fd, 0);
		if (refused) return refused;
	}

	/* Hardlink emulation: NOFOLLOW times on an emulated name land on
	 * the object (the shared file's real mtime, visible through every
	 * name). A dangling token (ENOENT) falls through — the name keeps
	 * plain-symlink behavior. */
	if ((flags & AT_SYMLINK_NOFOLLOW) && tawcroot_store_link_fd >= 0 &&
	    !t.is_root) {
		char tok[TAWCROOT_LINK_TOKEN_MAX];
		if (tawcroot_link_leaf_token(t.fd, t.path, tok,
					     sizeof tok) == 1) {
			long rv = TAWC_RAW(TAWC_SYS_utimensat,
					   tawcroot_store_link_fd, (long)tok,
					   args->c, flags, 0, 0);
			if (rv != TAWC_ENOENT) return rv;
		}
	}
	return TAWC_RAW(TAWC_SYS_utimensat, t.fd, (long)p,
			args->c, flags, 0, 0);
}

/* fchownat: translate path, validate it exists, then fake success
 * (Android untrusted_app uid can't chown; the on-disk file stays
 * app-owned and the guest sees what it expected — proot `-0`). The
 * existence probe is what keeps us honest: `chown("/nope", ...)` must
 * ENOENT like the kernel, not fake-succeed.
 *
 * The fake is gated on virtual euid == 0: a genuinely-dropped guest
 * gets the host's real chown result (normally EPERM) instead. */
static long handle_fchownat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	int flags = (int)args->e;
	int priv = tawcroot_identity_euid() == 0;

	/* AT_EMPTY_PATH (with NULL or empty path) operates on dirfd
	 * directly — validate the fd. */
	if (flags & AT_EMPTY_PATH) {
		long empty = guest_path_is_empty(gpath);
		if (empty < 0) return empty;
		if (empty) {
			if (tawcroot_fd_is_reserved(dirfd)) return TAWC_EBADF;
			if (!priv && !tawcroot_owners_on())
				return TAWC_RAW(TAWC_SYS_fchownat, dirfd,
						(long)"", args->c, args->d,
						flags, 0);
			struct stat probe;
			long rv = TAWC_RAW(TAWC_SYS_fstatat, dirfd, (long)"",
					   (long)&probe, AT_EMPTY_PATH, 0, 0);
			if (rv == 0 && tawcroot_owners_on())
				return tawcroot_owners_chown(&probe, (uint32_t)args->c, (uint32_t)args->d);
			return rv < 0 ? rv : 0;
		}
	}
	if (!gpath) return TAWC_EFAULT;

	tawcroot_path_mode pmode = (flags & AT_SYMLINK_NOFOLLOW)
		? TAWCROOT_PATH_NOFOLLOW
		: TAWCROOT_PATH_FOLLOW;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, dirfd, gpath,
			      pmode, TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	const char *p = t.is_root ? "" : t.path;
	int sflags = (flags & AT_SYMLINK_NOFOLLOW) | (t.is_root ? AT_EMPTY_PATH : 0);
	/* Hardlink emulation: NOFOLLOW chown on an emulated name targets
	 * the object. Only the unprivileged branch issues a real chown —
	 * the fake-root branch's existence probe is already correct
	 * against the name (present name → success, dangling included:
	 * plain-symlink behavior). ENOENT (dangling) falls through. */
	if (!priv && (flags & AT_SYMLINK_NOFOLLOW) &&
	    tawcroot_store_link_fd >= 0 && !t.is_root) {
		char tok[TAWCROOT_LINK_TOKEN_MAX];
		if (tawcroot_link_leaf_token(t.fd, t.path, tok,
					     sizeof tok) == 1) {
			long rv = TAWC_RAW(TAWC_SYS_fchownat,
					   tawcroot_store_link_fd, (long)tok,
					   args->c, args->d,
					   AT_SYMLINK_NOFOLLOW, 0);
			if (rv != TAWC_ENOENT) return rv;
		}
	}
	if (!priv && !tawcroot_owners_on())
		return TAWC_RAW(TAWC_SYS_fchownat, t.fd, (long)p,
				args->c, args->d, sflags, 0);
	struct stat probe;
	long rv = TAWC_RAW(TAWC_SYS_fstatat, t.fd, (long)p,
			   (long)&probe, sflags, 0, 0);
	if (rv == 0 && tawcroot_owners_on())
		return tawcroot_owners_chown(&probe, (uint32_t)args->c, (uint32_t)args->d);
	return rv < 0 ? rv : 0;  /* exists → fake-root no-op */
}

/* fd-only fchmod: same EPERM/EACCES-swallow contract as fchmodat
 * (SELinux setattr denials — app ptys are the known case — must not
 * reach a fake-root guest as permission errors), same fd validation
 * as fchown below. Non-permission errors pass through; the chmod is
 * genuinely attempted first because modes matter inside the rootfs. */
static long handle_fchmod(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int fd = (int)args->a;
	if (tawcroot_fd_is_reserved(fd)) return TAWC_EBADF;
	/* RO-bind fd (stage 2): the host fs is writable, so without this
	 * the chmod would succeed straight through the bind src. EROFS
	 * before the fake-root swallow — root gets EROFS on a real RO fs
	 * too. */
	long refused = fd_change_refused(fd, 1);
	if (refused) return refused;
	long rv = TAWC_RAW(TAWC_SYS_fchmod, fd, args->b, 0, 0, 0, 0);
	if ((rv == TAWC_EPERM || rv == TAWC_EACCES) &&
	    tawcroot_identity_euid() == 0)
		return 0;
	return rv;
}

/* fd-only fchown, used by GNU tar when dpkg-deb extracts package
 * control files. Same fake-root contract as fchownat, but validate the
 * fd first: fchown(-1)/fchown(closed) must EBADF like the kernel, and
 * a reserved fd answers EBADF per the fdtab.h contract. Unprivileged
 * (virtual euid != 0) forwards the real syscall. */
static long handle_fchown(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int fd = (int)args->a;
	if (tawcroot_fd_is_reserved(fd)) return TAWC_EBADF;
	/* RO-bind fd (stage 2): EROFS on BOTH branches — the fake-root
	 * branch must not fake success (root chowning on a real RO fs
	 * gets EROFS), and the forwarding branch must not write through
	 * the host-RW bind src. */
	if (fd_in_ro_bind(fd, 1)) return TAWC_EROFS;
	if (tawcroot_owners_on()) {
		struct stat st;
		long rv = TAWC_RAW(TAWC_SYS_fstat, fd, (long)&st, 0, 0, 0, 0);
		return rv ? rv : tawcroot_owners_chown(&st, (uint32_t)args->b, (uint32_t)args->c);
	}
	if (tawcroot_identity_euid() != 0)
		return TAWC_RAW(TAWC_SYS_fchown, fd, args->b, args->c,
				0, 0, 0);
	long r = tawc_fcntl(fd, F_GETFD, 0);
	if (r < 0) return r;  /* -EBADF for a bad/closed fd */
	return 0;
}

/* symlinkat: translate the destination only (the source is the
 * symlink's literal target string, NOT a host path — the kernel writes
 * those bytes into the new inode). The destination is a
 * not-yet-existing leaf, so PARENT_CREATE.
 *
 * Forgery guard (hardlink emulation): a guest-authored target in the
 * `tawcroot:` namespace would be a phantom referrer — an emulated name
 * whose unlink decrements a count it never contributed to, the one
 * route to data loss. EPERM, unconditionally (targets minted while no
 * store is open would go live the moment one is). Fetching the target
 * here also preserves the kernel's EFAULT contract. */
static long handle_symlinkat(const tawcroot_syscall_args *args,
			     ucontext_t *uc)
{
	(void)uc;
	const char *target = (const char *)(uintptr_t)args->a;
	int newdirfd = (int)args->b;
	const char *linkpath = (const char *)(uintptr_t)args->c;
	if (!target) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *tgt = scratch->buf[2];
	long tn = tawc_copy_string_from_guest(tgt,
					      TAWCROOT_PATH_SCRATCH_SIZE,
					      target);
	if (tn < 0) return tn;
	if (tn >= TAWCROOT_LINK_GUARD_PREFIX_LEN &&
	    memcmp(tgt, TAWCROOT_LINK_GUARD_PREFIX,
		   TAWCROOT_LINK_GUARD_PREFIX_LEN) == 0)
		return TAWC_EPERM;
	struct fs_path t;
	long e = translate_at(scratch, 0, newdirfd, linkpath,
			      TAWCROOT_PATH_PARENT_CREATE,
			      TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	if (t.is_root) return TAWC_EINVAL; /* can't create / */
	if (tawcroot_fd_is_shared(t.fd)) return TAWC_EPERM;
	long rv = TAWC_RAW(TAWC_SYS_symlinkat, (long)tgt, t.fd,
			   (long)t.path, 0, 0, 0);
	if (!rv && tawcroot_owners_on()) tawcroot_owners_created_at(t.fd, t.path);
	return rv;
}

/* statx with fake-root decoration. Layout differs from `struct stat`
 * — see <linux/stat.h>. We always set uid/gid to 0 (matches proot `-0`)
 * AND set the corresponding stx_mask bits so the guest sees the fields
 * as populated. Without the mask update, a guest that didn't request
 * STATX_UID would see a kernel-zero (because the kernel didn't fill it)
 * AND mask=0 — semantically "uid not asked for", which is consistent
 * but doesn't reflect our fake-root view. (Review C11.) */
#ifndef STATX_UID
# define STATX_UID 0x00000008U
#endif
#ifndef STATX_GID
# define STATX_GID 0x00000010U
#endif
#ifndef STATX_NLINK
# define STATX_NLINK 0x00000004U
#endif
#ifndef STATX_INO
# define STATX_INO 0x00000100U
#endif
#ifndef STATX_MNT_ID
# define STATX_MNT_ID 0x00001000U
#endif
#ifndef STATX_MNT_ID_UNIQUE
# define STATX_MNT_ID_UNIQUE 0x00004000U
#endif
#ifndef AT_STATX_SYNC_TYPE
# define AT_STATX_SYNC_TYPE 0x6000
#endif
#ifndef AT_NO_AUTOMOUNT
# define AT_NO_AUTOMOUNT 0x800
#endif

static unsigned int stat_dev_major(uint64_t dev)
{
	return (unsigned int)(((dev >> 8) & 0xfffu) |
			      ((dev >> 32) & ~0xfffu));
}

static unsigned int stat_dev_minor(uint64_t dev)
{
	return (unsigned int)((dev & 0xffu) |
			      ((dev >> 12) & ~0xffu));
}

long tawcroot_statx_compat(int dirfd, const char *path, int flags,
			   unsigned int mask, struct statx *out)
{
	uint64_t token = tawcroot_host_statx_token();
	long rv = TAWC_RAW(TAWC_SYS_statx, dirfd, (long)path, flags,
			   mask, (long)out, 0);
	if (rv != TAWC_ENOSYS) return rv;
	if (tawcroot_host_statx_trapped(token)) return rv;

	const int valid_flags = AT_EMPTY_PATH | AT_NO_AUTOMOUNT |
		AT_SYMLINK_NOFOLLOW | AT_STATX_SYNC_TYPE;
	if (flags & ~valid_flags) return TAWC_EINVAL;
	if (mask & 0x80000000u /* STATX__RESERVED */) return TAWC_EINVAL;

	struct stat st;
	int at_flags = flags & (AT_EMPTY_PATH | AT_NO_AUTOMOUNT |
				AT_SYMLINK_NOFOLLOW);
	rv = TAWC_RAW(TAWC_SYS_fstatat, dirfd, (long)path, (long)&st,
		      at_flags, 0, 0);
	if (rv < 0) return rv;

	memset(out, 0, sizeof *out);
	out->stx_mask = STATX_BASIC_STATS;
	out->stx_blksize = (uint32_t)st.st_blksize;
	out->stx_nlink = (uint32_t)st.st_nlink;
	out->stx_uid = (uint32_t)st.st_uid;
	out->stx_gid = (uint32_t)st.st_gid;
	out->stx_mode = (uint16_t)st.st_mode;
	out->stx_ino = (uint64_t)st.st_ino;
	out->stx_size = (uint64_t)st.st_size;
	out->stx_blocks = (uint64_t)st.st_blocks;
	out->stx_atime.tv_sec = st.st_atim.tv_sec;
	out->stx_atime.tv_nsec = (uint32_t)st.st_atim.tv_nsec;
	out->stx_mtime.tv_sec = st.st_mtim.tv_sec;
	out->stx_mtime.tv_nsec = (uint32_t)st.st_mtim.tv_nsec;
	out->stx_ctime.tv_sec = st.st_ctim.tv_sec;
	out->stx_ctime.tv_nsec = (uint32_t)st.st_ctim.tv_nsec;
	out->stx_dev_major = stat_dev_major((uint64_t)st.st_dev);
	out->stx_dev_minor = stat_dev_minor((uint64_t)st.st_dev);
	out->stx_rdev_major = stat_dev_major((uint64_t)st.st_rdev);
	out->stx_rdev_minor = stat_dev_minor((uint64_t)st.st_rdev);
	return 0;
}

/* STATX_MNT_ID emulation for pre-5.8 kernels.
 *
 * systemd >=260 (kernel baseline 5.10) statx()es with STATX_MNT_ID and
 * hard-fails with EUNATCH when the result lacks it — the old
 * /proc/self/fdinfo fallback was removed. Debian sid's systemd tools
 * (machine-id-setup, tmpfiles, sysusers, anything chase()-based) are
 * therefore dead on 5.4-kernel devices. Emulate what the kernel can't:
 * parse `mnt_id:` from /proc/self/fdinfo of an fd on the statx target —
 * the same number statx would have returned. Best-effort: on any
 * failure the mask bit stays clear and the guest sees the kernel's
 * answer unchanged. Only runs when the guest asked for a mount id and
 * the kernel didn't deliver one, so 5.8+ kernels never take this path. */
static void statx_mnt_id_from_fdinfo(int fd, struct statx *sx)
{
	char path[40];
	size_t pos = 0;
	if (tawc_str_append(path, sizeof path, &pos, "/proc/self/fdinfo/"))
		return;
	if (tawc_str_append_dec(path, sizeof path, &pos, fd))
		return;
	long ifd = TAWC_RAW(TAWC_SYS_openat, AT_FDCWD, (long)path,
			    O_RDONLY | O_CLOEXEC, 0, 0, 0);
	if (ifd < 0) return;
	/* mnt_id sits in the kernel's fixed generic header (pos/flags/
	 * mnt_id) ahead of any ->show_fdinfo extras; one short read
	 * always covers it. */
	char buf[256];
	long n = TAWC_RAW(TAWC_SYS_read, ifd, (long)buf,
			  (long)(sizeof buf - 1), 0, 0, 0);
	TAWC_RAW(TAWC_SYS_close, ifd, 0, 0, 0, 0, 0);
	if (n <= 0) return;
	buf[n] = 0;
	const char *p = buf;
	while (*p) {
		if (tawc_starts_with(p, "mnt_id:")) {
			p += 7;
			while (*p == ' ' || *p == '\t') p++;
			if (*p < '0' || *p > '9') return;
			sx->stx_mnt_id = (__u64)tawc_parse_long(p);
			sx->stx_mask |= STATX_MNT_ID;
			return;
		}
		while (*p && *p != '\n') p++;
		if (*p) p++;
	}
}

/* Fill stx_mnt_id for a statx result `sx` describing the target at
 * (dirfd, path), when the guest requested a mount id and the kernel
 * result lacks one. Empty/NULL `path` means the target is `dirfd`
 * itself (AT_FDCWD pins the cwd — fdinfo has no entry for the
 * sentinel). Exported for the shm statx synthesizers (shm.c), which
 * fill from their memfds, and for the hosted parser test.
 *
 * The leaf open is O_NOFOLLOW unconditionally: under FOLLOW resolution
 * the caller's path already has its leaf fully resolved by the
 * translator (the kernel must never see an unclamped symlink —
 * path_resolve.h), so a symlink here only appears if a guest thread
 * swapped the leaf after the caller's statx; pinning it keeps the
 * lookup on the correct mount instead of letting the kernel chase an
 * absolute target across the host root. The dev/ino guard below
 * closes the rest of that race: the fdinfo value is adopted only when
 * the opened object is the one `sx` describes. */
void tawcroot_statx_fill_mnt_id(int dirfd, const char *path,
				unsigned int req_mask, struct statx *sx)
{
	if (!(req_mask & (STATX_MNT_ID | STATX_MNT_ID_UNIQUE))) return;
	if (sx->stx_mask & (STATX_MNT_ID | STATX_MNT_ID_UNIQUE)) return;
	if (!path || !path[0]) {
		if (dirfd != AT_FDCWD) {
			statx_mnt_id_from_fdinfo(dirfd, sx);
			return;
		}
		long cfd = TAWC_RAW(TAWC_SYS_openat, AT_FDCWD, (long)".",
				    O_PATH | O_CLOEXEC, 0, 0, 0);
		if (cfd < 0) return;
		statx_mnt_id_from_fdinfo((int)cfd, sx);
		TAWC_RAW(TAWC_SYS_close, cfd, 0, 0, 0, 0, 0);
		return;
	}
	long fd = TAWC_RAW(TAWC_SYS_openat, dirfd, (long)path,
			   O_PATH | O_CLOEXEC | O_NOFOLLOW, 0, 0, 0);
	if (fd < 0) return;
	struct statx chk;
	long crv = tawcroot_statx_compat((int)fd, "", AT_EMPTY_PATH,
					 STATX_INO, &chk);
	if (crv == 0 &&
	    chk.stx_ino == sx->stx_ino &&
	    chk.stx_dev_major == sx->stx_dev_major &&
	    chk.stx_dev_minor == sx->stx_dev_minor)
		statx_mnt_id_from_fdinfo((int)fd, sx);
	TAWC_RAW(TAWC_SYS_close, fd, 0, 0, 0, 0, 0);
}

/* statx flavour of finish_stat: zero uid/gid AND set the mask bits so
 * the guest sees the fields as populated (review C11). */
static long finish_statx(long rv, struct statx *local,
			 struct statx *guest_out)
{
	if (rv != 0) return rv;
	if (tawcroot_owners_on()) {
		tawcroot_owners_statx(local);
	} else if (tawcroot_identity_euid() == 0 || (local->stx_mode & 06000)) {
		local->stx_uid = 0;
		local->stx_gid = 0;
	}
	local->stx_mask |= STATX_UID | STATX_GID;
	long ce = tawc_copy_to_guest(guest_out, local, sizeof *local);
	return ce < 0 ? ce : 0;
}

static long handle_statx(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int    dirfd = (int)args->a;
	const char *path = (const char *)(uintptr_t)args->b;
	int    flags = (int)args->c;
	unsigned int mask = (unsigned int)args->d;
	struct statx *out = (struct statx *)(uintptr_t)args->e;
	if (!out) return TAWC_EFAULT;

	struct statx local;

	/* Same AT_EMPTY_PATH-with-empty-string short-circuit as
	 * handle_newfstatat. glibc's fstat-via-statx passes a non-NULL
	 * empty string; route through dirfd directly rather than
	 * mistakenly translating "". */
	if (flags & AT_EMPTY_PATH) {
		long empty = guest_path_is_empty(path);
		if (empty < 0) return empty;
		if (empty) {
			if (tawcroot_fd_is_reserved(dirfd)) return TAWC_EBADF;
			long rv = tawcroot_statx_compat(dirfd, "", flags, mask,
						 &local);
			if (rv == 0) {
				int sock = !(local.stx_mask & 0x1u /*STATX_TYPE*/)
					|| S_ISSOCK(local.stx_mode);
				int pad = sock ? tawcroot_gamepad_fd_slot(dirfd) : -1;
				if (pad >= 0) {
					local.stx_mode = S_IFCHR | 0600;
					local.stx_rdev_major = 13;
					local.stx_rdev_minor = 192 + pad;
					local.stx_ino = 0x41520000u + pad;
				}
				unsigned long c = fd_object_nlink(
					dirfd, local.stx_mode,
					local.stx_nlink,
					TAWC_MKDEV(local.stx_dev_major,
						   local.stx_dev_minor),
					(uint64_t)local.stx_ino);
				if (c) {
					local.stx_nlink = (unsigned int)c;
					local.stx_mask |= STATX_NLINK;
				}
				tawcroot_statx_fill_mnt_id(dirfd, NULL,
							   mask, &local);
			}
			return finish_statx(rv, &local, out);
		}
	}

	if (!path) return TAWC_EFAULT;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	long fe = fetch_guest_path(scratch, 0, path);
	if (fe) return fe;

	{
		const char *shm_name;
		int kind = classify_shm(scratch->buf[0], &shm_name);
		if (kind != SHM_PEEK_NONE) {
			long r;
			if (kind == SHM_PEEK_NAME) {
				r = tawcroot_shm_statx_name(shm_name, &local,
							    mask);
				if (r < 0) return r;
			} else {
				tawcroot_shm_statx_dir(&local, mask);
			}
			long ce = tawc_copy_to_guest(out, &local, sizeof local);
			if (ce < 0) return ce;
			return 0;
		}
	}

	/* /proc shadows — see the same block in handle_newfstatat. */
	{
		int kind = proc_shadow_classify_at(scratch, dirfd,
						   scratch->buf[0]);
		if (kind != TAWCROOT_PROC_SHADOW_NONE) {
			long r = tawcroot_proc_shadow_statx(kind, mask,
							    &local);
			if (r < 0) return r;
			return finish_statx(0, &local, out);
		}
	}

	tawcroot_path_mode pmode = (flags & AT_SYMLINK_NOFOLLOW)
		? TAWCROOT_PATH_NOFOLLOW
		: TAWCROOT_PATH_FOLLOW;

	struct fs_path t;
	long e = translate_local(scratch, 0, dirfd, pmode,
				 TAWCROOT_PATH_INTENT_READ, &t);
	if (e) return e;

	const char *resolved = t.is_root ? "" : t.path;
	int rv_flags = flags;
	if (t.is_root) rv_flags |= AT_EMPTY_PATH;

	long rv = tawcroot_statx_compat(t.fd, resolved, rv_flags, mask,
					 &local);
	if (rv == 0) {
		int pad = tawcroot_gamepad_path_slot(dirfd, scratch->buf[0]);
		if (pad >= 0) {
			local.stx_mode = S_IFCHR | 0600;
			local.stx_rdev_major = 13;
			local.stx_rdev_minor = 192 + pad;
			local.stx_ino = 0x41520000u + pad;
		}
		if (tawcroot_namespace_is_userns_link(scratch->buf[0]))
			local.stx_ino = TAWCROOT_FAKE_USERNS_INO;
	}
	/* Hardlink emulation — same two fixups as handle_newfstatat:
	 * NOFOLLOW leaf that is an emulated name → statx the object and
	 * report the sidecar count; FOLLOW result landing in the store →
	 * count fix only. */
	if (rv == 0 && tawcroot_store_link_fd >= 0) {
		if (pmode == TAWCROOT_PATH_NOFOLLOW &&
		    (local.stx_mode & S_IFMT) == S_IFLNK) {
			char tok[TAWCROOT_LINK_TOKEN_MAX];
			if (tawcroot_link_leaf_token(t.fd, t.path, tok,
						     sizeof tok) == 1) {
				struct statx ox;
				long orv = tawcroot_statx_compat(
					tawcroot_store_link_fd, tok,
					AT_SYMLINK_NOFOLLOW, mask, &ox);
				if (orv == 0) {
					ox.stx_nlink = (unsigned int)
						tawcroot_link_count_for_stat(tok);
					ox.stx_mask |= STATX_NLINK;
					local = ox;
					/* `out` now describes the store
					 * object, so the mnt-id fill must
					 * target it too — the generic
					 * leaf fill below would fail its
					 * dev/ino guard against it. */
					tawcroot_statx_fill_mnt_id(
						tawcroot_store_link_fd, tok,
						mask, &local);
				}
			}
		} else if (t.fd == tawcroot_store_link_fd && !t.is_root) {
			local.stx_nlink = (unsigned int)
				tawcroot_link_count_for_stat(t.path);
			local.stx_mask |= STATX_NLINK;
		}
	}
	/* No-op when the kernel supplied a mount id or the emulated-
	 * hardlink branch above already filled one. */
	if (rv == 0)
		tawcroot_statx_fill_mnt_id(t.fd, resolved, mask, &local);
	return finish_statx(rv, &local, out);
}

/* fstat with fake-root decoration. Without this, fstat(fd) reports the
 * real app uid while stat/fstatat/statx fake uid/gid 0 — programs that
 * compare the two (tar/cpio ownership checks) see an inconsistent
 * fake-root world. Reserved fds answer EBADF per the fdtab.h contract. */
static long handle_fstat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int fd = (int)args->a;
	struct stat *out = (struct stat *)(uintptr_t)args->b;
	if (tawcroot_fd_is_reserved(fd)) return TAWC_EBADF;
	if (!out) return TAWC_EFAULT;
	long rv = TAWC_RAW(TAWC_SYS_fstat, fd, (long)out, 0, 0, 0, 0);
	if (rv == 0) {
		int pad = S_ISSOCK(out->st_mode)
			? tawcroot_gamepad_fd_slot(fd) : -1;
		if (pad >= 0) tawcroot_gamepad_stat(out, pad);
		unsigned long c = fd_object_nlink(fd, out->st_mode,
						  out->st_nlink,
						  (unsigned long)out->st_dev,
						  (uint64_t)out->st_ino);
		if (c) out->st_nlink = (__typeof__(out->st_nlink))c;
	}
	return finish_stat_direct(rv, out);
}

/* inotify_add_watch(fd, path, mask): translate the path, then route the
 * kernel call through /proc/self/fd/<base_fd>/<suffix> (no *at variant
 * exists). Untrapped, GLib/GIO file monitors silently watch host paths.
 * IN_DONT_FOLLOW (0x02000000) selects NOFOLLOW resolution. */
static long handle_inotify_add_watch(const tawcroot_syscall_args *args,
				     ucontext_t *uc)
{
	(void)uc;
	int inotify_fd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	unsigned int mask = (unsigned int)args->c;
	if (!gpath) return TAWC_EFAULT;

	tawcroot_path_mode pmode = (mask & 0x02000000U /*IN_DONT_FOLLOW*/)
		? TAWCROOT_PATH_NOFOLLOW
		: TAWCROOT_PATH_FOLLOW;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, AT_FDCWD, gpath,
			      pmode, TAWCROOT_PATH_INTENT_READ, &t);
	if (e) return e;
	char *host_path = scratch->buf[2];
	long bp = tawc_proc_fd_path(host_path, TAWCROOT_PATH_SCRATCH_SIZE,
				    t.fd, t.path);
	if (bp < 0) return bp;
	/* Empty suffix: the watch target is t.fd itself, reached only by
	 * following the /proc magic link. */
	if (!t.path || !*t.path) mask &= ~0x02000000U;
	return TAWC_RAW(TAWC_SYS_inotify_add_watch, inotify_fd,
			(long)host_path, mask, 0, 0, 0);
}

/* v1 link fallback tail (pre-store emulation, kept for stores that
 * cannot exist: no store path configured, store dir uncreatable, or a
 * cross-fs bind source that cannot reach the store by rename): move
 * the real file to the NEW name (RENAME_NOREPLACE preserves link()'s
 * EEXIST) and leave a guest-absolute symlink at the OLD name. The
 * direction matters: the link(tmp, final) + unlink(tmp) publish idiom
 * (git object/pack finalize) must leave real data at the final name.
 * `orig_rv` is the host linkat's failure, reported when the fallback
 * itself cannot proceed. */
static long link_fallback_v1(int src_fd, const char *src_suf,
			     int dst_fd, const char *dst_suf, long orig_rv)
{
	long re = TAWC_RAW(TAWC_SYS_renameat2, src_fd, (long)src_suf,
			   dst_fd, (long)dst_suf, RENAME_NOREPLACE, 0);
	/* EEXIST/EXDEV are errors link() itself defines — surface them.
	 * Anything else means the emulation can't work here; report the
	 * original link failure. */
	if (re == TAWC_EEXIST || re == TAWC_EXDEV) return re;
	if (re) return orig_rv;
	/* Compose the back-symlink's GUEST-absolute target by reverse-
	 * translating the destination's host path. "/" + dst_suf is only
	 * right when dst_fd is the rootfs — for a destination under a
	 * bind the suffix is bind-relative, and the mis-aimed symlink
	 * would dangle the original name (the publish idiom then unlinks
	 * the only working path to the data). A destination we cannot
	 * reverse-translate gets the rollback, not a wrong target. */
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *host       = scratch->buf[0];
	char *abs_target = scratch->buf[1];
	long se = TAWC_EINVAL;
	long hn = tawcroot_proc_fd_to_host_path(dst_fd, host,
						TAWCROOT_PATH_SCRATCH_SIZE);
	if (hn > 0) {
		size_t pos = (size_t)hn;
		if (!tawc_str_append(host, TAWCROOT_PATH_SCRATCH_SIZE,
				     &pos, "/") &&
		    !tawc_str_append(host, TAWCROOT_PATH_SCRATCH_SIZE,
				     &pos, dst_suf) &&
		    tawcroot_host_path_to_guest_abs(host, pos, abs_target,
						    TAWCROOT_PATH_SCRATCH_SIZE)
			    > 0)
			se = TAWC_RAW(TAWC_SYS_symlinkat, (long)abs_target,
				      src_fd, (long)src_suf, 0, 0, 0);
	}
	if (!se) return 0;
	/* Symlink-back failed: roll the rename back so the failed link
	 * leaves the tree unchanged. */
	TAWC_RAW(TAWC_SYS_renameat2, dst_fd, (long)dst_suf,
		 src_fd, (long)src_suf, 0, 0);
	return orig_rv;
}

/* Bind aliases within the instance can use its link store: the bind
 * oracle resolves tokens just like rootfs paths. External/shared binds
 * must not acquire tokens belonging to one instance. Resolve the parent
 * directory through the kernel so spelling aliases cannot widen ownership.
 * The production store layout is <instance>/tawcroot. */
static int link_path_in_instance(int fd, const char *path)
{
	TAWCROOT_PATH_SCRATCH_AUTO(private_scratch);
	char *parent = private_scratch->buf[0];
	char *host = private_scratch->buf[1];
	char *instance = private_scratch->buf[2];
	size_t n = tawcroot_store_host_path_len;
	const char *store = tawcroot_store_host_path;
	if (n < 10 || !tawc_streq(store + n - 9, "/tawcroot")) return 0;
	memcpy(parent, store, n - 9);
	parent[n - 9] = 0;
	long pfd = tawc_openat(AT_FDCWD, parent, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
	if (pfd < 0) return 0;
	long in = tawcroot_proc_fd_to_host_path((int)pfd, instance, TAWCROOT_PATH_SCRATCH_SIZE);
	tawc_close((int)pfd);
	if (in <= 1) return 0;
	if (tawc_str_copy(parent, TAWCROOT_PATH_SCRATCH_SIZE, path) < 0) return 0;
	n = tawc_strlen(parent);
	while (n && parent[n - 1] != '/') --n;
	if (n) parent[n] = 0;
	else { parent[0] = '.'; parent[1] = 0; }
	pfd = tawc_openat(fd, parent, O_PATH | O_DIRECTORY | O_CLOEXEC, 0);
	if (pfd < 0) return 0;
	long hn = tawcroot_proc_fd_to_host_path((int)pfd, host, TAWCROOT_PATH_SCRATCH_SIZE);
	tawc_close((int)pfd);
	if (hn < in || memcmp(host, instance, (size_t)in) ||
	    (host[in] && host[in] != '/')) return 0;
	/* Never manufacture guest names inside the store itself. */
	return !tawc_starts_with(host + in, "/tawcroot/") &&
	       !tawc_streq(host + in, "/tawcroot");
}

static int fs_path_is_bound(const struct fs_path *t)
{
	return t->fd != tawcroot_rootfs_fd &&
	       t->fd != tawcroot_store_link_fd &&
	       tawcroot_fd_is_reserved(t->fd);
}

static int fs_path_in_external_bind(const struct fs_path *t)
{
	return fs_path_is_bound(t) && !link_path_in_instance(t->fd, t->path);
}

/* True when a translate result landed in the explicit `/dev/shm` bind.
 * Its names are IPC objects, published by glibc sem_open as
 * link(tmp, final) + unlink(tmp) on a file it has already mapped: the
 * final name must be that inode (a copy is a different semaphore), and
 * glibc has no EXDEV fallback. The v1 rename keeps the inode. */
static int fs_path_in_shm_bind(const struct fs_path *t)
{
	for (size_t i = 0; i < tawcroot_n_binds; ++i)
		if (tawcroot_binds[i].active &&
		    tawcroot_binds[i].src_fd == t->fd &&
		    tawc_streq(tawcroot_binds[i].dst, "dev/shm"))
			return 1;
	return 0;
}

static int has_slash(const char *s)
{
	for (; *s; ++s)
		if (*s == '/') return 1;
	return 0;
}

/* v1 for two names directly in the `/dev/shm` bind: move the inode to
 * the new name and leave a RELATIVE back-symlink. The resolver skips
 * binds, so the kernel follows it on the host, where a guest-absolute
 * target would dangle. Anything nested gets EXDEV. */
static long link_shm_bind(const struct fs_path *o, const struct fs_path *n,
			  long orig_rv)
{
	if (o->fd != n->fd || has_slash(o->path) || has_slash(n->path))
		return TAWC_EXDEV;
	long re = TAWC_RAW(TAWC_SYS_renameat2, o->fd, (long)o->path,
			   n->fd, (long)n->path, RENAME_NOREPLACE, 0);
	if (re == TAWC_EEXIST || re == TAWC_EXDEV) return re;
	if (re) return orig_rv;
	if (!TAWC_RAW(TAWC_SYS_symlinkat, (long)n->path, o->fd,
		      (long)o->path, 0, 0, 0))
		return 0;
	TAWC_RAW(TAWC_SYS_renameat2, n->fd, (long)n->path,
		 o->fd, (long)o->path, 0, 0);
	return orig_rv;
}

/* A file of the system image (switch `link_copy`, tune.h). On a phone the
 * image lies on file systems of its own, so Android copies where it would
 * link: the backup of a program before an update (RollbackStore), the parts
 * an update keeps (PackageInstallerSession). Here all is one file system,
 * Android links, and the link store would move the original file away; the
 * check of the original files then ends every later start. So such a file
 * never gets a second name: the new name is a copy, as on a phone.
 *
 * The other way would be to report two devices, so that Android copies by
 * itself. That changes the answer of every stat, statx and statfs, and of
 * /proc's mount lists, for each file of the image; this changes one answer
 * of one call that did harm. */
static int host_path_in_image(const char *host, size_t n)
{
	static const char *const tops[] = { "apex", "odm", "odm_dlkm", "product", "system", "system_dlkm",
					    "system_ext", "vendor", "vendor_dlkm" };
	size_t r = tawcroot_rootfs_host_path_len;
	if (!r || n <= r + 1 || memcmp(host, tawcroot_rootfs_host_path, r) != 0 || host[r] != '/') return 0;
	const char *top = host + r + 1;
	for (size_t k = 0; k < sizeof tops / sizeof *tops; k++) {
		size_t i = 0;
		while (tops[k][i] && top[i] == tops[k][i]) i++;
		if (!tops[k][i] && top[i] == '/') return 1;
	}
	return 0;
}

/* The copy: whole and on the disk before it gets its name, so a full disk, a
 * killed process or a power cut leave no part of it there; what was written
 * lies in the link store's tmp/ until the sweep. The original is only read. */
static long copy_in_place_of_link(int src, const struct stat *st, const struct fs_path *tnew)
{
	if (!S_ISREG(st->st_mode)) return TAWC_EXDEV;
	struct stat there;
	if (TAWC_RAW(TAWC_SYS_fstatat, tnew->fd, (long)tnew->path, (long)&there, AT_SYMLINK_NOFOLLOW, 0, 0) == 0) return TAWC_EEXIST;
	long dir = tawcroot_linkstore_tmp_dirfd();
	if (dir < 0) return TAWC_EXDEV;                 /* as between two file systems: the caller copies, or gives up */

	long t[2] = { 0, 0 };
	char name[48];
	TAWC_RAW(TAWC_SYS_clock_gettime, 0 /* CLOCK_REALTIME */, (long)t, 0, 0, 0, 0);
	size_t n = 0;
	name[n++] = 'c';                                /* no digit first: never taken for a published name */
	unsigned long part[3] = { (unsigned long)t[0], (unsigned long)t[1], (unsigned long)TAWC_RAW(TAWC_SYS_gettid, 0, 0, 0, 0, 0, 0) };
	for (int i = 0; i < 3; i++) {
		if (i) name[n++] = '-';
		size_t from = n;
		do { name[n++] = (char)('0' + part[i] % 10); part[i] /= 10; } while (part[i] && n - from < 12);
	}
	name[n] = 0;

	long out = tawc_openat((int)dir, name, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0) return out == TAWC_EEXIST ? TAWC_EAGAIN : out;
	long rv = 0;
	for (long left = (long)st->st_size; left > 0;) {
		rv = TAWC_RAW(TAWC_SYS_sendfile, out, src, 0, left > 0x7ffff000L ? 0x7ffff000L : left, 0, 0);
		if (rv == TAWC_EINTR) continue;
		if (rv <= 0) { rv = rv ? rv : TAWC_EIO; break; }
		left -= rv;
	}
	if (rv >= 0) rv = TAWC_RAW(TAWC_SYS_fchmod, out, st->st_mode & 0777, 0, 0, 0, 0);
	if (rv >= 0) rv = TAWC_RAW(TAWC_SYS_fsync, out, 0, 0, 0, 0, 0);
	if (rv >= 0) rv = TAWC_RAW(TAWC_SYS_renameat2, dir, (long)name, tnew->fd, (long)tnew->path, RENAME_NOREPLACE, 0);
	if (rv < 0) TAWC_RAW(TAWC_SYS_unlinkat, dir, (long)name, 0, 0, 0, 0);
	else if (tawcroot_owners_on()) tawcroot_owners_created_fd((int)out);
	tawc_close((int)out);
	return rv < 0 ? rv : 0;
}

/* 1: the source is a file of the image and *rv the answer to the guest; 0: it is another file. `pfd` is open on the source (O_PATH is enough). */
static int image_file_linked(int pfd, const struct fs_path *tnew, char *host, long *rv)
{
	struct stat st;
	long n = tawcroot_proc_fd_to_host_path(pfd, host, TAWCROOT_PATH_SCRATCH_SIZE);
	/* Which file it is has to be known: the way on would move an original. */
	if (n <= 0) { *rv = n < 0 ? n : TAWC_EXDEV; return 1; }
	if (!host_path_in_image(host, (size_t)n)) return 0;
	/* As the kernel: an app gives no second name to a file it may not change. */
	if (tawcroot_owners_confined()) { *rv = TAWC_EPERM; return 1; }
	long src = tawc_openat(AT_FDCWD, host, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0);
	*rv = src;
	if (src == TAWC_ELOOP) *rv = TAWC_EXDEV;        /* a link of the image */
	if (src < 0) return 1;
	*rv = TAWC_RAW(TAWC_SYS_fstat, src, (long)&st, 0, 0, 0, 0);
	if (!*rv) *rv = S_ISDIR(st.st_mode) ? TAWC_EPERM : copy_in_place_of_link((int)src, &st, tnew);
	tawc_close((int)src);
	return 1;
}

/* linkat AT_EMPTY_PATH source: the file `olddirfd` itself refers to.
 * A store-resident fd (an open link object) is detected BEFORE the
 * host attempt — a host linkat from an object fd would mint an
 * uncounted referrer on any device whose policy allows it. A named
 * in-view source emulates via NEW on its host-real path (the fd's
 * /proc link tracks renames, so this is the current name); a nameless
 * source (memfd, O_TMPFILE, fully unlinked) gets a deliberate EXDEV
 * per the plan (accepted until the tmp/ stage lands).
 *
 * The host attempt's emulation gate includes ENOENT: the kernel
 * refuses unprivileged AT_EMPTY_PATH linkat with ENOENT (the
 * CAP_DAC_READ_SEARCH check), not EPERM — and uses ENOENT for
 * nlink==0 sources too, which the fstat below routes to EXDEV. */
static long linkat_empty_path(struct tawcroot_path_scratch *scratch,
			      int olddirfd, int newdirfd,
			      const char *newpath, int flags)
{
	if (tawcroot_fd_is_reserved(olddirfd)) return TAWC_EBADF;

	struct fs_path tnew;
	long e = translate_at(scratch, 0, newdirfd, newpath,
			      TAWCROOT_PATH_PARENT_CREATE,
			      TAWCROOT_PATH_INTENT_WRITE, &tnew);
	if (e) return e;
	if (tnew.is_root) return TAWC_ENOENT;

	/* Same LATENT upgrade as handle_linkat: the host-path compares
	 * below need the canonical store path only store_open derives. */
	if (tawcroot_store_link_fd < 0 &&
	    tawcroot_linkstore_state() == TAWCROOT_STORE_LATENT)
		(void)tawcroot_linkstore_latent_upgrade();

	char *hostp = scratch->buf[2];
	long hn = tawcroot_proc_fd_to_host_path(olddirfd, hostp,
						TAWCROOT_PATH_SCRATCH_SIZE);
	if (hn <= 0) hostp[0] = 0;

	/* RO-bind source (AT_EMPTY_PATH spelling): a same-fs host linkat
	 * would mint a rootfs-named hardlink whose content stays writable —
	 * the classic RO-bind hardlink escape. EXDEV, like the path form
	 * below (tools degrade to copy). Same stateless host-path ground
	 * truth as the stage-2 fd checks. */
	if (hn > 0 && tawcroot_host_path_in_ro_bind(hostp, (size_t)hn))
		return TAWC_EXDEV;
	/* A second name for a file in shared storage would have no rule. */
	if (hn > 0 && tawcroot_host_path_in_shared(hostp, (size_t)hn))
		return TAWC_EXDEV;
	if (tawcroot_fd_only_lent(olddirfd)) return TAWC_EPERM;
	int into_shared = tawcroot_fd_is_shared(tnew.fd);

	char tok[TAWCROOT_LINK_TOKEN_MAX];
	if (tawcroot_link_host_path_token(hostp, tok, sizeof tok)) {
		if (tawcroot_linkstore_state() != TAWCROOT_STORE_READY)
			return TAWC_EPERM;
		/* Store tokens never land in external/shared binds. */
		if (into_shared || fs_path_in_external_bind(&tnew)) return TAWC_EXDEV;
		return tawcroot_link_add(tok, tnew.fd, tnew.path);
	}
	/* Linkable O_TMPFILE fd: publish (the idiom this flag exists
	 * for — linkat(fd, "", dst, AT_EMPTY_PATH)). */
	if (tawcroot_link_host_path_tmp(hostp, tok, sizeof tok))
		return tawcroot_link_publish_tmp(tok, tnew.fd, tnew.path);
	if (into_shared) return TAWC_EXDEV;
	long made;
	if ((tawcroot_tune & TAWC_TUNE_LINK_COPY) && image_file_linked(olddirfd, &tnew, scratch->buf[3], &made)) return made;

	long rv = TAWC_RAW(TAWC_SYS_linkat, olddirfd, (long)"",
			   tnew.fd, (long)tnew.path, flags, 0);
	if (rv == 0 ||
	    (rv != TAWC_EACCES && rv != TAWC_EPERM && rv != TAWC_ENOENT))
		return rv;

	struct stat st;
	if (TAWC_RAW(TAWC_SYS_fstat, olddirfd, (long)&st, 0, 0, 0, 0) != 0)
		return rv;
	if (S_ISDIR(st.st_mode)) return rv;
	if (st.st_nlink == 0 || hostp[0] != '/') return TAWC_EXDEV;

	/* The /proc link is best-effort: verify it still names THIS inode
	 * (a racing rename/unlink or a " (deleted)" suffix must not make
	 * NEW move some other file into the store), and that it lies
	 * inside the guest view (rootfs or a bind) — moving an arbitrary
	 * app-reachable host file into the store would strand a token
	 * symlink nothing outside tawcroot can read. */
	struct stat pst;
	if (TAWC_RAW(TAWC_SYS_fstatat, AT_FDCWD, (long)hostp, (long)&pst,
		     AT_SYMLINK_NOFOLLOW, 0, 0) != 0 ||
	    pst.st_dev != st.st_dev || pst.st_ino != st.st_ino)
		return TAWC_EXDEV;
	char *gview = scratch->buf[3];
	if (tawcroot_host_path_to_guest_abs(hostp, (size_t)hn, gview,
					    TAWCROOT_PATH_SCRATCH_SIZE) <= 0)
		return TAWC_EXDEV;

	/* Bind names may use the store only inside this instance. The
	 * fd-only source is checked by its canonical host path. */
	int src_in_bind =
		!(hn >= (long)tawcroot_rootfs_host_path_len &&
		  memcmp(hostp, tawcroot_rootfs_host_path,
			 tawcroot_rootfs_host_path_len) == 0 &&
		  ((size_t)hn == tawcroot_rootfs_host_path_len ||
		   hostp[tawcroot_rootfs_host_path_len] == '/'));
	if (fs_path_in_external_bind(&tnew) ||
	    (src_in_bind && !link_path_in_instance(AT_FDCWD, hostp)))
		return TAWC_EXDEV;

	switch (tawcroot_linkstore_state()) {
	case TAWCROOT_STORE_READY:
	case TAWCROOT_STORE_LATENT: {
		long nrv = tawcroot_link_new(AT_FDCWD, hostp,
					     tnew.fd, tnew.path);
		if (nrv == TAWC_EPERM &&
		    tawcroot_linkstore_state() == TAWCROOT_STORE_DEGRADED)
			return rv;
		if ((nrv == TAWC_EXDEV || nrv == TAWC_EPERM) &&
		    (src_in_bind || fs_path_is_bound(&tnew))) return nrv;
		if (nrv == TAWC_EXDEV || nrv == TAWC_EPERM)
			return link_fallback_v1(AT_FDCWD, hostp,
						tnew.fd, tnew.path, rv);
		return nrv;
	}
	case TAWCROOT_STORE_DEGRADED:
		return rv;
	default:
		if (src_in_bind || fs_path_is_bound(&tnew)) return TAWC_EXDEV;
		return link_fallback_v1(AT_FDCWD, hostp,
					tnew.fd, tnew.path, rv);
	}
}

/* Is the file to link one in shared storage, by its path or through a link
 * in /proc? A second name outside would have no rule, and the link store
 * would leave a link where the file was. `host` is a scratch buffer. */
static int link_source_in_shared(const struct fs_path *told,
				 tawcroot_path_mode mode, char *host)
{
	if (tawcroot_fd_is_shared(told->fd)) return 1;
	if (mode != TAWCROOT_PATH_FOLLOW || !tawcroot_view_has_shared()) return 0;
	long fd = tawc_openat(told->fd, told->path, O_PATH | O_CLOEXEC, 0);
	if (fd < 0) return 0;
	long n = tawcroot_proc_fd_to_host_path((int)fd, host, TAWCROOT_PATH_SCRATCH_SIZE);
	tawc_close((int)fd);
	return n > 0 && tawcroot_host_path_in_shared(host, (size_t)n);
}

/* linkat: translate both operands, then emulate.
 *
 * Order matters (docs/tawcroot/link-emulation.md):
 *   1. Emulated-name source is detected BEFORE the host attempt —
 *      symlinks are a different SELinux class (lnk_file), so a host
 *      linkat could *succeed* and hardlink the token symlink itself:
 *      a phantom referrer the count never learns about. (The emulator
 *      policy denies lnk_file link too, but other devices may not.)
 *   2. A source already inside the store is store-aware: ADD with the
 *      token from the path. The resolver catches token names in the
 *      rootfs view (FOLLOW lands on link/); the O_PATH backstop below
 *      catches every other FOLLOW spelling (/proc/self/fd/N through a
 *      /proc bind is the live one). NEW must never rename a
 *      store-resident source — that would rename the object itself
 *      out of link/, dangling the whole cluster.
 *   3. Otherwise host linkat first; only EACCES/EPERM engages the
 *      emulation, and a directory source keeps the kernel's EPERM. */
static long linkat_impl(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int          olddirfd = (int)args->a;
	const char  *oldpath  = (const char *)(uintptr_t)args->b;
	int          newdirfd = (int)args->c;
	const char  *newpath  = (const char *)(uintptr_t)args->d;
	int          flags    = (int)args->e;

	/* AT_SYMLINK_FOLLOW (0x400) selects whether the source is followed
	 * if it's a symlink. Default: don't follow (link to the symlink).
	 * The destination is a new entry → PARENT_CREATE. */
	tawcroot_path_mode src_mode = (flags & 0x400 /*AT_SYMLINK_FOLLOW*/)
		? TAWCROOT_PATH_FOLLOW
		: TAWCROOT_PATH_NOFOLLOW;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);

	if (flags & AT_EMPTY_PATH) {
		long empty = guest_path_is_empty(oldpath);
		if (empty < 0) return empty;
		if (empty)
			return linkat_empty_path(scratch, olddirfd,
						 newdirfd, newpath, flags);
	}

	/* /dev/shm names live in the in-handler table (shm.h), on no
	 * filesystem: a link between two of them is a table operation.
	 * glibc's sem_open publishes each new semaphore that way (temporary
	 * name, link to "sem.<name>", unlink), so without it sem_open fails
	 * ENOENT — and with it Python's multiprocessing locks, pools and
	 * queues. The source is fetched once into slot 0 and classified;
	 * every other linkat translates that same copy exactly as before. */
	long fe = fetch_guest_path(scratch, 0, oldpath);
	if (fe) return fe;
	{
		const char *shm_old, *shm_new;
		if (classify_shm(scratch->buf[0], &shm_old) == SHM_PEEK_NAME) {
			fe = fetch_guest_path(scratch, 2, newpath);
			if (fe) return fe;
			if (classify_shm(scratch->buf[2], &shm_new) == SHM_PEEK_NAME)
				return tawcroot_shm_link(shm_old, shm_new);
		}
	}

	/* Source translates with READ intent — translation must succeed
	 * for us to learn told.ro; the write-refusal decision is the
	 * handler-level EXDEV below, not the central EROFS. The dst's
	 * PARENT_CREATE is forced write, so both-in-RO EROFSes there
	 * first. */
	struct fs_path told, tnew;
	/* An app gives no second name to a file it may not change: by that name
	 * it could. (Android's kernel asks for the owner here.) */
	int foreign = tawcroot_owners_confined() &&
		      translate_local(scratch, 0, olddirfd, src_mode,
				      TAWCROOT_PATH_INTENT_WRITE, &told) == TAWC_EACCES;
	/* By the path in a bind: whether the file lies in the shared storage is asked of told.fd (link_source_in_shared). */
	long e1 = translate_leaf(scratch, 0, olddirfd, src_mode,
				 TAWCROOT_PATH_INTENT_READ, 0, &told);
	if (e1) return e1;
	long e2 = translate_at(scratch, 2, newdirfd, newpath,
			       TAWCROOT_PATH_PARENT_CREATE,
			       TAWCROOT_PATH_INTENT_WRITE, &tnew);
	if (e2) return e2;
	/* Kernel: a root/empty operand to link is ENOENT (the empty-name
	 * lookup), not EINVAL. */
	if (told.is_root || tnew.is_root) return TAWC_ENOENT;

	/* RO-bind source: refuse with EXDEV, deliberately. Kernel-faithful
	 * for every cross-fs RO bind (system partitions, shared storage;
	 * `cp -al` and git degrade to copy on EXDEV). For a SAME-fs RO
	 * bind the host linkat would succeed and hand out a rootfs-named
	 * hardlink whose content is then writable — the classic
	 * RO-bind-mount hardlink escape — so we diverge from kernel
	 * fidelity on purpose and refuse. Documented divergence
	 * (docs/tawcroot/path-translation.md §"Read-only binds"). */
	if (told.ro) return TAWC_EXDEV;
	if (link_source_in_shared(&told, src_mode, scratch->buf[0])) return TAWC_EXDEV;
	if (foreign) return TAWC_EPERM;
	int into_shared = tawcroot_fd_is_shared(tnew.fd);

	/* A LATENT process may be running beside one that already minted
	 * the store (it is created lazily, so any long-lived guest that
	 * started before the distro's first emulated hardlink is LATENT).
	 * Open it BEFORE source detection: with the store fds closed the
	 * probes below all skip, and an existing token name would be
	 * treated as a plain symlink source — a phantom referrer where
	 * host policy allows lnk_file links, a nested token object (both
	 * names ENOENT) where it doesn't. Cold: linkat only, and one
	 * existence probe per call while LATENT. */
	if (tawcroot_store_link_fd < 0 &&
	    tawcroot_linkstore_state() == TAWCROOT_STORE_LATENT)
		(void)tawcroot_linkstore_latent_upgrade();

	if (tawcroot_store_link_fd >= 0) {
		int  ready = tawcroot_linkstore_state()
			     == TAWCROOT_STORE_READY;
		char tok[TAWCROOT_LINK_TOKEN_MAX];
		const char *add_tok = 0;
		if (told.fd == tawcroot_store_link_fd) {
			/* FOLLOW resolution landed in the store. A residual
			 * '/' means a token was used as a directory. */
			for (const char *q = told.path; *q; q++)
				if (*q == '/') return TAWC_ENOTDIR;
			add_tok = told.path;
		} else if (src_mode == TAWCROOT_PATH_NOFOLLOW &&
			   tawcroot_link_leaf_token(told.fd, told.path, tok,
						    sizeof tok) == 1) {
			add_tok = tok;
		} else if (src_mode == TAWCROOT_PATH_FOLLOW) {
			/* Mandatory backstop: FOLLOW spellings the resolver
			 * never sees can still land on an object —
			 * /proc/self/fd/N routes through the /proc bind
			 * (binds skip the resolver) and its magic-link
			 * target is the raw store path. O_PATH-open the
			 * source (kernel chases the leaf, magic links
			 * included) and compare its host path against
			 * <store>/link/. Guest-authored absolute symlinks
			 * can't forge this: the resolver folds their
			 * targets into the guest view before we get here. */
			long pfd = tawc_openat(told.fd, told.path,
					       O_PATH | O_CLOEXEC, 0);
			if (pfd >= 0) {
				char *hostp = scratch->buf[0];
				long hn = tawcroot_proc_fd_to_host_path(
					(int)pfd, hostp,
					TAWCROOT_PATH_SCRATCH_SIZE);
				tawc_close((int)pfd);
				if (hn > 0 &&
				    tawcroot_link_host_path_token(
					    hostp, tok, sizeof tok))
					add_tok = tok;
				/* Linkable O_TMPFILE via the magic-link
				 * spelling (open(2)'s documented publish
				 * idiom): one atomic rename. */
				else if (hn > 0 &&
					 tawcroot_link_host_path_tmp(
						 hostp, tok, sizeof tok))
					return tawcroot_link_publish_tmp(
						tok, tnew.fd, tnew.path);
			}
		}
		if (add_tok) {
			/* Degraded store: mutations refuse; raw EPERM. */
			if (!ready) return TAWC_EPERM;
			/* Store tokens never land in external/shared binds. */
			if (into_shared || fs_path_in_external_bind(&tnew)) return TAWC_EXDEV;
			return tawcroot_link_add(add_tok, tnew.fd, tnew.path);
		}
	}
	if (into_shared) return TAWC_EXDEV;
	if (tawcroot_tune & TAWC_TUNE_LINK_COPY) {
		long made, pfd = tawc_openat(told.fd, told.path, O_PATH | O_CLOEXEC | (src_mode == TAWCROOT_PATH_FOLLOW ? 0 : O_NOFOLLOW), 0);
		if (pfd < 0) return pfd;        /* as above: not looked at, not moved */
		int image = image_file_linked((int)pfd, &tnew, scratch->buf[0], &made);
		tawc_close((int)pfd);
		if (image) return made;
	}

	long rv = TAWC_RAW(TAWC_SYS_linkat, told.fd, (long)told.path,
			   tnew.fd, (long)tnew.path, flags, 0);
	if (rv == 0 || (rv != TAWC_EACCES && rv != TAWC_EPERM))
		return rv;

	/* link(2) on a directory is the kernel's own EPERM,
	 * indistinguishable from an SELinux denial by errno alone —
	 * emulating it would "hardlink" the directory by renaming it
	 * away. Stat and pass the kernel's error through. */
	struct stat st;
	long te = TAWC_RAW(TAWC_SYS_fstatat, told.fd, (long)told.path,
			   (long)&st, AT_SYMLINK_NOFOLLOW, 0, 0);
	if (te || S_ISDIR(st.st_mode)) return rv;

	/* A plain-symlink NOFOLLOW source becomes a symlink OBJECT: NEW
	 * renames the symlink itself into link/ (fstatat above is
	 * NOFOLLOW, so the token is the symlink's inode), and the
	 * resolver splices the object's target back into the guest walk
	 * (readlink_store oracle member) — real hardlinked-symlink
	 * semantics, relative targets resolving against each NAME's
	 * directory. */

	/* Shared/host binds cannot contain instance-owned tokens. A legacy
	 * rename/back-symlink is not a hardlink: deleting dst destroys src.
	 * Keep EXDEV for those paths so hardlink-or-copy callers safely copy.
	 * Within /dev/shm, only the rename keeps sem_open working. */
	if (fs_path_in_shm_bind(&told) && fs_path_in_shm_bind(&tnew))
		return link_shm_bind(&told, &tnew, rv);
	if (fs_path_in_external_bind(&told) || fs_path_in_external_bind(&tnew))
		return TAWC_EXDEV;

	switch (tawcroot_linkstore_state()) {
	case TAWCROOT_STORE_READY:
	case TAWCROOT_STORE_LATENT: {
		long nrv = tawcroot_link_new(told.fd, told.path,
					     tnew.fd, tnew.path);
		/* EXDEV: the source cannot reach the store by rename
		 * (cross-fs bind) — degrade to the v1 emulation, both
		 * ends stay on the bind's fs. EPERM: the store could not
		 * be created/locked — v1 keeps today's behavior — UNLESS
		 * the lock-time version re-check just flipped the store
		 * to DEGRADED (newer format): then raw EPERM, no writes. */
		if (nrv == TAWC_EPERM &&
		    tawcroot_linkstore_state() == TAWCROOT_STORE_DEGRADED)
			return rv;
		if ((nrv == TAWC_EXDEV || nrv == TAWC_EPERM) &&
		    (fs_path_is_bound(&told) || fs_path_is_bound(&tnew))) return nrv;
		if (nrv == TAWC_EXDEV || nrv == TAWC_EPERM)
			return link_fallback_v1(told.fd, told.path,
						tnew.fd, tnew.path, rv);
		return nrv;
	}
	case TAWCROOT_STORE_DEGRADED:
		return rv;  /* newer store: raw EPERM, zero corruption */
	default:
		if (fs_path_is_bound(&told) || fs_path_is_bound(&tnew)) return TAWC_EXDEV;
		return link_fallback_v1(told.fd, told.path,
					tnew.fd, tnew.path, rv);
	}
}

/* linkat can turn its source into an emulated-hardlink symlink by
 * many routes (linkstore.h), so drop the whole path cache after any
 * attempt rather than track each. linkat is rare next to lookups. */
static long handle_linkat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	long rv = linkat_impl(args, uc);
	tawcroot_pathcache_mutated(tawcroot_rootfs_fd, "");
	return rv;
}

/* renameat2 — translate both operands; old is PARENT_REMOVE, new is
 * PARENT_CREATE. The kernel takes (olddirfd, oldpath, newdirfd, newpath,
 * flags); when the guest passes non-AT_FDCWD dirfds with relative paths
 * we let the kernel resolve off the dirfd (see translate_at).
 * Both renameat and renameat2 funnel through here — renameat just passes
 * flags=0 to the kernel renameat2 (the latter is a strict superset and
 * present on every kernel we target). */
/* Both names change: the source goes away, the destination is
 * replaced (or swapped in, for RENAME_EXCHANGE). */
static void rename_mutated(const struct fs_path *told,
			   const struct fs_path *tnew)
{
	tawcroot_pathcache_mutated(told->fd, told->path);
	tawcroot_pathcache_mutated(tnew->fd, tnew->path);
}

static long do_renameat(int olddirfd, const char *oldpath,
			int newdirfd, const char *newpath,
			unsigned int rflags)
{
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	/* Both operands are forced-write modes → uniform EROFS when
	 * either lands in an RO bind, BEFORE any host attempt or
	 * emulation branch. (Kernel gives EXDEV for the cross-mount
	 * flavor; uniform EROFS is equally terminal for `mv`.) */
	struct fs_path told, tnew;
	long e1 = translate_at(scratch, 0, olddirfd, oldpath,
			       TAWCROOT_PATH_PARENT_REMOVE,
			       TAWCROOT_PATH_INTENT_WRITE, &told);
	if (e1) return e1;
	long e2 = translate_at(scratch, 2, newdirfd, newpath,
			       TAWCROOT_PATH_PARENT_CREATE,
			       TAWCROOT_PATH_INTENT_WRITE, &tnew);
	if (e2) return e2;
	if (told.is_root || tnew.is_root) return TAWC_EINVAL;
	if (tawcroot_fd_is_shared(told.fd) != tawcroot_fd_is_shared(tnew.fd)) return TAWC_EXDEV;

	/* Hardlink emulation. Only the plain-replace shape needs work:
	 *  - both names resolve to the same token → POSIX same-inode
	 *    no-op (return 0, both names remain; the kernel does this by
	 *    inode, we do it by token);
	 *  - dst is an emulated name → CLOBBER: rename under the store
	 *    lock, then decrement the clobbered cluster.
	 * NOREPLACE gets the kernel's EEXIST off the symlink itself;
	 * EXCHANGE atomically swaps the two entries with no count change;
	 * src-emulated needs nothing (opaque targets are location-
	 * independent). */
	if (tawcroot_store_link_fd >= 0 &&
	    !(rflags & (RENAME_NOREPLACE | RENAME_EXCHANGE))) {
		char ntok[TAWCROOT_LINK_TOKEN_MAX];
		if (tawcroot_link_leaf_token(tnew.fd, tnew.path, ntok,
					     sizeof ntok) == 1) {
			char otok[TAWCROOT_LINK_TOKEN_MAX];
			if (tawcroot_link_leaf_token(told.fd, told.path, otok,
						     sizeof otok) == 1 &&
			    tawc_streq(otok, ntok))
				return 0;
			if (tawcroot_linkstore_state()
			    == TAWCROOT_STORE_READY) {
				long rv = tawcroot_link_clobber(
					told.fd, told.path,
					tnew.fd, tnew.path, rflags);
				rename_mutated(&told, &tnew);
				return rv;
			}
			/* Non-READY store: plain rename below — the
			 * clobbered object leaks (overcount, safe). */
		}
	}
	/* --owners: a replaced target's inode may die. */
	int pin = tawcroot_owners_pin(tnew.fd, tnew.path);
	long rv = TAWC_RAW(TAWC_SYS_renameat2, told.fd, (long)told.path,
			   tnew.fd, (long)tnew.path, rflags, 0);
	tawcroot_owners_unpin(pin);
	rename_mutated(&told, &tnew);
	return rv;
}

static long handle_renameat2(const tawcroot_syscall_args *args,
			     ucontext_t *uc)
{
	(void)uc;
	return do_renameat((int)args->a,
			   (const char *)(uintptr_t)args->b,
			   (int)args->c,
			   (const char *)(uintptr_t)args->d,
			   (unsigned int)args->e);
}

static long handle_renameat(const tawcroot_syscall_args *args,
			    ucontext_t *uc)
{
	(void)uc;
	return do_renameat((int)args->a,
			   (const char *)(uintptr_t)args->b,
			   (int)args->c,
			   (const char *)(uintptr_t)args->d, 0);
}

/* truncate(path, length). POSIX says it follows symlinks; there is no
 * truncateat or AT_-variant in the kernel, so we openat(O_WRONLY) and
 * ftruncate. The dance leaks one fd per call into our internal range
 * (which Phase 0.5 will protect from guest close() — we close it
 * ourselves before returning, so the guest can't observe the fd).
 *
 * On x86_64 this is also legacy (number 76). On aarch64, glibc's
 * truncate(2) wrapper goes through this same syscall (number 45).
 * Trap on both arches. */
static long handle_truncate(const tawcroot_syscall_args *args,
			    ucontext_t *uc)
{
	(void)uc;
	const char *gpath = (const char *)(uintptr_t)args->a;
	long len          = (long)args->b;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, AT_FDCWD, gpath,
			      TAWCROOT_PATH_FOLLOW,
			      TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	/* t.fd is a directory in every translation path (rootfs or a
	 * bind src, both opened O_DIRECTORY at init), so empty t.path means
	 * the kernel would EISDIR truncate(2) on the dir. */
	if (t.is_root) return TAWC_EISDIR;

	long fd = tawc_openat(t.fd, t.path,
			      O_WRONLY | O_CLOEXEC, 0);
	if (fd < 0) return fd;
	long rv = TAWC_RAW(TAWC_SYS_ftruncate, (long)fd, len, 0, 0, 0, 0);
	tawc_close((int)fd);
	return rv;
}

#if defined(__x86_64__)
/* Legacy x86_64 path-bearing syscalls. Android's untrusted_app filter
 * RET_TRAPs these (the lp64-`access`-on-x86_64 issue documented in
 * notes/proot.md). We translate to the *at variant in the handler,
 * which is the cleanest version of the kludge proot's
 * src/tracee/seccomp.c carries. */

/* Re-dispatch a legacy syscall as its modern *at counterpart by
 * rebuilding the argument frame. `nr` is preserved so nr-sensitive
 * handlers (handle_faccessat's faccessat2 check) still see the
 * original syscall number. */
static long via_at(tawcroot_handler_fn fn, const tawcroot_syscall_args *args,
		   ucontext_t *uc, long a, long b, long c, long d, long e)
{
	tawcroot_syscall_args s = *args;
	s.a = a; s.b = b; s.c = c; s.d = d; s.e = e;
	return fn(&s, uc);
}

static long handle_stat(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_newfstatat, args, uc,
		AT_FDCWD, args->a, args->b, 0, 0); }

static long handle_lstat(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_newfstatat, args, uc,
		AT_FDCWD, args->a, args->b, AT_SYMLINK_NOFOLLOW, 0); }

static long handle_access(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_faccessat, args, uc,
		AT_FDCWD, args->a, args->b, 0, 0); }

static long handle_readlink(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_readlinkat, args, uc,
		AT_FDCWD, args->a, args->b, args->c, 0); }

static long handle_chmod(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_fchmodat, args, uc,
		AT_FDCWD, args->a, args->b, 0, 0); }

static long handle_mkdir(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_mkdirat, args, uc,
		AT_FDCWD, args->a, args->b, 0, 0); }

static long handle_unlink(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_unlinkat, args, uc, AT_FDCWD, args->a, 0, 0, 0); }

static long handle_rmdir(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_unlinkat, args, uc,
		AT_FDCWD, args->a, AT_REMOVEDIR, 0, 0); }

/* Legacy chown/lchown route through handle_fchownat: same translation,
 * existence probe, and euid-gated fake. args->nr is preserved by
 * via_at, so one handler serves both (lchown adds NOFOLLOW). */
static long handle_chown_legacy(const tawcroot_syscall_args *args,
				ucontext_t *uc)
{
	int flags = args->nr == TAWC_SYS_lchown ? AT_SYMLINK_NOFOLLOW : 0;
	return via_at(handle_fchownat, args, uc,
		      AT_FDCWD, args->a, args->b, args->c, flags);
}

/* Legacy x86_64 link(oldpath, newpath): linkat with flags=0 (source is
 * NOFOLLOW). */
static long handle_link_legacy(const tawcroot_syscall_args *args,
			       ucontext_t *uc)
{ return via_at(handle_linkat, args, uc,
		AT_FDCWD, args->a, AT_FDCWD, args->b, 0); }

/* Legacy x86_64 symlink(target, linkpath). */
static long handle_symlink_legacy(const tawcroot_syscall_args *args,
				  ucontext_t *uc)
{ return via_at(handle_symlinkat, args, uc,
		args->a, AT_FDCWD, args->b, 0, 0); }

/* Legacy x86_64 rename(oldpath, newpath). */
static long handle_rename_legacy(const tawcroot_syscall_args *args,
				 ucontext_t *uc)
{
	(void)uc;
	return do_renameat(AT_FDCWD,
			   (const char *)(uintptr_t)args->a,
			   AT_FDCWD,
			   (const char *)(uintptr_t)args->b, 0);
}

/* Legacy x86_64 open(path, flags, mode). Glibc on Android always
 * uses openat (NR 257) because Android's stacked filter RET_TRAPs
 * NR 2 and glibc has fallback logic, but a static binary or non-
 * glibc libc that issues raw NR 2 directly would otherwise bypass
 * tawcroot's path translation (kernel sees the literal guest path
 * against the host fs). Route through handle_openat with
 * dirfd = AT_FDCWD so legacy callers get the same translation as
 * modern openat callers. */
static long handle_open_legacy(const tawcroot_syscall_args *args,
			       ucontext_t *uc)
{ return via_at(handle_openat, args, uc,
		AT_FDCWD, args->a, args->b, args->c, 0); }

/* Legacy x86_64 creat(path, mode) ≡ open(path, O_WRONLY|O_CREAT|O_TRUNC).
 * Same routing rationale as handle_open_legacy. */
static long handle_creat(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_openat, args, uc,
		AT_FDCWD, args->a, O_WRONLY | O_CREAT | O_TRUNC, args->b, 0); }

/* Shared tail for the legacy time-setting trio: translate (dirfd, path)
 * and issue utimensat with a kernel-side timespec[2] (or NULL = now).
 * All three follow leaf symlinks (none has an AT_SYMLINK_NOFOLLOW). */
static long utimensat_via_translate(int dirfd, const char *gpath,
				    const long ts[4])
{
	if (!gpath) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	struct fs_path t;
	long e = translate_at(scratch, 0, dirfd, gpath,
			      TAWCROOT_PATH_FOLLOW,
			      TAWCROOT_PATH_INTENT_WRITE, &t);
	if (e) return e;
	const char *p = t.is_root ? "." : t.path;
	return TAWC_RAW(TAWC_SYS_utimensat, t.fd, (long)p,
			(long)ts, 0, 0, 0);
}

/* Legacy x86_64 utime(path, struct utimbuf*): two time_t seconds. */
static long handle_utime(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const char *gpath = (const char *)(uintptr_t)args->a;
	const void *gtimes = (const void *)(uintptr_t)args->b;
	if (!gtimes)
		return utimensat_via_translate(AT_FDCWD, gpath, 0);
	long sec[2];
	long e = tawc_copy_from_guest(sec, sizeof sec, gtimes);
	if (e < 0) return e;
	long ts[4] = { sec[0], 0, sec[1], 0 };
	return utimensat_via_translate(AT_FDCWD, gpath, ts);
}

/* timeval[2] → timespec[2] with the kernel's EINVAL range check. */
static long timeval_pair_to_ts(const void *gtimes, long ts[4])
{
	long tv[4];  /* {sec, usec} x2 */
	long e = tawc_copy_from_guest(tv, sizeof tv, gtimes);
	if (e < 0) return e;
	if (tv[1] < 0 || tv[1] >= 1000000 ||
	    tv[3] < 0 || tv[3] >= 1000000) return TAWC_EINVAL;
	ts[0] = tv[0]; ts[1] = tv[1] * 1000;
	ts[2] = tv[2]; ts[3] = tv[3] * 1000;
	return 0;
}

/* Legacy x86_64 utimes(path, struct timeval[2]). */
static long handle_utimes(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const char *gpath = (const char *)(uintptr_t)args->a;
	const void *gtimes = (const void *)(uintptr_t)args->b;
	if (!gtimes)
		return utimensat_via_translate(AT_FDCWD, gpath, 0);
	long ts[4];
	long e = timeval_pair_to_ts(gtimes, ts);
	if (e < 0) return e;
	return utimensat_via_translate(AT_FDCWD, gpath, ts);
}

/* Legacy x86_64 futimesat(dirfd, path, struct timeval[2]). */
static long handle_futimesat(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	int dirfd = (int)args->a;
	const char *gpath = (const char *)(uintptr_t)args->b;
	const void *gtimes = (const void *)(uintptr_t)args->c;
	if (!gtimes)
		return utimensat_via_translate(dirfd, gpath, 0);
	long ts[4];
	long e = timeval_pair_to_ts(gtimes, ts);
	if (e < 0) return e;
	return utimensat_via_translate(dirfd, gpath, ts);
}

/* Legacy x86_64 mknod(path, mode, dev). aarch64 has no mknod — only
 * mknodat — so this is x86_64-only. */
static long handle_mknod(const tawcroot_syscall_args *args, ucontext_t *uc)
{ return via_at(handle_mknodat, args, uc,
		AT_FDCWD, args->a, args->b, args->c, 0); }
#endif  /* __x86_64__ */

/* statfs(path, buf): translate path, then dispatch using a /proc/self/
 * fd-anchored path. statfs has no fd-relative variant; we could `openat
 * O_PATH` + fstatfs, but on Android-shipped 5.4 kernels fstatfs against
 * an O_PATH fd returns -EBADF. The /proc/self/fd path gets the same
 * effect (kernel resolves through the fd) with no version surprises. */
/* LP64 kernel `struct statfs` mirror (asm-generic/statfs.h; identical
 * on aarch64 and x86_64 — every field is 8 bytes). Local so the
 * ST_RDONLY decoration below can stage the kernel result without
 * pulling <sys/statfs.h> into the freestanding build. */
struct tawc_statfs64 {
	long f_type, f_bsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree;
	int  f_fsid[2];
	long f_namelen, f_frsize, f_flags, f_spare[4];
};
#define TAWC_ST_RDONLY 0x0001

/* Kernel `struct sysinfo` (LP64), only the fields used below. */
struct tawc_sysinfo64 {
	long          uptime;
	unsigned long loads[3];
	unsigned long totalram, freeram, sharedram, bufferram;
	unsigned long totalswap, freeswap;
	unsigned short procs, pad;
	unsigned long totalhigh, freehigh;
	unsigned int  mem_unit;
	char          reserved[4];
};
_Static_assert(sizeof(struct tawc_sysinfo64) == 112,
	       "struct sysinfo is 112 bytes on LP64; the kernel writes all of it");

/* statfs of the emulated /dev/shm (the dir or one of its names): what
 * a default tmpfs there reports — size half of RAM, free = free RAM up
 * to that, nosuid/nodev. The segments really are shmem (memfds), so
 * the numbers describe the memory they come from. Without it statfs
 * said ENOENT: Python's multiprocessing heap (statvfs("/dev/shm")
 * before its arena mkstemp there) raised, and df had no /dev/shm. */
static long shm_statfs(struct tawc_statfs64 *st)
{
	struct tawc_sysinfo64 si;
	unsigned char *z = (unsigned char *)st;
	for (size_t i = 0; i < sizeof *st; i++) z[i] = 0;
	z = (unsigned char *)&si;
	for (size_t i = 0; i < sizeof si; i++) z[i] = 0;
	long rv = TAWC_RAW(TAWC_SYS_sysinfo, (long)&si, 0, 0, 0, 0, 0);
	if (rv) return rv;
	unsigned long unit = si.mem_unit ? si.mem_unit : 1;
	unsigned long blocks = si.totalram / 2 * unit / 4096;
	unsigned long avail = si.freeram * unit / 4096;
	if (avail > blocks) avail = blocks;
	st->f_type = 0x01021994;   /* TMPFS_MAGIC */
	st->f_bsize = st->f_frsize = 4096;
	st->f_blocks = (long)blocks;
	st->f_bfree = st->f_bavail = (long)avail;
	st->f_files = (long)blocks;
	st->f_ffree = (long)avail;
	st->f_namelen = TAWCROOT_SHM_NAME_MAX;
	st->f_flags = 0x0002 | 0x0004;   /* ST_NOSUID | ST_NODEV */
	return 0;
}

static long handle_statfs(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const char *gpath = (const char *)(uintptr_t)args->a;
	void       *out   = (void *)(uintptr_t)args->b;
	if (!gpath || !out) return TAWC_EFAULT;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	long fe = fetch_guest_path(scratch, 0, gpath);
	if (fe) return fe;
	{
		const char *shm_name;
		int kind = classify_shm(scratch->buf[0], &shm_name);
		if (kind != SHM_PEEK_NONE) {
			if (kind == SHM_PEEK_NAME) {
				long a = tawcroot_shm_access_name(shm_name);
				if (a) return a;
			}
			struct tawc_statfs64 st;
			long rv = shm_statfs(&st);
			if (rv) return rv;
			long ce = tawc_copy_to_guest(out, &st, sizeof st);
			return ce < 0 ? ce : 0;
		}
	}
	struct fs_path t;
	long e = translate_local(scratch, 0, AT_FDCWD,
				 TAWCROOT_PATH_FOLLOW,
				 TAWCROOT_PATH_INTENT_READ, &t);
	if (e) return e;
	char *host_path = scratch->buf[2];
	long bp = tawc_proc_fd_path(host_path, TAWCROOT_PATH_SCRATCH_SIZE,
				    t.fd, t.path);
	if (bp < 0) return bp;
	/* Stage the kernel result locally so an RO route can OR
	 * ST_RDONLY into f_flags — `df`, pacman's free-space check, and
	 * RO-detecting installers then see the truth instead of the host
	 * mount's RW answer. Cost vs. the old direct-to-guest write: one
	 * copy_to_guest round-trip on a cold syscall. */
	struct tawc_statfs64 local;
	long rv = TAWC_RAW(TAWC_SYS_statfs, (long)host_path, (long)&local,
			   0, 0, 0, 0);
	if (rv != 0) return rv;
	if (t.ro) local.f_flags |= TAWC_ST_RDONLY;
	if (!t.ro && local.f_bsize > 0 && local.f_blocks > 0 && local.f_bavail > 0) {
		unsigned long bsize = (unsigned long)local.f_bsize;
		unsigned long avail_bytes = (unsigned long)local.f_bavail * bsize;
		const unsigned long min_real = 128UL * 1024UL * 1024UL;
		const unsigned long floor_bytes = 2UL * 1024UL * 1024UL * 1024UL;
		if (avail_bytes >= min_real && avail_bytes < floor_bytes) {
			long floor_blks = (long)(floor_bytes / bsize);
			long max_blks = local.f_blocks / 4;
			if (floor_blks > max_blks) floor_blks = max_blks;
			if (local.f_bavail < floor_blks) local.f_bavail = floor_blks;
			if (local.f_bfree < floor_blks) local.f_bfree = floor_blks;
		}
	}
	long mm = tawcroot_mounts_magic(t.fd);
	if (mm) local.f_type = mm;
	/* /proc/sys is read-only in a container; inits key off that. */
	if ((tawcroot_namespace.session & TAWC_NS_INIT_SESSION) && local.f_type == 0x9fa0 &&
	    t.path && (tawc_streq(t.path, "sys") || tawc_starts_with(t.path, "sys/")))
		local.f_flags |= TAWC_ST_RDONLY;
	if (cgroup_on() &&
	    tawcroot_cgroup_locate(t.fd, t.path, scratch->buf[3], TAWCROOT_PATH_SCRATCH_SIZE))
		local.f_type = TAWCROOT_CGROUP2_SUPER_MAGIC;
	long ce = tawc_copy_to_guest(out, &local, sizeof local);
	return ce < 0 ? ce : 0;
}

/* Path-bearing xattr handlers. The xattr syscalls don't have an *at
 * family; we route through `/proc/self/fd/<base_fd>/<suffix>`. The
 * `l*xattr` variants don't follow leaf symlinks: we use NOFOLLOW path
 * mode (so the resolver leaves the leaf alone) and dispatch to the
 * matching `l*xattr` syscall (the kernel handles the leaf-NOFOLLOW
 * itself).
 *
 * Empty-suffix corner case: if the guest path resolves to the rootfs/
 * bind dir itself (`use_empty == 1`), the dispatched path is just
 * `/proc/self/fd/<n>`, which IS a symlink in procfs. FOLLOW variants
 * are correct (the kernel walks the magic symlink and lands on the
 * dirfd's underlying inode); NOFOLLOW variants would target the
 * procfs entry itself rather than the dirfd's inode — semantically
 * wrong, so we short-circuit `l*xattr` on the empty suffix with
 * -EOPNOTSUPP. Programs almost never l*xattr the rootfs/bind root
 * directly, but the code shouldn't silently misroute when they do.
 *
 * `f*xattr` (fd-based) is NOT trapped — fds are opaque to us and the
 * kernel's resolution against an open fd is already correct.
 *
 * Most calls will return -EOPNOTSUPP / -ENOTSUP from the kernel
 * (Android app-private storage doesn't carry xattrs); the value of
 * trapping is that the guest sees the right errno against the right
 * path rather than a host-relative error. */
/* Virtual root cannot grant Android capabilities. Accept well-formed package
 * metadata writes only after the actual kernel operation denied privilege.
 * No file capability is installed or reported by getxattr.
 *
 * Likewise for SELinux labels: an app uid may not relabel, but a guest's
 * restorecon (init, apexd) treats that as fatal. A denied label write
 * succeeds without effect; getxattr keeps reporting the host label. */
static long capability_metadata(long result, const tawcroot_syscall_args *args)
{
	if (result != TAWC_EPERM && result != TAWC_EACCES) return result;
	char name[32];
	if (tawc_copy_string_from_guest(name, sizeof name, (void *)args->b) < 0)
		return result;
	if (tawc_streq(name, "security.selinux"))
		return args->d > 0 && args->d < 256 && !(args->e & ~3L) && args->e != 3
			? 0 : result;
	if (result != TAWC_EPERM || tawcroot_identity_euid() != 0 ||
	    !tawc_streq(name, "security.capability")) return result;
	if (args->e & ~3L || args->e == 3) return TAWC_EINVAL;
	uint32_t value[6];
	if (args->d != 20 && args->d != 24) return TAWC_EINVAL;
	if (tawc_copy_from_guest(value, (size_t)args->d, (void *)args->c) < 0) return TAWC_EFAULT;
	uint32_t revision = value[0] & ~1u;
	if ((args->d == 20 && revision != 0x02000000u) ||
	    (args->d == 24 && revision != 0x03000000u)) return TAWC_EINVAL;
	return 0;
}

/* Host path for a translated xattr target. Under the root view, the
 * root's own host path reaches it with ordinary dcache lookups; the
 * /proc/self/fd/<n>/ form costs a procfs walk and a magic-link jump on
 * every call (`ls -l` makes one per file). Binds and the empty suffix
 * keep the /proc form. */
static long xattr_host_path(char *out, size_t cap, int fd, const char *suffix)
{
	size_t rl = tawcroot_rootfs_host_path_len;
	if (fd != tawcroot_rootfs_fd || rl == 0 || !suffix[0] ||
	    tawcroot_rootfs_host_path[0] != '/')
		return tawc_proc_fd_path(out, cap, fd, suffix);
	size_t pos = 0;
	long e = tawc_str_append(out, cap, &pos, tawcroot_rootfs_host_path);
	if (!e && tawcroot_rootfs_host_path[rl - 1] != '/')
		e = tawc_str_append(out, cap, &pos, "/");
	if (!e) e = tawc_str_append(out, cap, &pos, suffix);
	return e ? e : (long)pos;
}

#define DECLARE_PATH_XATTR(name, sysnr, narg, pmode, pintent)             \
static long handle_##name(const tawcroot_syscall_args *args, ucontext_t *uc) \
{                                                                          \
	(void)uc;                                                          \
	const char *gpath = (const char *)(uintptr_t)args->a;                  \
	if (!gpath) return TAWC_EFAULT;                                        \
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);                                   \
	struct fs_path t;                                                      \
	long e = translate_at(scratch, 0, AT_FDCWD, gpath, pmode, pintent, &t); \
	if (e) return e;                                                   \
	if (t.is_root && (pmode) == TAWCROOT_PATH_NOFOLLOW) {                  \
		return TAWC_EOPNOTSUPP; /* see big comment above */            \
	}                                                                      \
	char *host_path = scratch->buf[2];                                      \
	long bp = xattr_host_path(host_path, TAWCROOT_PATH_SCRATCH_SIZE,         \
				  t.fd, t.path);                               \
	if (bp < 0) return bp;                                             \
	long result = TAWC_RAW(sysnr, (long)host_path,                            \
			args->b, args->c, args->d,                         \
			(narg) > 4 ? args->e : 0,                          \
			(narg) > 5 ? args->f : 0);                         \
	return ((sysnr) == TAWC_SYS_setxattr || (sysnr) == TAWC_SYS_lsetxattr) \
		? capability_metadata(result, args) : result;                       \
}

DECLARE_PATH_XATTR(setxattr,     TAWC_SYS_setxattr,     5, TAWCROOT_PATH_FOLLOW,
		   TAWCROOT_PATH_INTENT_WRITE)
DECLARE_PATH_XATTR(lsetxattr,    TAWC_SYS_lsetxattr,    5, TAWCROOT_PATH_NOFOLLOW,
		   TAWCROOT_PATH_INTENT_WRITE)
DECLARE_PATH_XATTR(getxattr,     TAWC_SYS_getxattr,     4, TAWCROOT_PATH_FOLLOW,
		   TAWCROOT_PATH_INTENT_READ)
DECLARE_PATH_XATTR(lgetxattr,    TAWC_SYS_lgetxattr,    4, TAWCROOT_PATH_NOFOLLOW,
		   TAWCROOT_PATH_INTENT_READ)
DECLARE_PATH_XATTR(listxattr,    TAWC_SYS_listxattr,    3, TAWCROOT_PATH_FOLLOW,
		   TAWCROOT_PATH_INTENT_READ)
DECLARE_PATH_XATTR(llistxattr,   TAWC_SYS_llistxattr,   3, TAWCROOT_PATH_NOFOLLOW,
		   TAWCROOT_PATH_INTENT_READ)
DECLARE_PATH_XATTR(removexattr,  TAWC_SYS_removexattr,  2, TAWCROOT_PATH_FOLLOW,
		   TAWCROOT_PATH_INTENT_WRITE)
DECLARE_PATH_XATTR(lremovexattr, TAWC_SYS_lremovexattr, 2, TAWCROOT_PATH_NOFOLLOW,
		   TAWCROOT_PATH_INTENT_WRITE)

/* fd-based xattr WRITERS (stage 2). Previously untrapped by design —
 * the kernel's fd resolution is already correct — but an fd opened
 * read-only through an RO bind still accepts metadata writes on the
 * host-RW mount, so trap, RO-check, and pass through raw otherwise.
 * The read-side f*xattr (fgetxattr/flistxattr) stay untrapped. Mostly
 * EOPNOTSUPP on app-data anyway; same-fs RO binds need the refusal. */
static long handle_fsetxattr(const tawcroot_syscall_args *args,
			     ucontext_t *uc)
{
	(void)uc;
	int fd = (int)args->a;
	if (tawcroot_fd_is_reserved(fd)) return TAWC_EBADF;
	long refused = fd_change_refused(fd, 1);
	if (refused) return refused;
	long result = TAWC_RAW(TAWC_SYS_fsetxattr, args->a, args->b, args->c,
			args->d, args->e, 0);
	return capability_metadata(result, args);
}

static long handle_fremovexattr(const tawcroot_syscall_args *args,
				ucontext_t *uc)
{
	(void)uc;
	int fd = (int)args->a;
	if (tawcroot_fd_is_reserved(fd)) return TAWC_EBADF;
	long refused = fd_change_refused(fd, 1);
	if (refused) return refused;
	return TAWC_RAW(TAWC_SYS_fremovexattr, args->a, args->b, 0, 0, 0, 0);
}

void tawcroot_fs_register(void)
{
	tawcroot_dispatch_install(TAWC_SYS_openat,      handle_openat);
	tawcroot_dispatch_install(TAWC_SYS_fstatat,     handle_newfstatat);
	tawcroot_dispatch_install(TAWC_SYS_fstat,       handle_fstat);
	tawcroot_dispatch_install(TAWC_SYS_readlinkat,  handle_readlinkat);
	/* openat2 returns ENOSYS for the caller's older-kernel path.
	 * fchmodat2 is translated here, including O_PATH and empty paths. */
	tawcroot_dispatch_install(TAWC_SYS_openat2,     tawcroot_deny_enosys);
	tawcroot_dispatch_install(TAWC_SYS_fchmodat2,   handle_fchmodat2);
	tawcroot_dispatch_install(TAWC_SYS_inotify_add_watch,
				  handle_inotify_add_watch);
	/* Trap both faccessat (NR 269 aarch64 / 48 x86_64) and the
	 * newer faccessat2 (NR 439). Glibc's `access(2)` wrapper issues
	 * the older faccessat on most kernels (faccessat2 only on
	 * 5.8+ via dlopen-style probe), so without trapping faccessat
	 * we'd let the kernel resolve guest paths against the host
	 * filesystem — fontconfig, ld.so PATH lookups, and any libc
	 * `access()` for an in-rootfs path silently get -ENOENT.
	 * The handler issues an inner faccessat via TAWC_RAW (our own
	 * IP allowlist whitelists it; Android's stacked filter accepts
	 * NR 269 but RET_TRAPs faccessat2). */
	tawcroot_dispatch_install(TAWC_SYS_faccessat,   handle_faccessat);
	tawcroot_dispatch_install(TAWC_SYS_faccessat2,  handle_faccessat);
	tawcroot_dispatch_install(TAWC_SYS_chdir,       handle_chdir);
	tawcroot_dispatch_install(TAWC_SYS_getcwd,      handle_getcwd);
	tawcroot_dispatch_install(TAWC_SYS_mkdirat,     handle_mkdirat);
	tawcroot_dispatch_install(TAWC_SYS_unlinkat,    handle_unlinkat);
	tawcroot_dispatch_install(TAWC_SYS_symlinkat,   handle_symlinkat);
	tawcroot_dispatch_install(TAWC_SYS_fchmodat,    handle_fchmodat);
	tawcroot_dispatch_install(TAWC_SYS_fchmod,      handle_fchmod);
	tawcroot_dispatch_install(TAWC_SYS_fchown,      handle_fchown);
	tawcroot_dispatch_install(TAWC_SYS_fchownat,    handle_fchownat);
	tawcroot_dispatch_install(TAWC_SYS_utimensat,   handle_utimensat);
	tawcroot_dispatch_install(TAWC_SYS_statx,       handle_statx);
	tawcroot_dispatch_install(TAWC_SYS_linkat,      handle_linkat);
	tawcroot_dispatch_install(TAWC_SYS_renameat,    handle_renameat);
	tawcroot_dispatch_install(TAWC_SYS_renameat2,   handle_renameat2);
	tawcroot_dispatch_install(TAWC_SYS_truncate,    handle_truncate);
	tawcroot_dispatch_install(TAWC_SYS_mknodat,     handle_mknodat);
	tawcroot_dispatch_install(TAWC_SYS_statfs,      handle_statfs);

	/* Path-bearing xattr family. f*xattr variants take an fd and stay
	 * untrapped — the kernel's fd-based resolution is already correct.
	 * Most of these will return -EOPNOTSUPP on Android app-private
	 * storage; trapping ensures the failure is against the guest-
	 * visible path rather than a host-relative one. */
	tawcroot_dispatch_install(TAWC_SYS_setxattr,    handle_setxattr);
	tawcroot_dispatch_install(TAWC_SYS_lsetxattr,   handle_lsetxattr);
	tawcroot_dispatch_install(TAWC_SYS_getxattr,    handle_getxattr);
	tawcroot_dispatch_install(TAWC_SYS_lgetxattr,   handle_lgetxattr);
	tawcroot_dispatch_install(TAWC_SYS_listxattr,   handle_listxattr);
	tawcroot_dispatch_install(TAWC_SYS_llistxattr,  handle_llistxattr);
	tawcroot_dispatch_install(TAWC_SYS_removexattr, handle_removexattr);
	tawcroot_dispatch_install(TAWC_SYS_lremovexattr,handle_lremovexattr);
	/* fd-based xattr writers — trapped for the RO-bind stage-2 check
	 * only; non-RO fds pass through raw. */
	tawcroot_dispatch_install(TAWC_SYS_fsetxattr,   handle_fsetxattr);
	tawcroot_dispatch_install(TAWC_SYS_fremovexattr,handle_fremovexattr);

#if defined(__x86_64__)
	/* Legacy x86_64 syscalls — the lp64-`access`-on-x86_64 set that
	 * Android's untrusted_app filter RET_ERRNOs but our TRAP wins. */
	tawcroot_dispatch_install(TAWC_SYS_open,        handle_open_legacy);
	tawcroot_dispatch_install(TAWC_SYS_creat,       handle_creat);
	tawcroot_dispatch_install(TAWC_SYS_utime,       handle_utime);
	tawcroot_dispatch_install(TAWC_SYS_utimes,      handle_utimes);
	tawcroot_dispatch_install(TAWC_SYS_futimesat,   handle_futimesat);
	tawcroot_dispatch_install(TAWC_SYS_stat,        handle_stat);
	tawcroot_dispatch_install(TAWC_SYS_lstat,       handle_lstat);
	tawcroot_dispatch_install(TAWC_SYS_access,      handle_access);
	tawcroot_dispatch_install(TAWC_SYS_readlink,    handle_readlink);
	tawcroot_dispatch_install(TAWC_SYS_chmod,       handle_chmod);
	tawcroot_dispatch_install(TAWC_SYS_chown,       handle_chown_legacy);
	tawcroot_dispatch_install(TAWC_SYS_lchown,      handle_chown_legacy);
	tawcroot_dispatch_install(TAWC_SYS_mkdir,       handle_mkdir);
	tawcroot_dispatch_install(TAWC_SYS_rmdir,       handle_rmdir);
	tawcroot_dispatch_install(TAWC_SYS_unlink,      handle_unlink);
	tawcroot_dispatch_install(TAWC_SYS_link,        handle_link_legacy);
	tawcroot_dispatch_install(TAWC_SYS_symlink,     handle_symlink_legacy);
	tawcroot_dispatch_install(TAWC_SYS_rename,      handle_rename_legacy);
	tawcroot_dispatch_install(TAWC_SYS_mknod,       handle_mknod);
#endif
}
