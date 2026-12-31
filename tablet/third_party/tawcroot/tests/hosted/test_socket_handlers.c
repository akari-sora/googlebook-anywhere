/* Hosted handler-level tests for syscalls_socket.c's sun_path budget
 * tiers (issue: tawcroot-af-unix-sun-path-budget).
 *
 * sun_path is 108 bytes including NUL. The host-absolute rendering
 * (tier 1) spends the rootfs host prefix on every translated socket
 * path, so guest paths that are fine natively can overflow. These
 * tests pin the fallback spellings:
 *
 *   tier 2 — /proc/self/fd/<base_fd>/<suffix>  (short suffix)
 *   tier 3 — /proc/self/fd/<parent_fd>/<leaf>  (long suffix; bind
 *            reserves the parent fd so getsockname/getpeername can
 *            reverse-translate the stored spelling)
 *
 * All paths here are built relative to the tmpdir rootfs, whose host
 * prefix (~/tmp/tawcroot-hosted-*) is >20 bytes — enough that a
 * 86-byte guest suffix overflows tier 1 deterministically.
 */

#include <cleat/test.h>

#include <errno.h>
#include <linux/netlink.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include "hosted.h"
#include "../integration/rootfs_helpers.h"

#include "errno_neg.h"
#include "fdtab.h"
#include "path.h"
#include "namespace.h"
#include "sysnr.h"

static struct sockaddr_un captured_unix_addr;
static long captured_unix_len;
static long captured_unix_nr;

static bool capture_unix_addr(long nr, const long args[6], long *ret)
{
	if (nr != TAWC_SYS_bind && nr != TAWC_SYS_connect) return false;
	memset(&captured_unix_addr, 0, sizeof captured_unix_addr);
	captured_unix_len = args[2];
	captured_unix_nr = nr;
	size_t n = captured_unix_len > (long)sizeof captured_unix_addr
		? sizeof captured_unix_addr : (size_t)captured_unix_len;
	memcpy(&captured_unix_addr, (const void *)(uintptr_t)args[1], n);
	*ret = -ECONNREFUSED;
	return true;
}

static void check_abstract_translation(TestCtx *test_ctx, const char *name,
				       int host_bridge, int bind_call)
{
	struct sockaddr_un sa;
	memset(&sa, 0, sizeof sa);
	sa.sun_family = AF_UNIX;
	size_t name_len = strlen(name);
	test_true(name_len + 1 <= sizeof sa.sun_path);
	memcpy(sa.sun_path + 1, name, name_len);
	long addrlen = (long)offsetof(struct sockaddr_un, sun_path) + 1 +
		(long)name_len;

	captured_unix_len = 0;
	captured_unix_nr = -1;
	long nr = bind_call ? TAWC_SYS_bind : TAWC_SYS_connect;
	test_int_eq(th_sys(nr, 123, &sa, addrlen, 0, 0, 0), -ECONNREFUSED);
	test_int_eq(captured_unix_nr, nr);
	test_int_eq(captured_unix_addr.sun_family, AF_UNIX);

	char expected[sizeof sa.sun_path];
	memset(expected, 0, sizeof expected);
	expected[0] = '\0';
	if (!host_bridge || bind_call) {
		int n = snprintf(expected + 1, sizeof expected - 1, "tawc4242.%s",
				 name);
		test_true(n > 0 && (size_t)n < sizeof expected - 1);
		test_int_eq(captured_unix_len,
			    (long)offsetof(struct sockaddr_un, sun_path) + 1 + n);
		test_true(memcmp(captured_unix_addr.sun_path, expected,
				 (size_t)n + 1) == 0);
	} else {
		memcpy(expected + 1, name, name_len);
		test_int_eq(captured_unix_len, addrlen);
		test_true(memcmp(captured_unix_addr.sun_path, expected,
				 name_len + 1) == 0);
	}
}

/* Init-session isolation must not hide the app-owned host bridges. Only
 * outbound use bypasses the prefix; ordinary and near-miss names, plus
 * every bind(), stay private to the guest session. The app's own names
 * are matched by their common start, not one by one: the names below are
 * the ones in use, and a name that is missing in the code shows only as
 * a slot that never starts or a Terminal that does not open. */
