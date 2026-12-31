/* AF_UNIX socket address translation.
 *
 * `bind(2)` and `connect(2)` take the path INSIDE a `struct sockaddr_un`,
 * not as a separate path argument the kernel resolves through *at-style
 * APIs. The kernel reads `sun_path` directly from the userspace
 * sockaddr and resolves it against the calling task's filesystem
 * namespace — bypassing every translation rule we apply through the
 * dispatch path.
 *
 * Symptom that pushed this in: `pacman-key --init` runs `gpg-agent
 * --daemon`, which calls `bind(fd, &(struct sockaddr_un){.sun_path =
 * "/root/.gnupg/S.gpg-agent"}, ...)`. Without translation the kernel
 * looks for `/root/` on the host, returns -ENOENT, and gpg-agent
 * exits 2.
 *
 * Translation strategy: rebuild the sockaddr on the handler stack with
 * a `/proc/self/fd/<base_fd>/<suffix>` path. The kernel's path resolver
 * handles `/proc/self/fd/N/x/y` correctly — re-rooting the lookup at
 * the directory referenced by fd N. This avoids needing to know the
 * rootfs's host-side prefix and works uniformly for paths that fall
 * through bind-mount sources.
 *
 * `sun_path` is 108 bytes including the trailing NUL, and the
 * production install prefix (/data/data/me.phie.tawc/distros/<id>/
 * rootfs, ~45+ bytes) is spent on every translated path — guest paths
 * that are fine natively would fail with ENAMETOOLONG only under long
 * install prefixes. So the rendering is tiered:
 *
 *   1. `<host_prefix>/<suffix>` — preferred (see render_host_path).
 *   2. `/proc/self/fd/<base_fd>/<suffix>` — when tier 1 overflows or
 *      no host prefix is known. base_fd is the long-lived rootfs/bind
 *      fd, so no fd churn and the string reverse-translates statelessly.
 *   3. `/proc/self/fd/<parent_fd>/<leaf>` — when the suffix itself is
 *      long: anchor an O_PATH fd at the leaf's parent, ~20 bytes plus
 *      the leaf regardless of prefix or guest-path depth. See
 *      render_parent_fd_path for the fd's lifetime.
 *
 * -ENAMETOOLONG only remains for a leaf too long for tier 3 — a path
 * the kernel could not bind natively either, give or take a few bytes.
 *
 * Abstract sockets (`sun_path[0] == '\0'`) are isolated per init
 * session, except for the narrowly named outbound rehost bridges that
 * deliberately live in the app's host namespace. Non-AF_UNIX families
 * pass through unchanged.
 *
 * The recvmsg msg_name / recvfrom src_addr datagram source address is
 * deliberately NOT reverse-translated. msg_name lives inside the guest
 * msghdr, so the seccomp filter can't trap conditionally, and recvmsg
 * is the hottest receive syscall in the system (every Wayland/X11/dbus
 * message) — trapping it would tax all guest receive traffic to cover
 * datagrams from peers that explicitly bound a filesystem path, which
 * no known consumer reads (glibc syslog and sd_notify senders don't
 * bind). Revisit if a workload does path-addressed datagram
 * request/reply: the symptom is vanishing replies, because the
 * host-path source address gets forward-translated again by sendto.
 */

#include <stddef.h>
#include <asm/unistd.h>
#include <stdint.h>
#include <sys/stat.h>
#include <ucontext.h>

#include "dispatch.h"
#include "errno_neg.h"
#include "fdtab.h"
#include "io.h"
#include "identity.h"
#include "owners.h"
#include "path.h"
#include "path_scratch.h"
#include "raw_sys.h"
#include "syscalls_socket.h"
#include "sysnr.h"
#include "tawc_string.h"
#include "tawc_uapi.h"
#include "usercopy.h"
#include "proc_tcp.h"
#include "ports.h"
#include "namespace.h"
#include "netemu.h"
#include "blocking.h"
#include "linkstore.h"
#include "vsock.h"
#include "syscalls_control.h"
#include "fwmark_guest.h"
#include "genl_stub.h"
#include "tune.h"

#define AF_UNIX_FAMILY  1
#define AF_NETLINK_FAMILY  16
#define NETLINK_AUDIT_PROTO 9
#define NETLINK_KOBJECT_UEVENT_PROTO 15
#define NETLINK_NFLOG_PROTO 5
#define NETLINK_NETFILTER_PROTO 12
#define NETLINK_GENERIC_PROTO 16
#define TAWC_MSG_DONTWAIT 0x40
#define SOL_SOCKET_LEVEL 1
#define SO_PEERCRED_OPT 17
#define SOCK_TYPE_MASK  0xf
#define SOCK_DGRAM_TYPE 2

/* sockaddr_nl layout, mirrored locally for the same reason as
 * sockaddr_un below (no kernel headers in the freestanding build):
 *   uint16_t nl_family;  uint16_t nl_pad;
 *   uint32_t nl_pid;     uint32_t nl_groups;   */
struct tawc_sockaddr_nl {
	uint16_t nl_family;
	uint16_t nl_pad;
	uint32_t nl_pid;
	uint32_t nl_groups;
};

/* sockaddr_un layout, mirrored locally to avoid pulling <sys/un.h>:
 *   uint16_t sun_family;
 *   char     sun_path[108];
 * Total 110 bytes.
 *
 * We don't include <linux/un.h> because the freestanding handler build
 * runs without sysroot includes for kernel headers. This local mirror
 * matches the kernel ABI and stays small. */
struct tawc_sockaddr_un {
	uint16_t sun_family;
	char     sun_path[108];
};

/* Uevent-monitor stub sockets (issue: sdl-haptic-udev-netlink-kills-
 * video-init).
 *
 * `socket(AF_NETLINK, *, NETLINK_KOBJECT_UEVENT)` is denied to
 * untrusted_app by Android's SELinux policy (EACCES), and libudev
 * treats that as fatal: `udev_monitor_new_from_netlink()` returns NULL,
 * so `SDL_UDEV_Init()` fails, so `SDL_INIT_HAPTIC` fails — and SDL3's
 * SDL_Init is atomic, tearing the already-initialized video subsystem
 * back down. Net effect: any SDL game whose main `SDL_Init` asks for
 * video and haptic together dies reporting "Video subsystem has not
 * been initialized" (DOOM Retro does; SuperTuxKart inits haptic
 * separately and only logs a warning).
 *
 * When the kernel denies the socket we hand back an AF_UNIX datagram
 * socket that nothing ever sends to: creation succeeds, reads block /
 * EAGAIN forever, poll never fires. That is a truthful emulation, not
 * a lie — an app uid genuinely cannot receive device hotplug events on
 * Android, and it matches how libudev already behaves in a container
 * (device-monitor.c drops to MONITOR_GROUP_NONE when no udevd is
 * running, so the socket exists but is subscribed to nothing).
 * Consumers then enumerate zero devices, which is what a desktop with
 * no force-feedback hardware looks like.
 *
 * We only substitute after the real syscall fails with EACCES/EPERM, so
 * on a host where netlink works the guest keeps the real socket and
 * real events.
 *
 * The stub binds itself to an abstract name carrying TAWC_UEVENT_TAG so
 * later syscalls can recognize it with no fd bookkeeping: no table to
 * keep in sync across fork/exec, and nothing to confuse when the guest
 * closes the fd and the kernel reuses the number for something else.
 * libudev's remaining calls then work out: `setsockopt(SO_PASSCRED)` is
 * native on AF_UNIX, `bind()` of a sockaddr_nl is answered 0 (see
 * handle_bind), and `getsockname()` reports a synthesized sockaddr_nl
 * (see getname_with_reverse) so `monitor_set_nl_address()` succeeds. */
#define TAWC_UEVENT_TAG "tawcroot-uevent."
/* A generic-netlink stub (genl_stub.h) carries 'g' right after the tag. */
#define TAWC_STUB_UEVENT 1
#define TAWC_STUB_GENL   2

/* Which of our stubs a kernel-returned sockaddr names: 0 none,
 * TAWC_STUB_UEVENT or TAWC_STUB_GENL. `len` is the kernel's addrlen. */
static int stub_kind_of_name(const struct tawc_sockaddr_un *un, long len)
{
	size_t tag = sizeof(TAWC_UEVENT_TAG) - 1;
	if (un->sun_family != AF_UNIX_FAMILY) return 0;
	if (len < (long)(sizeof(uint16_t) + 1 + tag)) return 0;
	if (un->sun_path[0] != '\0') return 0;  /* abstract namespace */
	if (memcmp(un->sun_path + 1, TAWC_UEVENT_TAG, tag) != 0) return 0;
	if (len > (long)(sizeof(uint16_t) + 1 + tag) && un->sun_path[1 + tag] == 'g')
		return TAWC_STUB_GENL;
	return TAWC_STUB_UEVENT;
}

