/* tawcroot --probe-fwmark against a fake netd on a real AF_UNIX socket: which
 * protocol it reports, and that a netd that never answers cannot hold up the
 * guest's start (1 s, and no second question after a timeout). */

#include <cleat/test.h>

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "hosted.h"

#include "syscalls_socket.h"

enum netd_kind { NETD_SILENT, NETD_V1, NETD_V2, NETD_HANGS_UP };

struct fake_netd {
	enum netd_kind kind;
	int listener;
	char path[96];
	pthread_t thread;
	int held[4];     /* connections kept open, as a wedged netd would */
	int questions;   /* accepted connections */
	int with_fd;     /* questions that carried a descriptor */
	int last_len;
};

static void *netd_main(void *arg)
{
	struct fake_netd *n = arg;
	for (;;) {
		int c = accept(n->listener, NULL, NULL);
		if (c < 0) return NULL; /* shut down by netd_stop */
		if (n->questions < 4) n->held[n->questions] = c;
		n->questions++;
		if (n->kind == NETD_SILENT) continue;
		if (n->kind == NETD_HANGS_UP) {
			shutdown(c, SHUT_RDWR);
			continue;
		}
		uint8_t buf[128];
		char control[CMSG_SPACE(sizeof(int))];
		struct iovec iov = { buf, sizeof buf };
		struct msghdr mh = { .msg_iov = &iov, .msg_iovlen = 1,
				     .msg_control = control, .msg_controllen = sizeof control };
		n->last_len = (int)recvmsg(c, &mh, 0);
		struct cmsghdr *cm = CMSG_FIRSTHDR(&mh);
		if (cm && cm->cmsg_type == SCM_RIGHTS) {
			int fd;
			memcpy(&fd, CMSG_DATA(cm), sizeof fd);
			close(fd);
			n->with_fd++;
		}
		const int want = n->kind == NETD_V1 ? 16 : 44;
		const int32_t answer = n->last_len >= want ? 0 : -EBADMSG;
		(void)!write(c, &answer, sizeof answer);
	}
}

static int netd_start(struct fake_netd *n, enum netd_kind kind)
{
	const char *tmp = getenv("TMPDIR");
	memset(n, 0, sizeof *n);
	n->kind = kind;
	snprintf(n->path, sizeof n->path, "%s/fwmarkd-%d-%d", tmp && strlen(tmp) < 60 ? tmp : ".",
		 (int)getpid(), (int)kind);
	unlink(n->path);
	struct sockaddr_un un = { .sun_family = AF_UNIX };
	memcpy(un.sun_path, n->path, strlen(n->path) + 1);
	n->listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (n->listener < 0 || bind(n->listener, (struct sockaddr *)&un, sizeof un) || listen(n->listener, 4))
		return -errno;
	return -pthread_create(&n->thread, NULL, netd_main, n);
}

static void netd_stop(struct fake_netd *n)
{
	shutdown(n->listener, SHUT_RDWR);
	pthread_join(n->thread, NULL);
	close(n->listener);
	for (int i = 0; i < n->questions && i < 4; i++) close(n->held[i]);
	unlink(n->path);
}

static long timed_probe_ms(const char *path, int *result)
{
	struct timespec a, b;
	clock_gettime(CLOCK_MONOTONIC, &a);
	*result = tawcroot_probe_fwmark(path);
	clock_gettime(CLOCK_MONOTONIC, &b);
	return (b.tv_sec - a.tv_sec) * 1000 + (b.tv_nsec - a.tv_nsec) / 1000000;
}

test(fwmark_probe_silent_netd_is_none_after_one_second)
{
	struct fake_netd n;
	int got = -1;
	test_int_eq(netd_start(&n, NETD_SILENT), 0);
	const long ms = timed_probe_ms(n.path, &got);
	netd_stop(&n);
	test_int_eq(got, 0);
	test_true(ms >= 900);
	test_true(ms < 1900); /* one timeout, not one per question */
	test_int_eq(n.questions, 1);
}

test(fwmark_probe_old_protocol)
{
	struct fake_netd n;
	int got = -1;
	test_int_eq(netd_start(&n, NETD_V1), 0);
	const long ms = timed_probe_ms(n.path, &got);
	netd_stop(&n);
	test_int_eq(got, 1);
	test_true(ms < 900);
	test_int_eq(n.questions, 1);
	test_int_eq(n.with_fd, 1);
	test_int_eq(n.last_len, 16);
}

test(fwmark_probe_new_protocol)
{
	struct fake_netd n;
	int got = -1;
	test_int_eq(netd_start(&n, NETD_V2), 0);
	const long ms = timed_probe_ms(n.path, &got);
	netd_stop(&n);
	test_int_eq(got, 2);
	test_true(ms < 900);
	test_int_eq(n.questions, 2);
	test_int_eq(n.with_fd, 2);
	test_int_eq(n.last_len, 44);
}

test(fwmark_probe_netd_that_hangs_up_or_is_missing_is_none)
{
	struct fake_netd n;
	int got = -1;
	test_int_eq(netd_start(&n, NETD_HANGS_UP), 0);
	test_true(timed_probe_ms(n.path, &got) < 900);
	netd_stop(&n);
	test_int_eq(got, 0);
	got = -1;
	test_true(timed_probe_ms(n.path, &got) < 900); /* the socket is gone now */
	test_int_eq(got, 0);
}