test(hosted_abstract_rehost_bridge_allowlist)
{
	th_view v;
	th_setup(&v, "abstract-bridge");
	struct tawc_namespace saved_namespace = tawcroot_namespace;
	tawcroot_namespace.init_pid = 4242;
	tawcroot_test_raw_hook = capture_unix_addr;

	static const char *const own[] = {
		"rhbf-123-binder",
		"dev.iml1s.googlebook.rehostboot.present",
		"dev.iml1s.googlebook.rehostboot.keys",
		"dev.iml1s.googlebook.rehostboot.keyhold",
		"dev.iml1s.googlebook.rehostboot.kbd",
		"dev.iml1s.googlebook.rehostboot.hint",
		"dev.iml1s.googlebook.rehostboot.sound",
		"dev.iml1s.googlebook.rehostboot.ime",
		"dev.iml1s.googlebook.rehostboot.dns",
		"dev.iml1s.googlebook.rehostboot.slotmgr",
		"dev.iml1s.googlebook.rehostboot.slot.slot07",
		"dev.iml1s.googlebook.rehostboot.zslot.slot07",
		"dev.iml1s.googlebook.rehost.vmlaunch",
	};
	for (size_t i = 0; i < sizeof own / sizeof own[0]; i++) {
		check_abstract_translation(test_ctx, own[i], 1, 0);
		check_abstract_translation(test_ctx, own[i], 1, 1);
	}
	check_abstract_translation(test_ctx, "rhbf", 0, 0);
	check_abstract_translation(test_ctx, "rhbfake-123-binder", 0, 0);
	check_abstract_translation(test_ctx,
		"dev.iml1s.googlebook.rehos", 0, 0);
	check_abstract_translation(test_ctx,
		"dev.iml1s.googlebook.other.present", 0, 0);
	check_abstract_translation(test_ctx,
		"x.dev.iml1s.googlebook.rehostboot.present", 0, 0);
	/* One letter beside the common start, at its end and in its middle; to
	 * connect and to bind. */
	static const char *const beside[] = {
		"dev.iml1s.googlebook.rehosu",
		"dev.iml1s.googlebook.rehosuboot.present",
		"dev.iml1s.googlebok.rehostboot.present",
	};
	for (size_t i = 0; i < sizeof beside / sizeof beside[0]; i++) {
		check_abstract_translation(test_ctx, beside[i], 0, 0);
		check_abstract_translation(test_ctx, beside[i], 0, 1);
	}
	check_abstract_translation(test_ctx, "ordinary-guest-socket", 0, 0);

	tawcroot_test_raw_hook = NULL;
	tawcroot_namespace = saved_namespace;
	th_teardown(&v);
}

/* Build "<dir>/<name repeated to `len` chars>" guest paths. */
static void fill_name(char *dst, char c, size_t len)
{
	memset(dst, c, len);
	dst[len] = '\0';
}

static void mk_sockaddr(struct sockaddr_un *sa, const char *path)
{
	memset(sa, 0, sizeof *sa);
	sa->sun_family = AF_UNIX;
	memcpy(sa->sun_path, path, strlen(path));
}

/* Like test(), but without the auto-registering constructor: the three
 * successful-bind tests below are registered conditionally in the
 * register_dynamic_tests block, so they don't run where the kernel
 * refuses to create a socket file in the test tmpdir (see there). */
#define socket_test(name) \
	static void test_##name([[maybe_unused]] TestCtx *test_ctx, \
				[[maybe_unused]] void const *_null_test_data)

/* Can we create an AF_UNIX socket *file* in TAWCROOT_TEST_TMPDIR? On a
 * real device's app context (app_data_file) yes, so production and the
 * physical-device test path exercise the tiers for real. But Android's
 * shell domain can't create a sock_file under shell_data_file, so the
 * emulator device suite (adb shell, /data/local/tmp) gets EACCES on any
 * successful bind — the same SELinux limitation that makes the
 * FIFO/mknod checks host-only. Probe once and skip rather than fail. */
static int socket_files_creatable(void)
{
	char dir[512];
	snprintf(dir, sizeof dir, "%s/tawcroot-sockprobe-%d",
		 TAWCROOT_TEST_TMPDIR, getpid());
	mkdir(dir, 0755);
	char sp[600];
	snprintf(sp, sizeof sp, "%s/s", dir);

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un sa;
	mk_sockaddr(&sa, sp);
	int ok = fd >= 0 && bind(fd, (struct sockaddr *)&sa, sizeof sa) == 0;
	if (fd >= 0) close(fd);
	unlink(sp);
	rmdir(dir);
	return ok;
}

/* bind through the handler; returns the raw handler rv. th_sys()
 * captures `test_ctx`, so helpers take it explicitly. */