static int is_uevent_stub_name(const struct tawc_sockaddr_un *un, long len)
{
	return stub_kind_of_name(un, len) != 0;
}

/* Ask the kernel whether `fd` is one of our stubs, and which kind
 * (0 when it is none). Only called for an AF_NETLINK address, so the
 * extra syscall never lands on a hot path. */
static int fd_is_uevent_stub(int fd)
{
	struct tawc_sockaddr_un un;
	uint32_t len = sizeof un;
	memset(&un, 0, sizeof un);
	long rv = TAWC_RAW(TAWC_SYS_getsockname, fd, (long)&un, (long)&len,
			   0, 0, 0);
	if (rv < 0) return 0;
	return stub_kind_of_name(&un, (long)len);
}

/* A netlink destination (the kernel) on one of our stubs: send to the
 * stub's connected self instead, where an AF_UNIX socket would refuse
 * the foreign address. Returns the stub kind (0 when not a stub). */
static int to_netlink_stub(int fd, const void *dest, long addrlen)
{
	uint16_t fam;
	return addrlen >= (long)sizeof fam &&
	       tawc_copy_from_guest(&fam, sizeof fam, dest) == 0 &&
	       fam == AF_NETLINK_FAMILY ? fd_is_uevent_stub(fd) : 0;
}

/* Build "\0tawcroot-uevent.<pid>.<seq>" into `un`; returns the addrlen
 * (abstract names are not NUL-terminated — the length delimits them). */
static long uevent_stub_addr(struct tawc_sockaddr_un *un, unsigned long pid,
			     unsigned long seq, int genl)
{
	memset(un, 0, sizeof *un);
	un->sun_family = AF_UNIX_FAMILY;
	size_t pos = 1;  /* sun_path[0] stays NUL: abstract namespace */
	const char *tag = TAWC_UEVENT_TAG;
	for (size_t i = 0; tag[i]; i++) un->sun_path[pos++] = tag[i];
	if (genl) un->sun_path[pos++] = 'g';
	unsigned long parts[2] = { pid, seq };
	for (int p = 0; p < 2; p++) {
		char tmp[21];
		int n = 0;
		unsigned long v = parts[p];
		do { tmp[n++] = (char)('0' + v % 10); v /= 10; } while (v);
		while (n) un->sun_path[pos++] = tmp[--n];
		if (p == 0) un->sun_path[pos++] = '.';
	}
	return (long)(sizeof(uint16_t) + pos);
}

/* Create a stub for a denied uevent socket. `type` is the guest's
 * socket type word: the base type (SOCK_RAW) is replaced with
 * SOCK_DGRAM (AF_UNIX has no raw sockets) while SOCK_CLOEXEC /
 * SOCK_NONBLOCK are preserved — libudev asks for both and relies on
 * the non-blocking read. Returns the fd, or a negative errno for the
 * caller to fall back on. */
static long open_uevent_stub(long type, int loop_back, int genl)
{
	long fd = TAWC_RAW(TAWC_SYS_socket, AF_UNIX_FAMILY,
			   (type & ~(long)SOCK_TYPE_MASK) | SOCK_DGRAM_TYPE,
			   0, 0, 0, 0);
	if (fd < 0) return fd;

	/* A process can hold several monitors; the abstract name must be
	 * unique per socket. The counter is per-process (a fork inherits
	 * it, but the pid in the name keeps children distinct), and any
	 * residual collision retries. */
	static unsigned long uevent_seq;
	long pid = TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0);
	for (int attempt = 0; attempt < 64; attempt++) {
		struct tawc_sockaddr_un un;
		long addrlen = uevent_stub_addr(&un, (unsigned long)pid,
						uevent_seq++, genl);
		long e = TAWC_RAW(TAWC_SYS_bind, fd, (long)&un, addrlen,
				  0, 0, 0);
		/* A listener that also writes (netd's NFLOG config) needs
		 * write() to succeed: connected to itself, its messages come
		 * back as ones it has no handler for. */
		if (e == 0 && loop_back)
			e = TAWC_RAW(TAWC_SYS_connect, fd, (long)&un, addrlen, 0, 0, 0);
		if (e == 0) return fd;
		if (e != TAWC_EADDRINUSE) break;
	}
	tawc_close((int)fd);
	return TAWC_EACCES;
}

/* Look up the host path stored for `base_fd`. Matches against rootfs
 * first, then the bind table. Returns NULL if nothing matches; in that
 * case the caller falls back to /proc/self/fd/. */
static const char *host_path_for_base_fd(int base_fd, char *buffer, size_t cap)
{
	if (base_fd == tawcroot_rootfs_fd && tawcroot_rootfs_host_path_len > 0)
		return tawcroot_rootfs_host_path;
	for (size_t i = 0; i < tawcroot_n_binds; i++) {
		const struct tawcroot_bind *b = &tawcroot_binds[i];
		if (b->src_fd != base_fd) continue;
		if (!b->leaf[0]) return b->src;
		size_t n = b->src_len - tawc_strlen(b->leaf);
		if (n > 1) --n;
		if (n >= cap) return 0;
		memcpy(buffer, b->src, n);
		buffer[n] = 0;
		return buffer;
	}
	return 0;
}

/* Render `<host_prefix>/<suffix>` into `dst`. Used when we know the
 * host-absolute path of the base directory; the kernel's namei resolves
 * a regular path uniformly, sidestepping the AF_UNIX-specific quirk
 * where `/proc/self/fd/N/...` namei works for stat/open but returns
 * ENOENT for bind/connect on some Android kernel + app-sandbox combos
 * (see tawcroot-gpg-agent-hangs-from-app-context fix). Returns byte
 * count excluding NUL, or -ENAMETOOLONG if it doesn't fit in `cap`. */
static long render_host_path(char *dst, size_t cap,
                             const char *host_prefix, const char *suffix)
{
	size_t i = 0;
	long e = tawc_str_append(dst, cap, &i, host_prefix);
	if (!e && suffix && suffix[0]) {
		e = tawc_str_append(dst, cap, &i, "/");
		if (!e) e = tawc_str_append(dst, cap, &i, suffix);
	}
	return e ? e : (long)i;
}

/* Parent-dir anchors for over-budget bind paths (tier 3).
 *
 * For AF_UNIX pathname sockets the kernel stores the sockaddr bytes
 * passed to bind verbatim and hands them back from getsockname/
 * getpeername/accept. A tier-3 string embeds a parent-dir fd, so
 * reverse translation needs that fd to still be open (readlink of
 * /proc/self/fd/<fd> recovers the parent's host path). bind therefore
 * reserves its parent fd (guest-unclosable, hidden from /proc/self/fd
 * listings) and records it here for the life of the process image.
 * Entries dedup by (dev, ino): a daemon binding several sockets in one
 * directory (gpg-agent) consumes one slot.
 *
 * connect/sendto/sendmsg don't persist anything — their translated
 * string is consumed by the one syscall and never echoed back — so
 * their parent fd is transient (caller closes it via *close_fd).
 *
 * Same lock-free discipline as tawcroot_reserved_fds: write the slot,
 * publish the count with release order; handler-context readers load
 * with acquire. Table-full / reserve failure degrades to the transient
 * fd: the bind itself still works, only the reverse translation of its
 * getsockname string is lost (the guest sees the raw tier-3 spelling).
 * Reserved fds are CLOEXEC and this table dies with the process image,
 * so a stale tier-3 string surviving an execve finds no entry and is
 * passed through untouched instead of being readlinked through an
 * unrelated, reused fd number. */
#define TAWC_MAX_SOCK_PARENTS 16

static struct {
	int      fd;
	uint64_t dev;
	uint64_t ino;
} sock_parents[TAWC_MAX_SOCK_PARENTS];
static size_t n_sock_parents;

static int sock_parent_find(uint64_t dev, uint64_t ino)
{
	size_t n = __atomic_load_n(&n_sock_parents, __ATOMIC_ACQUIRE);
	for (size_t i = 0; i < n; i++) {
		if (sock_parents[i].dev == dev && sock_parents[i].ino == ino)
			return sock_parents[i].fd;
	}
	return -1;
}

static int sock_parent_fd_known(int fd)
{
	size_t n = __atomic_load_n(&n_sock_parents, __ATOMIC_ACQUIRE);
	for (size_t i = 0; i < n; i++) {
		if (sock_parents[i].fd == fd) return 1;
	}
	return 0;
}

void tawcroot_socket_reset(void)
{
	n_sock_parents = 0;
}

/* Tier-3 rendering: `/proc/self/fd/<parent_fd>/<leaf>`. `persist`
 * (bind) reserves the parent fd and records it in sock_parents;
 * otherwise the fd is handed back through *close_fd for the caller to
 * close after the syscall. Suffixes without a '/' would re-render the
 * already-overflowed tier-2 string, so they stay -ENAMETOOLONG. */
