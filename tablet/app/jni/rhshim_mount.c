// rhshim_mount: files that the media provider opens through its own mount (ro.rh.storage_mount=1 beside ro.rh.storage=1, default off).
//
// On a phone /mnt/user/N/emulated is served by the media provider itself, and it opens some files there a second time: a photo
// whose place the app may not know, a picture chosen in the photo picker. An app cannot mount, so there is nothing at that path
// here. For an opening for reading this asks the part of ours that holds the other end of the provider's file service
// (StorageMount.java) and gets a finished copy from it, open for reading only, or an error number. It names the path and the
// thread, because the provider keeps by thread for whom it opens. What may be seen in the file is decided by the provider alone.
//
// Whatever goes wrong here ends as it does without the switch: "no such file". No line in any log names a path.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/system_properties.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MOUNT "/mnt/user/"
// In the shared storage beside the users' folders: tawcroot lets no app reach a name there that is not its user's (owners.h).
#define ASK "/data/media/mount"
#define WAIT_S 22   // the other side gives up after 20
#define LONGEST 4000

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

// The process that may answer: it has written its number beside the socket.
static int answers_for_us(int s) {
    char b[16] = {0};
    int f = (int)syscall(__NR_openat, AT_FDCWD, ASK "/process", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (f < 0) return 0;
    ssize_t n = read(f, b, sizeof b - 1); close(f);
    char *end; long want = n > 0 ? strtol(b, &end, 10) : 0;
    struct ucred c; socklen_t l = sizeof c;
    return want > 1 && *end == '\n' && !getsockopt(s, SOL_SOCKET, SO_PEERCRED, &c, &l) && l == sizeof c && c.pid == want;
}

// A file, or -error.
static int ask(const char *path, size_t len, int cloexec) {
    int fd = -ENOENT, s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (s < 0) return fd;
    struct sockaddr_un a = {.sun_family = AF_UNIX, .sun_path = ASK "/socket"};
    struct timeval tv = {.tv_sec = 1};
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);   // also of connect()
    if (connect(s, (struct sockaddr *)&a, sizeof a) || !answers_for_us(s)) goto out;

    int32_t thread = (int32_t)syscall(__NR_gettid), error = ENOENT;
    struct iovec q[2] = {{&thread, sizeof thread}, {(void *)path, len}}, r = {&error, sizeof error};
    struct msghdr m = {.msg_iov = q, .msg_iovlen = 2};
    if (sendmsg(s, &m, MSG_NOSIGNAL) != (ssize_t)(sizeof thread + len)) goto out;

    union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int))]; } u;
    long until = now_ms() + WAIT_S * 1000L, left;
    ssize_t n = -1;
    while ((left = until - now_ms()) > 0) {
        tv.tv_sec = left / 1000; tv.tv_usec = left % 1000 * 1000 + 1;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        memset(&u, 0, sizeof u);
        m = (struct msghdr){.msg_iov = &r, .msg_iovlen = 1, .msg_control = &u, .msg_controllen = sizeof u};
        n = recvmsg(s, &m, cloexec ? MSG_CMSG_CLOEXEC : 0);
        if (n >= 0 || errno != EINTR) break;
    }
    if (n < 0) goto out;
    int got = -1;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS && c->cmsg_len == CMSG_LEN(sizeof got)) memcpy(&got, CMSG_DATA(c), sizeof got);
    if (n == sizeof error && !error && got >= 0 && !(m.msg_flags & (MSG_CTRUNC | MSG_TRUNC))) fd = got;
    else {
        if (got >= 0) close(got);
        if (n == sizeof error && error > 0 && error < 4096) fd = -error;
    }
out:
    close(s);
    return fd;
}

// from rh_open_hook: a file descriptor, -1 with errno, or -2 = not ours
int rh_mount_open(const char *path, int flags) {
    static int on = -1;
    if (strncmp(path, MOUNT, sizeof MOUNT - 1) || (flags & (O_ACCMODE | O_CREAT | O_TRUNC | O_APPEND | O_DIRECTORY | O_PATH))) return -2;
    if (on < 0) { char v[PROP_VALUE_MAX] = {0}; on = __system_property_get("ro.rh.storage_mount", v) == 1 && v[0] == '1'; }
    if (!on) return -2;
    size_t len = strlen(path);
    int fd = len > LONGEST ? -ENOENT : ask(path, len, (flags & O_CLOEXEC) != 0);
    if (fd >= 0) return fd;
    errno = -fd;
    return -1;
}