static long th_bind(TestCtx *test_ctx, int fd, const char *guest_path)
{
	struct sockaddr_un sa;
	mk_sockaddr(&sa, guest_path);
	return th_sys(TAWC_SYS_bind, fd, &sa, sizeof sa, 0, 0, 0);
}

/* getsockname through the handler into `out` (must hold 108+). */
static long th_getsockname(TestCtx *test_ctx, int fd,
			   char *out, size_t out_cap)
{
	struct sockaddr_un sa;
	unsigned int len = sizeof sa;
	memset(&sa, 0, sizeof sa);
	long rv = th_sys(TAWC_SYS_getsockname, fd, &sa, &len, 0, 0, 0);
	if (rv < 0) return rv;
	size_t n = strnlen(sa.sun_path, sizeof sa.sun_path);
	if (n + 1 > out_cap) n = out_cap - 1;
	memcpy(out, sa.sun_path, n);
	out[n] = '\0';
	return rv;
}

/* Tier 2: guest suffix short enough for /proc/self/fd/<rootfs_fd>/
 * <suffix> but the host-absolute path overflows sun_path. The bind
 * must succeed, create the socket inode at the translated host
 * location, and getsockname must reverse-translate the /proc spelling
 * back to the guest path. */
socket_test(hosted_unix_bind_over_budget_short_suffix)
{
	th_view v;
	th_setup(&v, "sock-t2");
	test_true(strlen(v.root) > 20);

	char guest[128] = "/run/";
	fill_name(guest + 5, 'a', 82);          /* guest len 87 */
	char host[4300];
	snprintf(host, sizeof host, "%s%s", v.root, guest);
	test_true(strlen(host) > 107);           /* tier 1 must overflow */

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	test_true(fd >= 0);
	test_int_eq(th_bind(test_ctx, fd, guest), 0);

	struct stat st = {0};
	test_int_eq(stat(host, &st), 0);
	test_true(S_ISSOCK(st.st_mode));

	char back[128];
	test_int_eq(th_getsockname(test_ctx, fd, back, sizeof back), 0);
	test_str_eq(back, guest);

	test_int_eq(close(fd), 0);
	th_teardown(&v);
}

/* Tier 3: the suffix itself overflows the tier-2 spelling; bind
 * anchors a reserved parent-dir fd. Two binds in the same directory
 * must share one reserved fd (dedup by dev/ino), and getsockname of
 * both must reverse-translate. */
socket_test(hosted_unix_bind_over_budget_deep_suffix)
{
	th_view v;
	th_setup(&v, "sock-t3");

	char dir[64];
	fill_name(dir, 'b', 60);
	char hostdir[4300];
	snprintf(hostdir, sizeof hostdir, "%s/run/%s", v.root, dir);
	test_true(rh_mkdir_p(hostdir, 0755));

	char guest1[128], guest2[128];
	snprintf(guest1, sizeof guest1, "/run/%s/", dir);
	fill_name(guest1 + strlen(guest1), 'c', 40);   /* len 106 */
	snprintf(guest2, sizeof guest2, "/run/%s/", dir);
	fill_name(guest2 + strlen(guest2), 'd', 40);

	size_t reserved_before = tawcroot_n_reserved_fds;

	int fd1 = socket(AF_UNIX, SOCK_STREAM, 0);
	int fd2 = socket(AF_UNIX, SOCK_STREAM, 0);
	test_true(fd1 >= 0 && fd2 >= 0);
	test_int_eq(th_bind(test_ctx, fd1, guest1), 0);
	test_int_eq(th_bind(test_ctx, fd2, guest2), 0);

	/* One parent dir → one reserved anchor for both sockets. */
	test_int_eq((long)(tawcroot_n_reserved_fds - reserved_before), 1);

	char host[4300];
	snprintf(host, sizeof host, "%s%s", v.root, guest1);
	struct stat st = {0};
	test_int_eq(stat(host, &st), 0);
	test_true(S_ISSOCK(st.st_mode));

	char back[128];
	test_int_eq(th_getsockname(test_ctx, fd1, back, sizeof back), 0);
	test_str_eq(back, guest1);
	test_int_eq(th_getsockname(test_ctx, fd2, back, sizeof back), 0);
	test_str_eq(back, guest2);

	test_int_eq(close(fd1), 0);
	test_int_eq(close(fd2), 0);
	th_teardown(&v);
}