static long render_parent_fd_path(char *dst, size_t cap, int base_fd,
				  const char *suffix, int persist,
				  int *close_fd)
{
	long last = -1;
	for (long i = 0; suffix[i]; i++) {
		if (suffix[i] == '/') last = i;
	}
	if (last < 0) return TAWC_ENAMETOOLONG;

	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *parent = scratch->buf[0];
	if (last >= TAWCROOT_PATH_SCRATCH_SIZE) return TAWC_ENAMETOOLONG;
	for (long i = 0; i < last; i++) parent[i] = suffix[i];
	parent[last] = '\0';
	const char *leaf = suffix + last + 1;

	long pfd = tawc_openat(base_fd, parent,
			       O_PATH | O_CLOEXEC | O_DIRECTORY, 0);
	if (pfd < 0) return pfd;

	if (persist) {
		struct stat st;
		if (TAWC_RAW(TAWC_SYS_fstat, pfd, (long)&st, 0, 0, 0, 0) == 0) {
			int known = sock_parent_find(st.st_dev, st.st_ino);
			if (known >= 0) {
				tawc_close((int)pfd);
				return tawc_proc_fd_path(dst, cap, known, leaf);
			}
			size_t n = n_sock_parents;
			if (n < TAWC_MAX_SOCK_PARENTS) {
				long r = tawcroot_fd_reserve((int)pfd);
				if (r >= 0) {
					sock_parents[n].fd  = (int)r;
					sock_parents[n].dev = st.st_dev;
					sock_parents[n].ino = st.st_ino;
					__atomic_store_n(&n_sock_parents, n + 1,
							 __ATOMIC_RELEASE);
					return tawc_proc_fd_path(dst, cap,
								 (int)r, leaf);
				}
			}
		}
		/* fstat failed / table full / reserve failed: fall through
		 * to the transient fd — bind still works, reverse
		 * translation of this socket's name is lost. */
	}
	long m = tawc_proc_fd_path(dst, cap, (int)pfd, leaf);
	if (m < 0) {
		tawc_close((int)pfd);
		return m;
	}
	*close_fd = (int)pfd;
	return m;
}

/* Abstract sockets of an init session get their own namespace: the
 * host's abstract names are shared with every app (an Android guest's
 * apps would otherwise reach the host adbd's @jdwp-control and spin on
 * its refusals), and two guests would see each other's. A session's
 * names carry "tawc<init pid>." in front, the guest never sees it. */
static int g_abs_ns_checked;
static int g_abs_ns_disabled;

static int abstract_ns_disabled_by_store(void)
{
	if (g_abs_ns_checked) return g_abs_ns_disabled;
	if (tawcroot_store_host_path_len == 0) return 0;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	if (!scratch) return 0;
	char *p = scratch->buf[0];
	size_t pos = 0;
	if (tawc_str_append(p, TAWCROOT_PATH_SCRATCH_SIZE, &pos,
			    tawcroot_store_host_path) < 0 ||
	    tawc_str_append(p, TAWCROOT_PATH_SCRATCH_SIZE, &pos,
			    "/abstract_ns") < 0)
		return 0;
	g_abs_ns_checked = 1;
	long fd = TAWC_RAW(TAWC_SYS_openat, AT_FDCWD, (long)p,
			   O_RDONLY | O_CLOEXEC, 0, 0, 0);
	if (fd < 0) return 0;
	char buf[8];
	long n = TAWC_RAW(TAWC_SYS_read, fd, (long)buf, (long)sizeof(buf), 0, 0, 0);
	TAWC_RAW(TAWC_SYS_close, fd, 0, 0, 0, 0, 0);
	if (n > 0 && buf[0] == '0') g_abs_ns_disabled = 1;
	return g_abs_ns_disabled;
}

static size_t abstract_prefix(char *out, size_t cap)
{
	size_t pos = 0;
	if (!tawcroot_namespace.init_pid) return 0;
	if (abstract_ns_disabled_by_store()) return 0;
	if (tawc_str_append(out, cap, &pos, "tawc") < 0 ||
	    tawc_str_append_dec(out, cap, &pos, tawcroot_namespace.init_pid) < 0 ||
	    tawc_str_append(out, cap, &pos, ".") < 0)
		return 0;
	return pos;
}

/* Host-side rehost services that a guest process deliberately reaches:
 * the binder broker (prefix minted by tools/boot/run-boot.sh) and every
 * name of the app itself, matched by its start (picture, keys, sound,
 * input method, DNS, slot manager, slots, the Terminal's launcher; the
 * test holds the list). Every other abstract name remains in the init
 * session's private namespace, and even these names are never exposed to
 * guest bind() (see translate_unix_sockaddr).
 */
static int abstract_rehost_bridge(const struct tawc_sockaddr_un *in,
				  long path_bytes)
{
	static const char binder_prefix[] = "rhbf-";
	static const char rehost_prefix[] = "dev.iml1s.googlebook.rehost";
	const char *name;
	size_t name_len;

	if (path_bytes <= 1 || in->sun_path[0] != '\0') return 0;
	name = in->sun_path + 1;
	name_len = (size_t)path_bytes - 1;
	if (name_len >= sizeof binder_prefix - 1 &&
	    memcmp(name, binder_prefix, sizeof binder_prefix - 1) == 0)
		return 1;
	return name_len >= sizeof rehost_prefix - 1 &&
	       memcmp(name, rehost_prefix, sizeof rehost_prefix - 1) == 0;
}

/* Guest abstract name (path_bytes of sun_path, sun_path[0] == 0) into
 * the session's namespace. 0 when not in an init session. */
static long prefix_abstract(const struct tawc_sockaddr_un *in, long path_bytes,
			    struct tawc_sockaddr_un *out, long *out_len)
{
	char pfx[32];
	size_t pl = abstract_prefix(pfx, sizeof pfx);
	if (!pl) return 0;
	if (path_bytes - 1 + (long)pl + 1 > (long)sizeof out->sun_path)
		return TAWC_ENAMETOOLONG;
	out->sun_family = AF_UNIX_FAMILY;
	out->sun_path[0] = '\0';
	memcpy(out->sun_path + 1, pfx, pl);
	memcpy(out->sun_path + 1 + pl, in->sun_path + 1, (size_t)path_bytes - 1);
	*out_len = (long)sizeof(uint16_t) + 1 + (long)pl + path_bytes - 1;
	return 1;
}

/* The reverse, in place, for addresses the kernel hands back */
static void unprefix_abstract(struct tawc_sockaddr_un *addr, long *lenp)
{
	char pfx[32];
	size_t pl = abstract_prefix(pfx, sizeof pfx);
	long path_bytes = *lenp - (long)sizeof(uint16_t);
	if (!pl || path_bytes < 1 + (long)pl || addr->sun_path[0] != '\0' ||
	    memcmp(addr->sun_path + 1, pfx, pl) != 0)
		return;
	memmove(addr->sun_path + 1, addr->sun_path + 1 + pl, (size_t)path_bytes - 1 - pl);
	*lenp -= (long)pl;
}

/* Build a translated sockaddr_un from a guest one. Reads `addrlen`
 * bytes of guest sockaddr at `guest_addr`, and if it's a pathname
 * AF_UNIX address, rewrites the path inside the rootfs view into
 * `un_out`, setting `*out_len` to the new addrlen. Returns:
 *   1  — translated (use un_out / *out_len)
 *   0  — pass through unchanged (non-UNIX, abstract, nameless)
 *  <0  — -errno
 * Shared by bind/connect and sendto/sendmsg. `persist` marks a bind
 * (tier-3 parent fds are kept for reverse translation); *close_fd is
 * set to a transient fd the caller must close after issuing the
 * syscall, or -1. */
