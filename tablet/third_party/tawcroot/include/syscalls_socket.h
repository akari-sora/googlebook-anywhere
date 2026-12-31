/* AF_UNIX socket address translation for bind/connect/accept. See
 * syscalls_socket.c.
 */

#pragma once

/* Register the socket handler set in the dispatch table. Called from
 * tawcroot_dispatch_init. */
void tawcroot_socket_register(void);

/* The fwmarkd protocol of the host netd (fwmark_guest.h): 1 = 16-byte
 * commands, 2 = only the 44-byte ones, 0 = no usable answer within 1 s.
 * `path`: netd's socket, or a test's. */
#define TAWC_FWMARKD_SOCKET "/dev/socket/fwmarkd"
int tawcroot_probe_fwmark(const char *path);

/* Forget the recorded tier-3 parent-dir fds (see sock_parents in
 * syscalls_socket.c). Test teardown only — the fds themselves live in
 * tawcroot_reserved_fds and are closed by the caller. */
void tawcroot_socket_reset(void);