/* connect to an over-budget path: the parent fd is transient (no
 * reserved-fd growth), and getpeername on the client reverse-
 * translates the server's stored tier-3 bind spelling. */
socket_test(hosted_unix_connect_over_budget_transient_fd)
{
	th_view v;
	th_setup(&v, "sock-conn");

	char dir[64];
	fill_name(dir, 'b', 60);
	char hostdir[4300];
	snprintf(hostdir, sizeof hostdir, "%s/run/%s", v.root, dir);
	test_true(rh_mkdir_p(hostdir, 0755));

	char guest[128];
	snprintf(guest, sizeof guest, "/run/%s/", dir);
	fill_name(guest + strlen(guest), 'c', 40);

	int srv = socket(AF_UNIX, SOCK_STREAM, 0);
	test_true(srv >= 0);
	test_int_eq(th_bind(test_ctx, srv, guest), 0);       /* reserves the anchor */
	test_int_eq(listen(srv, 1), 0);

	size_t reserved_after_bind = tawcroot_n_reserved_fds;

	int cli = socket(AF_UNIX, SOCK_STREAM, 0);
	test_true(cli >= 0);
	struct sockaddr_un sa;
	mk_sockaddr(&sa, guest);
	test_int_eq(th_sys(TAWC_SYS_connect, cli, &sa, sizeof sa, 0, 0, 0), 0);

	/* connect must not accumulate reserved fds. */
	test_int_eq((long)(tawcroot_n_reserved_fds - reserved_after_bind), 0);

	struct sockaddr_un peer;
	unsigned int plen = sizeof peer;
	memset(&peer, 0, sizeof peer);
	test_int_eq(th_sys(TAWC_SYS_getpeername, cli, &peer, &plen, 0, 0, 0), 0);
	test_str_eq(peer.sun_path, guest);

	test_int_eq(close(cli), 0);
	test_int_eq(close(srv), 0);
	th_teardown(&v);
}

/* A single-component leaf too long for even the tier-3 spelling stays
 * -ENAMETOOLONG (the kernel could not bind a path with that leaf under
 * any prefix longer than ~20 bytes either). */
test(hosted_unix_bind_leaf_too_long_enametoolong)
{
	th_view v;
	th_setup(&v, "sock-long");

	char guest[128] = "/";
	fill_name(guest + 1, 'e', 105);          /* 105-byte leaf at / */

	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	test_true(fd >= 0);
	test_int_eq(th_bind(test_ctx, fd, guest), TAWC_ENAMETOOLONG);

	test_int_eq(close(fd), 0);
	th_teardown(&v);
}

/* ----- SO_PEERCRED virtualization ---------------------------------- */

/* Local ucred mirror; <sys/socket.h>'s struct ucred needs _GNU_SOURCE. */
struct test_ucred {
	int32_t  pid;
	uint32_t uid;
	uint32_t gid;
};

/* A peer with our own real uid is a guest process and must be reported
 * as virtual root (issue: tmux-so-peercred-real-uid-breaks-peer-cred-
 * check). socketpair peers carry the creating process's creds, so this
 * runs everywhere — no socket file, no SELinux gating. */
test(hosted_so_peercred_reports_virtual_root)
{
	th_view v;
	th_setup(&v, "sock-cred");

	int sv[2];
	test_int_eq(socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);

	struct test_ucred cred;
	memset(&cred, 0xff, sizeof cred);
	unsigned int len = sizeof cred;
	test_int_eq(th_sys(TAWC_SYS_getsockopt, sv[0], SOL_SOCKET,
			   SO_PEERCRED, &cred, &len, 0), 0);
	test_int_eq(len, sizeof cred);
	test_int_eq(cred.uid, 0);
	test_int_eq(cred.gid, 0);
	test_int_eq(cred.pid, getpid());  /* pid stays real */

	/* Oversized cap clamps to sizeof ucred like the kernel. */
	unsigned int big = 64;
	test_int_eq(th_sys(TAWC_SYS_getsockopt, sv[0], SOL_SOCKET,
			   SO_PEERCRED, &cred, &big, 0), 0);
	test_int_eq(big, sizeof cred);
	test_int_eq(cred.uid, 0);

	/* Truncated cap: kernel copies just that many bytes and reports
	 * the truncated length; uid (bytes 4..8) still rewritten. */
	memset(&cred, 0xff, sizeof cred);
	unsigned int trunc = 8;
	test_int_eq(th_sys(TAWC_SYS_getsockopt, sv[0], SOL_SOCKET,
			   SO_PEERCRED, &cred, &trunc, 0), 0);
	test_int_eq(trunc, 8);
	test_int_eq(cred.uid, 0);
	test_int_eq(cred.gid, 0xffffffff);  /* beyond len: untouched */

	/* Negative optlen is EINVAL before any kernel call. */
	unsigned int neg = 0xffffffffu;
	test_int_eq(th_sys(TAWC_SYS_getsockopt, sv[0], SOL_SOCKET,
			   SO_PEERCRED, &cred, &neg, 0), TAWC_EINVAL);

	/* Non-PEERCRED options forward untouched. */
	int type = -1;
	unsigned int tlen = sizeof type;
	test_int_eq(th_sys(TAWC_SYS_getsockopt, sv[0], SOL_SOCKET,
			   SO_TYPE, &type, &tlen, 0), 0);
	test_int_eq(type, SOCK_STREAM);

	test_int_eq(close(sv[0]), 0);
	test_int_eq(close(sv[1]), 0);
	th_teardown(&v);
}