static long translate_unix_sockaddr(const void *guest_addr, long addrlen,
				    struct tawc_sockaddr_un *un_out,
				    long *out_len, int persist, int *close_fd)
{
	*close_fd = -1;
	if (!guest_addr || addrlen < (long)sizeof(uint16_t)) return 0;
	if (addrlen > (long)sizeof(struct tawc_sockaddr_un))
		addrlen = sizeof(struct tawc_sockaddr_un);

	struct tawc_sockaddr_un un_in;
	long e = tawc_copy_from_guest(&un_in, (size_t)addrlen, guest_addr);
	if (e < 0) return TAWC_EFAULT;

	if (un_in.sun_family != AF_UNIX_FAMILY) return 0;

	long path_bytes = addrlen - (long)sizeof(uint16_t);
	if (path_bytes <= 0) return 0;            /* nameless / autobind */
	if (un_in.sun_path[0] == '\0') {          /* abstract socket */
		/* Shared binder and graphics brokers listen outside tawcroot.
		 * Outbound connect/send calls must see their host names, while
		 * bind() stays isolated so the guest cannot claim a host bridge. */
		if (!persist && abstract_rehost_bridge(&un_in, path_bytes))
			return 0;
		return prefix_abstract(&un_in, path_bytes, un_out, out_len);
	}

	if (path_bytes > (long)sizeof un_in.sun_path)
		path_bytes = sizeof un_in.sun_path;
	char guest_path[109];
	long pl = 0;
	while (pl < path_bytes && un_in.sun_path[pl] != '\0') {
		guest_path[pl] = un_in.sun_path[pl];
		pl++;
	}
	guest_path[pl] = '\0';

	/* Host netd DNS & socket-marking proxies: untrusted_app can connect()
	 * directly to these host sockets even though stat/ls on /dev/socket is denied. */
	if (!persist &&
	    ((pl == 21 && memcmp(guest_path, "/dev/socket/dnsproxyd", 21) == 0) ||
	     (pl == 19 && memcmp(guest_path, "/dev/socket/fwmarkd", 19) == 0)))
		return 0;

	/* Mode/intent split per caller: bind() creates the socket file —
	 * PARENT_CREATE (forced write intent) is correct, and an RO bind
	 * dst refuses with EROFS like the kernel. connect/sendto/sendmsg
	 * only *reach* an existing socket: FOLLOW + READ, so connecting to
	 * a socket inside an RO bind stays legal. FOLLOW is independently
	 * more kernel-faithful for connect — the kernel follows a leaf
	 * symlink when connecting, PARENT_CREATE does not. */
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *suffix = scratch->buf[0];
	tawcroot_path_result r = tawcroot_path_translate(
		guest_path, suffix, TAWCROOT_PATH_SCRATCH_SIZE,
		persist ? TAWCROOT_PATH_PARENT_CREATE : TAWCROOT_PATH_FOLLOW,
		persist ? TAWCROOT_PATH_INTENT_WRITE
			: TAWCROOT_PATH_INTENT_READ);
	if (r.err) return r.err;

	un_out->sun_family = AF_UNIX_FAMILY;
	const char *host_prefix = host_path_for_base_fd(r.base_fd, scratch->buf[1],
	                                               TAWCROOT_PATH_SCRATCH_SIZE);
	long n;
	if (host_prefix) {
		n = render_host_path(un_out->sun_path, sizeof un_out->sun_path,
				     host_prefix, suffix);
		if (n == TAWC_ENAMETOOLONG)
			n = tawc_proc_fd_path(un_out->sun_path,
					      sizeof un_out->sun_path,
					      r.base_fd, suffix);
	} else {
		n = tawc_proc_fd_path(un_out->sun_path, sizeof un_out->sun_path,
				      r.base_fd, suffix);
	}
	if (n == TAWC_ENAMETOOLONG)
		n = render_parent_fd_path(un_out->sun_path,
					  sizeof un_out->sun_path,
					  r.base_fd, suffix, persist, close_fd);
	if (n < 0) return n;
	*out_len = (long)sizeof(uint16_t) + n + 1;
	return 1;
}

/* Common bind/connect translator. `nr` is the syscall to issue
 * (TAWC_SYS_bind or TAWC_SYS_connect); the ABI is identical. */
static long do_translate_unix_addr(int nr, const tawcroot_syscall_args *args)
{
	struct tawc_sockaddr_un un_out;
	long new_addrlen;
	int close_fd;
	long t = translate_unix_sockaddr(
		(const void *)(uintptr_t)args->b, (long)args->c,
		&un_out, &new_addrlen, nr == TAWC_SYS_bind, &close_fd);
	if (t < 0) return t;
	if (t == 0)
		return TAWC_RAW(nr, args->a, args->b, args->c, 0, 0, 0);
	long rv = TAWC_RAW(nr, args->a, (long)&un_out, new_addrlen, 0, 0, 0);
	if (!rv && nr == TAWC_SYS_bind && un_out.sun_path[0] && tawcroot_owners_on())
		tawcroot_owners_created_at(AT_FDCWD, un_out.sun_path);
	if (close_fd >= 0) tawc_close(close_fd);
	return rv;
}

/* Expand a tier-2/3 `/proc/self/fd/<n>/<rest>` spelling into the full
 * host path in `out`. Only fds we planted are followed: the rootfs/bind
 * base fds (host prefix known statelessly) and recorded sock_parents
 * (readlink of the still-open reserved fd). Anything else — including
 * a stale tier-3 string whose fd died with an execve — returns <0 and
 * the caller leaves the address untouched. Returns the expanded
 * length. */
static long expand_proc_fd_sun_path(const char *host, long hl,
				    char *out, size_t out_cap)
{
	static const char pfx[] = "/proc/self/fd/";
	const long pfx_len = (long)sizeof pfx - 1;
	if (hl <= pfx_len) return TAWC_ENOENT;
	for (long i = 0; i < pfx_len; i++) {
		if (host[i] != pfx[i]) return TAWC_ENOENT;
	}

	long i = pfx_len;
	long fd = 0;
	int digits = 0;
	while (i < hl && host[i] >= '0' && host[i] <= '9') {
		fd = fd * 10 + (host[i] - '0');
		if (fd > 0x7fffffff) return TAWC_ENOENT;
		i++;
		digits++;
	}
	if (!digits || i >= hl || host[i] != '/') return TAWC_ENOENT;
	const char *rest = host + i + 1;

	size_t pos = 0;
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	const char *known = host_path_for_base_fd((int)fd, scratch->buf[0],
	                                         TAWCROOT_PATH_SCRATCH_SIZE);
	long e;
	if (known) {
		e = tawc_str_append(out, out_cap, &pos, known);
	} else if (sock_parent_fd_known((int)fd)) {
		e = tawcroot_proc_fd_to_host_path((int)fd, out, out_cap);
		if (e < 0) return e;
		pos = (size_t)e;
		e = 0;
	} else {
		return TAWC_ENOENT;
	}
	if (!e) e = tawc_str_append(out, out_cap, &pos, "/");
	if (!e) e = tawc_str_append(out, out_cap, &pos, rest);
	return e ? e : (long)pos;
}

/* Reverse-translate a HOST sockaddr_un the kernel wrote into an out
 * param back into the guest view, in place. `kern_addr` holds the
 * kernel's sockaddr and `*kern_lenp` its addrlen; on a successful
 * rewrite the guest-view sockaddr replaces it and *kern_lenp updates.
 * A non-pathname / outside-view address is left untouched. The kernel
 * truncates sun_path to fit the guest buffer; we match by truncating
 * the guest path to 108 bytes. */
static void reverse_translate_unix_sockaddr(struct tawc_sockaddr_un *kern_addr,
					    long *kern_lenp)
{
	long klen = *kern_lenp;
	if (klen < (long)sizeof(uint16_t)) return;
	if (kern_addr->sun_family != AF_UNIX_FAMILY) return;
	long path_bytes = klen - (long)sizeof(uint16_t);
	if (path_bytes <= 0) return;
	if (kern_addr->sun_path[0] == '\0') {  /* abstract */
		unprefix_abstract(kern_addr, kern_lenp);
		return;
	}

	if (path_bytes > (long)sizeof kern_addr->sun_path)
		path_bytes = sizeof kern_addr->sun_path;
	char host[109];
	long hl = 0;
	while (hl < path_bytes && kern_addr->sun_path[hl] != '\0') {
		host[hl] = kern_addr->sun_path[hl];
		hl++;
	}
	host[hl] = '\0';

	/* A tier-2/3 /proc/self/fd spelling (bound over-budget) expands
	 * to its full host path first; the prefix walk below then maps
	 * it into the guest view like any other host path. */
	TAWCROOT_PATH_SCRATCH_AUTO(scratch);
	char *full = scratch->buf[0];
	const char *hp = host;
	long fl = expand_proc_fd_sun_path(host, hl, full,
					  TAWCROOT_PATH_SCRATCH_SIZE);
	if (fl > 0) {
		hp = full;
		hl = fl;
	}

	char guest[109];
	long gn = tawcroot_host_path_to_guest_abs(hp, (size_t)hl,
						  guest, sizeof guest);
	if (gn < 0) return;  /* outside the view — leave host path as-is */

	if (gn > (long)sizeof kern_addr->sun_path)
		gn = sizeof kern_addr->sun_path;  /* kernel-style truncation */
	for (long i = 0; i < gn; i++) kern_addr->sun_path[i] = guest[i];
	if (gn < (long)sizeof kern_addr->sun_path)
		kern_addr->sun_path[gn] = '\0';
	*kern_lenp = (long)sizeof(uint16_t) + gn +
		(gn < (long)sizeof kern_addr->sun_path ? 1 : 0);
}

