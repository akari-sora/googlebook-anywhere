// Rehost LMKD boundary: Android's host kernel already owns memory pressure for every guest process.
// Keep the framework's long-lived seqpacket connection open and drain its bookkeeping commands so
// ActivityManager does not spin reconnecting to a daemon that cannot manage cgroups in an app sandbox.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CLIENTS 32

static void nonblock(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

int main(void) {
    const char *value = getenv("ANDROID_SOCKET_lmkd");
    if (!value || !*value) {
        fprintf(stderr, "rhlmkd: ANDROID_SOCKET_lmkd missing\n");
        return 1;
    }
    int listen_fd = atoi(value);
    if (listen_fd < 0) return 1;
    nonblock(listen_fd);

    struct pollfd fds[MAX_CLIENTS + 1] = {{.fd = listen_fd, .events = POLLIN}};
    for (int i = 1; i <= MAX_CLIENTS; i++) fds[i].fd = -1;
    unsigned long packets = 0;
    fprintf(stderr, "rhlmkd: boundary socket ready\n");

    for (;;) {
        int rc = poll(fds, MAX_CLIENTS + 1, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            return 1;
        }
        if (fds[0].revents & POLLIN) {
            for (;;) {
                int client = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
                if (client < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    break;
                }
                int slot;
                for (slot = 1; slot <= MAX_CLIENTS && fds[slot].fd >= 0; slot++) {}
                if (slot > MAX_CLIENTS) close(client);
                else fds[slot] = (struct pollfd){.fd = client, .events = POLLIN};
            }
        }
        for (int i = 1; i <= MAX_CLIENTS; i++) {
            if (fds[i].fd < 0 || !fds[i].revents) continue;
            if (fds[i].revents & POLLIN) {
                uint8_t packet[4096];
                ssize_t n;
                while ((n = recv(fds[i].fd, packet, sizeof packet, 0)) > 0) {
                    packets++;
                    if (packets == 1 || packets == 100 || packets == 1000)
                        fprintf(stderr, "rhlmkd: drained packet %lu (%zd bytes)\n", packets, n);
                }
                if (n == 0) fds[i].revents |= POLLHUP;
            }
            if (fds[i].revents & (POLLHUP | POLLERR | POLLNVAL)) {
                close(fds[i].fd);
                fds[i].fd = -1;
            }
            fds[i].revents = 0;
        }
    }
}