/* ----- uevent monitor socket --------------------------------------- */

/* libudev's device_monitor_new_full() sequence must complete, or every
 * udev consumer dies — for SDL that means SDL_INIT_HAPTIC fails and
 * SDL3's atomic SDL_Init tears video down with it, so games report
 * "Video subsystem has not been initialized" (issue:
 * sdl-haptic-udev-netlink-kills-video-init).
 *
 * The sequence is: socket(AF_NETLINK, …, NETLINK_KOBJECT_UEVENT),
 * setsockopt(SO_PASSCRED), bind(sockaddr_nl), getsockname() for the
 * assigned port id — with only the socket() and getsockname() results
 * checked by callers, and monitor creation fatal if either fails.
 *
 * Asserting the observable contract rather than the mechanism keeps
 * this valid wherever it runs: the host (and `--device`, which runs as
 * the adb shell uid) may well get a real netlink socket from the
 * kernel, in which case this pins that the handler did not break it.
 * The stub itself is only reachable where the kernel refuses, i.e. the
 * app uid — covered by `test_prodenv_uevent_socket_stub` in the TAWC
 * integration suite, which runs production tawcroot in the
 * untrusted_app domain. */
test(hosted_uevent_monitor_sequence_completes)
{
	th_view v;
	th_setup(&v, "uevent");

	long fd = th_sys(TAWC_SYS_socket, AF_NETLINK,
			 SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK,
			 NETLINK_KOBJECT_UEVENT, 0, 0, 0);
	test_true(fd >= 0);

	/* Native on both a netlink socket and the AF_UNIX stub; untrapped,
	 * so it goes straight to the kernel either way. */
	int one = 1;
	test_int_eq(setsockopt((int)fd, SOL_SOCKET, SO_PASSCRED,
			       &one, sizeof one), 0);

	struct sockaddr_nl snl;
	memset(&snl, 0, sizeof snl);
	snl.nl_family = AF_NETLINK;
	snl.nl_groups = 0;  /* no multicast: needs no CAP_NET_ADMIN */
	test_int_eq(th_sys(TAWC_SYS_bind, fd, &snl, sizeof snl, 0, 0, 0), 0);

	/* monitor_set_nl_address() reads nl_pid back out of this. */
	struct sockaddr_nl got;
	memset(&got, 0xff, sizeof got);
	unsigned int len = sizeof got;
	test_int_eq(th_sys(TAWC_SYS_getsockname, fd, &got, &len, 0, 0, 0), 0);
	test_int_eq(len, sizeof got);
	test_int_eq(got.nl_family, AF_NETLINK);
	test_int_eq(got.nl_groups, 0);

	/* Subscribed to nothing, so a read never has anything for us. */
	char buf[64];
	test_int_eq((int)recv((int)fd, buf, sizeof buf, MSG_DONTWAIT), -1);
	test_int_eq(errno, EAGAIN);

	test_int_eq(close((int)fd), 0);
	th_teardown(&v);
}

/* An init session's netlink bind that the host refuses (an app may not
 * join route/uevent/NFLOG groups) succeeds without effect; outside one
 * the refusal stands. */
static bool deny_bind(long nr, const long args[6], long *ret)
{
	(void)args;
	if (nr != TAWC_SYS_bind) return false;
	*ret = -EACCES;
	return true;
}