/* A uevent stub is an AF_UNIX socket, so libudev's `bind()` of a
 * sockaddr_nl would fail EINVAL and take the monitor down with it.
 * Answer 0 instead. The AF_NETLINK family in the guest's address is
 * what gates this, and a real netlink fd still gets the kernel's own
 * answer (an unfaked NETLINK_ROUTE bind keeps failing EACCES, so
 * getifaddrs consumers still fail fast rather than waiting on a reply
 * that can't come). */
static long handle_bind(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	long vs = tawcroot_vsock_bind(args);
	if (vs != TAWC_ENOSYS) return vs;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	const void *addr = (const void *)(uintptr_t)args->b;
	if (addr && (long)args->c >= (long)sizeof(uint16_t)) {
		uint16_t fam;
		if (tawc_copy_from_guest(&fam, sizeof fam, addr) == 0 &&
		    fam == AF_NETLINK_FAMILY) {
			if (fd_is_uevent_stub((int)args->a)) return 0;
			long r = TAWC_RAW(TAWC_SYS_bind, args->a, args->b, args->c, 0, 0, 0);
			/* An app may not join most netlink groups (uevents, route
			 * changes, NFLOG), which an init session's daemons treat
			 * as fatal (Android's netd). Their listening sockets then
			 * just hear nothing. */
			if ((r == TAWC_EACCES || r == TAWC_EPERM) &&
			    (tawcroot_namespace.session & TAWC_NS_INIT_SESSION) &&
			    !tawcroot_distro_init_session())
				return 0;
			return r;
		}
	}
	long pr = tawcroot_ports_call(args);
	if (pr != TAWC_ENOSYS) return pr;
	return do_translate_unix_addr(TAWC_SYS_bind, args);
}

/* The guest's ConnectivityService numbers its networks from 100; the host netd knows none of them, so a
 * netId-bound DNS lookup sent straight to the host dnsproxyd fails (getaddrinfo: EAI_FAIL). The rehost app
 * runs a relay (tools/tab/probe-r12/rhdns_r12.cpp) that rewrites a guest netId to NETID_UNSET; a connect() to
 * /dev/socket/dnsproxyd goes there first, and to the host socket when no relay listens. */
#define TAWC_DNS_RELAY "dev.iml1s.googlebook.rehostboot.dns"
static long dns_relay_connect(const tawcroot_syscall_args *args)
{
	static const char path[] = "/dev/socket/dnsproxyd";
	const long want = (long)sizeof(uint16_t) + (long)sizeof path - 1;
	if (!args->b || (long)args->c < want) return TAWC_ENOSYS;
	struct tawc_sockaddr_un un;
	long n = (long)args->c < (long)sizeof un ? (long)args->c : (long)sizeof un;
	memset(&un, 0, sizeof un);
	if (tawc_copy_from_guest(&un, (size_t)n, (const void *)(uintptr_t)args->b) < 0) return TAWC_ENOSYS;
	if (un.sun_family != AF_UNIX_FAMILY || memcmp(un.sun_path, path, sizeof path - 1) != 0) return TAWC_ENOSYS;
	if (n > want && un.sun_path[sizeof path - 1] != '\0') return TAWC_ENOSYS;
	struct tawc_sockaddr_un relay;
	memset(&relay, 0, sizeof relay);
	relay.sun_family = AF_UNIX_FAMILY;
	memcpy(relay.sun_path + 1, TAWC_DNS_RELAY, sizeof TAWC_DNS_RELAY - 1);
	long r = TAWC_RAW(TAWC_SYS_connect, args->a, (long)&relay,
			  (long)(sizeof(uint16_t) + 1 + sizeof TAWC_DNS_RELAY - 1), 0, 0, 0);
	if (r == TAWC_ECONNREFUSED || r == TAWC_ENOENT) return TAWC_ENOSYS;  /* no relay: host socket */
	return r;
}

static long handle_connect(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	long vs = tawcroot_vsock_connect(args);
	if (vs != TAWC_ENOSYS) return vs;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	long dr = dns_relay_connect(args);
	if (dr != TAWC_ENOSYS) return dr;
	long result = tawcroot_ports_call(args);
	if (result == TAWC_ENOSYS)
		result = do_translate_unix_addr(TAWC_SYS_connect, args);
	if (!result || result == -115) tawcroot_tcp_record((int)args->a);
	return result;
}

static long handle_listen(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	long result = TAWC_RAW(__NR_listen, args->a, args->b, 0, 0, 0, 0);
	if (!result) tawcroot_tcp_record((int)args->a);
	return result;
}

struct tawc_iovec {
	uint64_t base;
	uint64_t len;
};

/* A request written to a generic-netlink stub (genl_stub.h): queue one
 * NLMSG_ERROR -ENOENT per message on the stub itself and report the
 * whole write as sent. The iovecs are either host-side (`iov`, n) or the
 * guest's array at `giov` (n entries). Only the first 512 bytes are
 * parsed; requests are a header plus a family name. */
static long genl_stub_answer(long fd, const struct tawc_iovec *iov, size_t n, uint64_t giov)
{
	uint8_t req[512];
	size_t have = 0;
	uint64_t total = 0;
	for (size_t i = 0; i < n && i < 64; i++) {
		struct tawc_iovec v;
		if (iov) {
			v = iov[i];
		} else if (tawc_copy_from_guest(&v, sizeof v,
				(const void *)(uintptr_t)(giov + i * sizeof v)) < 0) {
			return TAWC_EFAULT;
		}
		total += v.len;
		size_t take = v.len < sizeof req - have ? (size_t)v.len : sizeof req - have;
		if (take && tawc_copy_from_guest(req + have, take, (const void *)(uintptr_t)v.base) < 0)
			return TAWC_EFAULT;
		have += take;
	}
	size_t off = 0;
	struct tawc_genl_err_reply r;
	while (tawc_genl_next_reply(req, have, &off, &r))
		(void)TAWC_RAW(TAWC_SYS_sendto, fd, (long)&r, (long)sizeof r, TAWC_MSG_DONTWAIT, 0, 0);
	return (long)total;
}

/* sendto(fd, buf, len, flags, dest_addr, addrlen): a connectionless
 * AF_UNIX client (glibc syslog(3) to /dev/log, sd_notify to
 * NOTIFY_SOCKET, some DNS helpers) carries the destination path in
 * dest_addr. Untranslated it went to the host fs and the message
 * vanished. Translate dest_addr exactly like connect; everything else
 * (buf/len/flags) passes through. NULL dest_addr → ordinary send. */
static long handle_sendto(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const void *dest = (const void *)(uintptr_t)args->e;
	long addrlen = (long)args->f;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	long pr = tawcroot_ports_call(args);
	if (pr != TAWC_ENOSYS) return pr;
	int stub = 0;
	if (!dest || addrlen <= 0 || (stub = to_netlink_stub((int)args->a, dest, addrlen))) {
		if (stub == TAWC_STUB_GENL) {
			struct tawc_iovec one = { (uint64_t)args->b, (uint64_t)args->c };
			return genl_stub_answer(args->a, &one, 1, 0);
		}
		return TAWC_RAW(TAWC_SYS_sendto, args->a, args->b, args->c,
				args->d, 0, 0);
	}
	struct tawc_sockaddr_un un_out;
	long new_addrlen;
	int close_fd;
	long t = translate_unix_sockaddr(dest, addrlen, &un_out, &new_addrlen,
					 0, &close_fd);
	if (t < 0) return t;
	if (t == 0) {
		return TAWC_RAW(TAWC_SYS_sendto, args->a, args->b, args->c,
				args->d, args->e, args->f);
	}
	long rv = TAWC_RAW(TAWC_SYS_sendto, args->a, args->b, args->c,
			   args->d, (long)&un_out, new_addrlen);
	if (close_fd >= 0) tawc_close(close_fd);
	return rv;
}

/* Local mirror of struct msghdr (64-bit ABI; matches the kernel's
 * user_msghdr layout). We only touch msg_name / msg_namelen; the iov /
 * control fields are forwarded as the guest gave them. */
struct tawc_msghdr {
	uint64_t msg_name;        /* void*  */
	uint32_t msg_namelen;     /* socklen_t */
	uint32_t _pad;
	uint64_t msg_iov;         /* struct iovec* */
	uint64_t msg_iovlen;
	uint64_t msg_control;
	uint64_t msg_controllen;
	int32_t  msg_flags;
	uint32_t _pad2;
};

#define SCM_CREDENTIALS_TYPE 2
#define CRED_CONTROL_MAX 256

/* SCM_CREDENTIALS must name the sender's kernel uid and gid, or the
 * kernel refuses the send with EPERM (no CAP_SETUID here), but a guest
 * fills in its virtual identity: libpulse's AUTH packet carries uid 0
 * or audioserver's, and the connection dies before its first byte.
 * Copies the control data into `buf` with the real uid/gid put in and
 * repoints *mh at it; 0 when there is nothing to fix. The receiving
 * side is left alone (see SO_PEERCRED below). */
static int real_credentials(struct tawc_msghdr *mh, uint8_t *buf)
{
	const uint64_t n = mh->msg_controllen;
	if (!mh->msg_control || n < 16 + 12 || n > CRED_CONTROL_MAX) return 0;
	if (tawc_copy_from_guest(buf, (size_t)n, (const void *)(uintptr_t)mh->msg_control) < 0)
		return 0;
	int found = 0;
	for (uint64_t off = 0; off + 16 <= n;) {
		uint64_t len;
		int32_t level, type;
		memcpy(&len, buf + off, 8);
		memcpy(&level, buf + off + 8, 4);
		memcpy(&type, buf + off + 12, 4);
		if (len < 16 || len > n - off) break;
		if (level == SOL_SOCKET_LEVEL && type == SCM_CREDENTIALS_TYPE && len >= 16 + 12) {
			/* struct ucred: pid, uid, gid, all checked by the kernel */
			int32_t pid = (int32_t)TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0);
			uint32_t uid = (uint32_t)TAWC_RAW(TAWC_SYS_getuid, 0, 0, 0, 0, 0, 0);
			uint32_t gid = (uint32_t)TAWC_RAW(TAWC_SYS_getgid, 0, 0, 0, 0, 0, 0);
			memcpy(buf + off + 16, &pid, 4);
			memcpy(buf + off + 16 + 4, &uid, 4);
			memcpy(buf + off + 16 + 8, &gid, 4);
			found = 1;
		}
		off += (len + 7) & ~(uint64_t)7;
	}
	if (found) mh->msg_control = (uint64_t)(uintptr_t)buf;
	return found;
}


/* FwmarkClient::send writes a 2-entry iovec (the 16-byte FwmarkCommand,
 * then the optional FwmarkConnectInfo) to a socket connected to the
 * passed-through host /dev/socket/fwmarkd. A SELECT_NETWORK naming a
 * guest netId is sent as NETID_UNSET instead (fwmark_guest.h explains
 * why). The command is copied into `cmd`, `iov` gets the repointed
 * iovec, and *mh is repointed at it; the guest's buffers stay untouched.
 * With the fwmark_v2 switch every command also becomes the host's 44-byte
 * form (`cmd` has room for it), and *guest_len is what the guest sent.
 * Returns 1 when it rewrote. Cheap shape checks first: only a candidate
 * command costs the getpeername() that proves the peer is fwmarkd. */
static int fwmark_guest_select(long fd, struct tawc_msghdr *mh,
			       struct tawc_iovec iov[2], uint8_t cmd[TAWC_FWMARK_V2_SIZE],
			       long *guest_len)
{
	static const char fwmarkd[] = "/dev/socket/fwmarkd";
	if (mh->msg_iovlen != 2 || !mh->msg_iov) return 0;
	if (tawc_copy_from_guest(iov, 2 * sizeof iov[0], (const void *)(uintptr_t)mh->msg_iov) < 0)
		return 0;
	if (iov[0].len != TAWC_FWMARK_CMD_SIZE || !iov[0].base) return 0;
	if (tawc_copy_from_guest(cmd, TAWC_FWMARK_CMD_SIZE, (const void *)(uintptr_t)iov[0].base) < 0)
		return 0;
	const int v2 = (tawcroot_tune & TAWC_TUNE_FWMARK_V2) != 0;
	const int unset = tawc_fwmark_unset_guest_netid(cmd);
	if (v2) {
		uint8_t info[TAWC_FWMARK_INFO_SIZE], old[TAWC_FWMARK_CMD_SIZE];
		const int has_info = iov[1].base && iov[1].len == sizeof info;
		if (!has_info && iov[1].len) return 0;
		if (has_info && tawc_copy_from_guest(info, sizeof info, (const void *)(uintptr_t)iov[1].base) < 0)
			return 0;
		memcpy(old, cmd, sizeof old);
		if (!tawc_fwmark_to_v2(old, has_info ? info : 0, cmd)) return 0;
	} else if (!unset) {
		return 0;
	}
	struct tawc_sockaddr_un peer = {0};
	uint32_t plen = sizeof peer;
	if (TAWC_RAW(TAWC_SYS_getpeername, fd, (long)&peer, (long)&plen, 0, 0, 0) < 0) return 0;
	if (peer.sun_family != AF_UNIX_FAMILY || plen < sizeof(uint16_t) + sizeof fwmarkd - 1 ||
	    memcmp(peer.sun_path, fwmarkd, sizeof fwmarkd) != 0)
		return 0;
	*guest_len = (long)(iov[0].len + iov[1].len);
	iov[0].base = (uint64_t)(uintptr_t)cmd;
	if (v2) {
		iov[0].len = TAWC_FWMARK_V2_SIZE;
		iov[1].base = 0;
		iov[1].len = 0;
	}
	mh->msg_iov = (uint64_t)(uintptr_t)iov;
	return 1;
}

/* One SELECT_NETWORK for NETID_UNSET (what an unbound socket is anyway) on a
 * throwaway socket, `len` bytes long; netd's answer, or a -errno. Connect,
 * send and receive each give up after 1 s (-EAGAIN): the guest's start waits
 * for this, and a netd that accepts and stays silent must not stop it. */
static long fwmark_ask(const char *path, uint32_t len)
{
	struct tawc_sockaddr_un un = { .sun_family = AF_UNIX_FAMILY };
	size_t n = 0;
	while (path[n]) n++;
	if (n >= sizeof un.sun_path) return TAWC_ENAMETOOLONG;
	memcpy(un.sun_path, path, n + 1);
	long s = TAWC_RAW(TAWC_SYS_socket, AF_UNIX_FAMILY, 1 | O_CLOEXEC, 0, 0, 0, 0);
	if (s < 0) return s;
	const struct { long sec, usec; } tv = { 1, 0 };
	long e = TAWC_RAW(TAWC_SYS_setsockopt, s, 1 /* SOL_SOCKET */, 20 /* SO_RCVTIMEO */,
			  (long)&tv, sizeof tv, 0);
	if (e >= 0)
		e = TAWC_RAW(TAWC_SYS_setsockopt, s, 1 /* SOL_SOCKET */, 21 /* SO_SNDTIMEO */,
			     (long)&tv, sizeof tv, 0);
	long inet = e < 0 ? e : TAWC_RAW(TAWC_SYS_socket, 2 /* AF_INET */, 2 | O_CLOEXEC, 0, 0, 0, 0);
	long r = inet < 0 ? inet : TAWC_RAW(TAWC_SYS_connect, s, (long)&un,
					    (long)(sizeof(uint16_t) + n + 1), 0, 0, 0);
	if (r >= 0) {
		uint8_t cmd[TAWC_FWMARK_V2_SIZE] = { TAWC_FWMARK_SELECT_NETWORK };
		uint64_t control[3] = { 16 + sizeof(int32_t), 1 | (1ull << 32) /* SOL_SOCKET, SCM_RIGHTS */, 0 };
		const int32_t fd = (int32_t)inet;
		memcpy(&control[2], &fd, sizeof fd);
		struct tawc_iovec iov = { (uint64_t)(uintptr_t)cmd, len };
		struct tawc_msghdr mh = { .msg_iov = (uint64_t)(uintptr_t)&iov, .msg_iovlen = 1,
					  .msg_control = (uint64_t)(uintptr_t)control,
					  .msg_controllen = sizeof control };
		int32_t answer = 0;
		/* A netd that hangs up before the question is an answer, not a SIGPIPE. */
		r = TAWC_RAW(TAWC_SYS_sendmsg, s, (long)&mh, 0x4000 /* MSG_NOSIGNAL */, 0, 0, 0);
		if (r >= 0) r = TAWC_RAW(TAWC_SYS_recvfrom, s, (long)&answer, sizeof answer, 0, 0, 0);
		if (r >= 0) r = r == (long)sizeof answer ? answer : TAWC_EIO;
	}
	if (inet >= 0) tawc_close((int)inet);
	tawc_close((int)s);
	return r;
}

/* Which fwmarkd protocol the host netd speaks (fwmark_guest.h): 1 = 16-byte
 * commands, 2 = only the 44-byte ones, 0 = no usable answer. A netd that
 * let the first question time out is not asked the second one. */
int tawcroot_probe_fwmark(const char *path)
{
	const long v1 = fwmark_ask(path, TAWC_FWMARK_CMD_SIZE);
	if (v1 == 0) return 1;
	if (v1 == TAWC_EAGAIN) return 0;
	return fwmark_ask(path, TAWC_FWMARK_V2_SIZE) == 0 ? 2 : 0;
}