test(hosted_netlink_bind_denied_is_accepted_in_init_session)
{
	th_view v;
	th_setup(&v, "netlink-bind");
	long fd = th_sys(TAWC_SYS_socket, AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC,
			 NETLINK_ROUTE, 0, 0, 0);
	test_true(fd >= 0);
	struct sockaddr_nl snl;
	memset(&snl, 0, sizeof snl);
	snl.nl_family = AF_NETLINK;
	snl.nl_groups = 1;  /* RTMGRP_LINK */
	tawcroot_test_raw_hook = deny_bind;
	test_int_eq(th_sys(TAWC_SYS_bind, fd, &snl, sizeof snl, 0, 0, 0), -EACCES);
	uint32_t saved = tawcroot_namespace.session;
	tawcroot_namespace.session |= TAWC_NS_INIT_SESSION;
	test_int_eq(th_sys(TAWC_SYS_bind, fd, &snl, sizeof snl, 0, 0, 0), 0);
	tawcroot_namespace.session = saved;
	tawcroot_test_raw_hook = NULL;
	test_int_eq(close((int)fd), 0);
	th_teardown(&v);
}

/* An init session's NETLINK_NETFILTER socket the host refuses becomes
 * a stand-in that accepts netd's config writes and binds. */
static bool deny_netlink_socket(long nr, const long args[6], long *ret)
{
	if (nr != TAWC_SYS_socket || args[0] != AF_NETLINK) return false;
	*ret = -EACCES;
	return true;
}

test(hosted_netfilter_socket_stub_in_init_session)
{
	th_view v;
	th_setup(&v, "nfnl-stub");
	tawcroot_test_raw_hook = deny_netlink_socket;
	test_int_eq(th_sys(TAWC_SYS_socket, AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
			   12 /* NETLINK_NETFILTER */, 0, 0, 0), -EACCES);
	uint32_t saved = tawcroot_namespace.session;
	tawcroot_namespace.session |= TAWC_NS_INIT_SESSION;
	long fd = th_sys(TAWC_SYS_socket, AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
			 12, 0, 0, 0);
	tawcroot_namespace.session = saved;
	tawcroot_test_raw_hook = NULL;
	test_true(fd >= 0);
	struct sockaddr_nl snl;
	memset(&snl, 0, sizeof snl);
	snl.nl_family = AF_NETLINK;
	test_int_eq(th_sys(TAWC_SYS_bind, fd, &snl, sizeof snl, 0, 0, 0), 0);
	const char msg[16] = "nfulnl-config";
	test_int_eq((int)write((int)fd, msg, sizeof msg), (int)sizeof msg);
	char back[16];
	test_int_eq((int)recv((int)fd, back, sizeof back, MSG_DONTWAIT), (int)sizeof back);
	/* netd addresses the kernel explicitly */
	struct sockaddr_nl kernel;
	memset(&kernel, 0, sizeof kernel);
	kernel.nl_family = AF_NETLINK;
	test_int_eq(th_sys(TAWC_SYS_sendto, fd, msg, sizeof msg, 0, &kernel, sizeof kernel), (long)sizeof msg);
	struct iovec iov = { (void *)msg, sizeof msg };
	struct msghdr mh;
	memset(&mh, 0, sizeof mh);
	mh.msg_name = &kernel;
	mh.msg_namelen = sizeof kernel;
	mh.msg_iov = &iov;
	mh.msg_iovlen = 1;
	test_int_eq(th_sys(TAWC_SYS_sendmsg, fd, &mh, 0, 0, 0, 0), (long)sizeof msg);
	test_int_eq(close((int)fd), 0);
	th_teardown(&v);
}

/* Register the successful-bind tests only where a socket file can
 * actually be created in the test tmpdir (host, and app context on a
 * real device). See socket_files_creatable() above. The
 * enametoolong test never reaches a kernel bind, so it registers
 * unconditionally via test() and runs everywhere. */
register_dynamic_tests
{
	if (!socket_files_creatable()) return;
	csview mod = test_module_from_file(__FILE__);
	register_test(mod, c_sv("hosted_unix_bind_over_budget_short_suffix"),
		      test_hosted_unix_bind_over_budget_short_suffix,
		      nullptr, nullptr);
	register_test(mod, c_sv("hosted_unix_bind_over_budget_deep_suffix"),
		      test_hosted_unix_bind_over_budget_deep_suffix,
		      nullptr, nullptr);
	register_test(mod, c_sv("hosted_unix_connect_over_budget_transient_fd"),
		      test_hosted_unix_connect_over_budget_transient_fd,
		      nullptr, nullptr);
}