/* sendmsg(fd, msghdr*, flags): the destination sockaddr lives in
 * msg_name. Copy the msghdr, translate msg_name into a stack-local
 * sockaddr, repoint, and re-issue. Same connectionless-client failure
 * mode as sendto. Credentials get the real uid/gid (real_credentials). */
static long handle_sendmsg(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	const void *gmsg = (const void *)(uintptr_t)args->b;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	if (!gmsg) {
		return TAWC_RAW(TAWC_SYS_sendmsg, args->a, args->b, args->c,
				0, 0, 0);
	}
	long pr = tawcroot_ports_call(args);
	if (pr != TAWC_ENOSYS) return pr;
	struct tawc_msghdr mh;
	long e = tawc_copy_from_guest(&mh, sizeof mh, gmsg);
	if (e < 0) return TAWC_EFAULT;
	uint8_t control[CRED_CONTROL_MAX];
	const int creds = real_credentials(&mh, control);
	if (mh.msg_name == 0 || mh.msg_namelen == 0) {
		struct tawc_iovec fw_iov[2];
		uint8_t fw_cmd[TAWC_FWMARK_V2_SIZE];
		long fw_len = 0;
		const int fw = fwmark_guest_select(args->a, &mh, fw_iov, fw_cmd, &fw_len);
		long sent = TAWC_RAW(TAWC_SYS_sendmsg, args->a, (creds || fw) ? (long)&mh : args->b, args->c,
				     0, 0, 0);
		return fw && sent > 0 ? fw_len : sent;
	}
	int stub = to_netlink_stub((int)args->a, (const void *)(uintptr_t)mh.msg_name,
				   (long)mh.msg_namelen);
	if (stub == TAWC_STUB_GENL)
		return genl_stub_answer(args->a, 0, (size_t)mh.msg_iovlen, mh.msg_iov);
	if (stub) {
		mh.msg_name = 0;
		mh.msg_namelen = 0;
		return TAWC_RAW(TAWC_SYS_sendmsg, args->a, (long)&mh, args->c, 0, 0, 0);
	}
	struct tawc_sockaddr_un un_out;
	long new_addrlen;
	int close_fd;
	long t = translate_unix_sockaddr(
		(const void *)(uintptr_t)mh.msg_name, (long)mh.msg_namelen,
		&un_out, &new_addrlen, 0, &close_fd);
	if (t < 0) return t;
	if (t == 0) {
		return TAWC_RAW(TAWC_SYS_sendmsg, args->a, creds ? (long)&mh : args->b, args->c,
				0, 0, 0);
	}
	/* Repoint a COPY of the msghdr at our translated sockaddr; the
	 * guest's msghdr stays untouched. */
	mh.msg_name = (uint64_t)(uintptr_t)&un_out;
	mh.msg_namelen = (uint32_t)new_addrlen;
	long rv = TAWC_RAW(TAWC_SYS_sendmsg, args->a, (long)&mh, args->c,
			   0, 0, 0);
	if (close_fd >= 0) tawc_close(close_fd);
	return rv;
}

/* Shared tail for getsockname / getpeername / accept4: after the kernel
 * fills (addr, addrlen) with a HOST sockaddr_un, reverse-translate the
 * sun_path back into the guest view so a server re-publishing its bound
 * path advertises a guest-visible path (and we don't leak the host
 * prefix). `nr` is the syscall to issue; for accept4 the return value
 * is the new fd (passed through). guest_addr/guest_lenp are out params;
 * either may be NULL (caller doesn't want the address). */
static long getname_with_reverse(int nr, long a, long guest_addr_l,
				 long guest_lenp_l, long d)
{
	void *guest_addr = (void *)(uintptr_t)guest_addr_l;
	void *guest_lenp = (void *)(uintptr_t)guest_lenp_l;
	if (!guest_addr || !guest_lenp) {
		/* No address requested (or accept4 with NULL addr): forward. */
		return TAWC_RAW(nr, a, guest_addr_l, guest_lenp_l, d, 0, 0);
	}
	uint32_t guest_cap;
	long e = tawc_copy_from_guest(&guest_cap, sizeof guest_cap, guest_lenp);
	if (e < 0) return TAWC_EFAULT;

	/* Sized as sockaddr_storage (128), not sockaddr_un (110): these
	 * three syscalls serve EVERY address family, and the kernel copies
	 * out of its own `struct sockaddr_storage`, so 128 is the ABI's
	 * hard ceiling and this buffer can never truncate. A bare
	 * sockaddr_un would silently shorten any family needing more than
	 * 110 bytes — none today, but the guest's own buffer is the only
	 * thing that should ever clamp the result. */
	union {
		struct tawc_sockaddr_un un;
		unsigned char           raw[128];
	} kbuf;
	_Static_assert(sizeof kbuf >= sizeof(struct tawc_sockaddr_un),
		       "kernel sockaddr buffer must hold a full sockaddr_un");
	uint32_t klen = sizeof kbuf;
	long rv = TAWC_RAW(nr, a, (long)&kbuf, (long)&klen, d, 0, 0);
	if (rv < 0) return rv;

	long kern_len = (long)klen;
	/* A uevent stub must look like the netlink socket the guest asked
	 * for, not like the AF_UNIX socket we handed it: libudev's
	 * monitor_set_nl_address() reads nl_pid out of getsockname and
	 * fails the whole monitor if the call errors. Report the address
	 * an autobound netlink socket would have (port id = pid, no
	 * multicast groups). */
	if (nr == TAWC_SYS_getsockname &&
	    is_uevent_stub_name(&kbuf.un, kern_len)) {
		struct tawc_sockaddr_nl nl;
		memset(&nl, 0, sizeof nl);
		nl.nl_family = AF_NETLINK_FAMILY;
		nl.nl_pid = (uint32_t)TAWC_RAW(TAWC_SYS_getpid, 0, 0, 0, 0, 0, 0);
		memcpy(&kbuf, &nl, sizeof nl);
		kern_len = (long)sizeof nl;
	} else if (!tawcroot_vsock_rewrite_name(&kbuf, &kern_len)) {
		reverse_translate_unix_sockaddr(&kbuf.un, &kern_len);
	}
	(void)tawcroot_ports_rewrite(&kbuf, kern_len,
		nr == TAWC_SYS_getsockname ? TAWC_PORTS_LOCAL : TAWC_PORTS_PEER);

	/* Copy back up to the guest's buffer cap (kernel truncates); write
	 * the FULL translated length to *addrlen regardless (kernel
	 * semantics — the guest learns the real size even when truncated). */
	uint32_t copy = (uint32_t)kern_len;
	if (copy > guest_cap) copy = guest_cap;
	if (copy > 0) {
		long ce = tawc_copy_to_guest(guest_addr, &kbuf, copy);
		if (ce < 0) return TAWC_EFAULT;
	}
	uint32_t report = (uint32_t)kern_len;
	long le = tawc_copy_to_guest(guest_lenp, &report, sizeof report);
	if (le < 0) return TAWC_EFAULT;
	return rv;
}

static long handle_getsockname(const tawcroot_syscall_args *args,
			       ucontext_t *uc)
{
	(void)uc;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	return getname_with_reverse(TAWC_SYS_getsockname, args->a,
				    args->b, args->c, 0);
}

static long handle_getpeername(const tawcroot_syscall_args *args,
			       ucontext_t *uc)
{
	(void)uc;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	return getname_with_reverse(TAWC_SYS_getpeername, args->a,
				    args->b, args->c, 0);
}

/* What accept4 returned: another app on an emulated vsock port is hung up
 * on, and the server sees a connection that was gone before it got there. */
static long accepted(long fd)
{
	if (fd < 0) return fd;
	if (!tawcroot_vsock_peer_ok((int)fd)) {
		tawc_close((int)fd);
		return TAWC_ECONNABORTED;
	}
	tawcroot_tcp_record((int)fd);
	return fd;
}

/* `accept` is RET_TRAP'd by Android's untrusted_app seccomp filter (the
 * app sandbox allows `accept4` but not the legacy `accept`). Glibc inside
 * a tawcroot-hosted chroot still calls the legacy `accept` for code that
 * predates SOCK_CLOEXEC, so without this handler gpg-agent et al see
 * accept return -ENOSYS and busy-loop on the accept-fail-then-retry path.
 *
 * Convert accept(fd, addr, addrlen) -> accept4(fd, addr, addrlen, 0):
 * the fourth flags arg defaults to 0 which has identical semantics to
 * accept. The accept4 syscall is allowed by Android's filter, so issuing
 * it from our stub IP gets through.
 *
 * The peer address out-param is reverse-translated like getpeername:
 * an AF_UNIX peer that bound a filesystem path would otherwise hand the
 * accepting server the HOST sun_path. */
static long handle_accept(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	long result = tawcroot_wait_fd((int)args->a, 1 /*POLLIN*/, uc);
	if (result) return result;
	return accepted(getname_with_reverse(TAWC_SYS_accept4, args->a,
				    args->b, args->c, 0));
}

/* accept4 carries flags in arg d; route through the same reverse-
 * translating path. Trapping it (not just legacy accept) is what makes
 * the peer-address reverse translation actually fire for modern
 * SOCK_CLOEXEC callers. */
static long handle_accept4(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	long result = tawcroot_wait_fd((int)args->a, 1 /*POLLIN*/, uc);
	if (result) return result;
	return accepted(getname_with_reverse(TAWC_SYS_accept4, args->a,
				    args->b, args->c, args->d));
}

/* struct ucred mirror (SO_PEERCRED out-value): pid, uid, gid — three
 * 32-bit words. */
struct tawc_ucred {
	int32_t  pid;
	uint32_t uid;
	uint32_t gid;
};
_Static_assert(sizeof(struct tawc_ucred) == 12, "ucred ABI is 3 words");

/* getsockopt(SOL_SOCKET, SO_PEERCRED) hands back KERNEL credentials,
 * bypassing the virtual identity: server getuid() says 0 but the peer
 * shows the real app uid, so any peer-cred-authenticating server (tmux,
 * dbus-daemon, gpg-agent-style socket auth) rejects every guest client
 * (issue: tmux-so-peercred-real-uid-breaks-peer-cred-check). A peer
 * whose kernel uid is our own real uid IS a guest process, and the
 * guest identity every process starts with is virtual root — so report
 * uid/gid 0 for it, keeping the pid real. A guest that virtually
 * setuid'd away from root still shows 0 (its per-process shadow is
 * unreachable from here) — same bounded stance as the rest of the
 * identity model.
 *
 * Received SCM_CREDENTIALS ancillary data is NOT given the same
 * treatment: that would mean trapping recvmsg, which the header comment
 * above rules out (hottest receive syscall; every Wayland/X11/dbus
 * message). No known workload authenticates that way; revisit if one
 * does. Sent credentials are fixed up (real_credentials), or the kernel
 * refuses them.
 *
 * Everything that isn't SO_PEERCRED forwards verbatim. The rewrite path
 * mirrors getname_with_reverse: issue the syscall into a local buffer,
 * edit, copy back honoring the guest's cap (the kernel clamps
 * SO_PEERCRED to min(optlen, sizeof ucred) and reports the clamped
 * length — issuing with our own clamped local length reproduces that). */
static long handle_getsockopt(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	void *guest_val  = (void *)(uintptr_t)args->d;
	void *guest_lenp = (void *)(uintptr_t)args->e;
	long ne = tawcroot_netemu_call(args, uc);
	if (ne != TAWC_ENOSYS) return ne;
	if ((int)args->b != SOL_SOCKET_LEVEL ||
	    (int)args->c != SO_PEERCRED_OPT || !guest_val || !guest_lenp) {
		long result = TAWC_RAW(TAWC_SYS_getsockopt, args->a, args->b,
				args->c, args->d, args->e, 0);
		if (!result && args->b == 1 && args->c == 4)
			tawcroot_tcp_record((int)args->a);
		return result;
	}

	uint32_t guest_cap;
	long e = tawc_copy_from_guest(&guest_cap, sizeof guest_cap, guest_lenp);
	if (e < 0) return TAWC_EFAULT;
	if ((int32_t)guest_cap < 0) return TAWC_EINVAL;  /* kernel order */

	struct tawc_ucred cred = { 0 };
	uint32_t klen = guest_cap < sizeof cred ? guest_cap
					        : (uint32_t)sizeof cred;
	long rv = TAWC_RAW(TAWC_SYS_getsockopt, args->a, args->b, args->c,
			   (long)&cred, (long)&klen, 0);
	if (rv < 0) return rv;

	/* The fake init is pid 1 to its peers too: init's property service
	 * tells its own sets (a finished restorecon) from requests by it. */
	if (klen >= 4 && tawcroot_namespace.init_pid && cred.pid == tawcroot_namespace.init_pid)
		cred.pid = 1;
	uint32_t real_uid = (uint32_t)tawc_getuid();
	uint32_t uid, gid;
	if (klen >= sizeof cred && cred.uid == real_uid &&
	    tawcroot_namespace_peer_ids(cred.pid, &uid, &gid)) {
		cred.uid = uid;
		cred.gid = gid;
	} else if (klen >= 8 && cred.uid == real_uid && tawcroot_identity_euid() == 0) {
		cred.uid = 0;
		if (klen >= sizeof cred) cred.gid = 0;
	}

	if (klen > 0) {
		long ce = tawc_copy_to_guest(guest_val, &cred, klen);
		if (ce < 0) return TAWC_EFAULT;
	}
	long le = tawc_copy_to_guest(guest_lenp, &klen, sizeof klen);
	if (le < 0) return TAWC_EFAULT;
	return rv;
}

/* socket(AF_NETLINK, *, NETLINK_AUDIT) is denied by Android's SELinux
 * app policy with EACCES. libaudit consumers (Debian libpam, sshd built
 * with --with-linux-audit) only tolerate EINVAL/EPROTONOSUPPORT/
 * EAFNOSUPPORT from audit_open() — "kernel without CONFIG_AUDIT" — and
 * treat every other errno as a hard failure: pam_acct_mgmt returns
 * PAM_SYSTEM_ERR (breaking su/login/sshd rootfs-wide) and sshd fatals
 * on TTY logins from linux_audit_write_entry. Answer EPROTONOSUPPORT —
 * the exact errno netlink_create() gives for a protocol left
 * unregistered by an audit-less kernel — so the guest sees that
 * kernel. Everything else passes through. */
static long handle_socket(const tawcroot_syscall_args *args, ucontext_t *uc)
{
	(void)uc;
	if ((int)args->a == AF_NETLINK_FAMILY &&
	    (int)args->c == NETLINK_AUDIT_PROTO)
		return TAWC_EPROTONOSUPPORT;
	long vs = tawcroot_vsock_socket(args->a, args->b, args->c);
	if (vs != TAWC_ENOSYS) return vs;
	long ne = tawcroot_netemu_socket(args->a, args->b, args->c);
	if (ne != TAWC_ENOSYS) return ne;
	long rv = TAWC_RAW(TAWC_SYS_socket, args->a, args->b, args->c,
			   0, 0, 0);
	/* Substitute a silent stub only for listening sockets, and only
	 * once the kernel has actually refused us — see TAWC_UEVENT_TAG:
	 * the uevent monitor, and in init sessions the netfilter log
	 * listeners netd will not start without. */
	if ((rv == TAWC_EACCES || rv == TAWC_EPERM) && (int)args->a == AF_NETLINK_FAMILY) {
		int proto = (int)args->c;
		int nflog = (proto == NETLINK_NFLOG_PROTO || proto == NETLINK_NETFILTER_PROTO) &&
			(tawcroot_namespace.session & TAWC_NS_INIT_SESSION);
		if (proto == NETLINK_KOBJECT_UEVENT_PROTO || nflog) {
			long stub = open_uevent_stub(args->b, nflog, 0);
			if (stub >= 0) return stub;
		}
		/* Generic netlink: requests are answered -ENOENT on the stub
		 * itself (genl_stub.h), so a resolve fails cleanly instead of
		 * the whole socket (NetworkStack's JNI_OnLoad). */
		if (proto == NETLINK_GENERIC_PROTO) {
			long stub = open_uevent_stub(args->b, 1, 1);
			if (stub >= 0) return stub;
		}
	}
	return tawcroot_ports_socket(rv, args->a, args->b);
}

void tawcroot_socket_register(void)
{
	tawcroot_dispatch_install(TAWC_SYS_socket,      handle_socket);
	tawcroot_dispatch_install(TAWC_SYS_bind,        handle_bind);
	tawcroot_dispatch_install(TAWC_SYS_connect,     handle_connect);
	tawcroot_dispatch_install(__NR_listen,         handle_listen);
	tawcroot_dispatch_install(TAWC_SYS_accept,      handle_accept);
	tawcroot_dispatch_install(TAWC_SYS_accept4,     handle_accept4);
	tawcroot_dispatch_install(TAWC_SYS_sendto,      handle_sendto);
	tawcroot_dispatch_install(TAWC_SYS_sendmsg,     handle_sendmsg);
	tawcroot_dispatch_install(TAWC_SYS_getsockname, handle_getsockname);
	tawcroot_dispatch_install(TAWC_SYS_getpeername, handle_getpeername);
	tawcroot_dispatch_install(TAWC_SYS_getsockopt,  handle_getsockopt);
	tawcroot_dispatch_install_lazy(TAWC_SYS_setsockopt, tawcroot_netemu_setsockopt);
	tawcroot_dispatch_install_lazy(TAWC_SYS_read,       tawcroot_netemu_read);
}
