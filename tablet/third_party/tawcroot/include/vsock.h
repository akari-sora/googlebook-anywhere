/* AF_VSOCK emulation over abstract AF_UNIX sockets. See src/vsock.c. */

#pragma once

#include <stdint.h>
#include "arch.h"

/* socket(AF_VSOCK, type, proto): an AF_UNIX socket of the same type.
 * TAWC_ENOSYS when the family is not AF_VSOCK or emulation is off. */
long tawcroot_vsock_socket(long domain, long type, long proto);

/* bind/connect with a sockaddr_vm. TAWC_ENOSYS when the address is not
 * AF_VSOCK or emulation is off. */
long tawcroot_vsock_bind(const tawcroot_syscall_args *args);
long tawcroot_vsock_connect(const tawcroot_syscall_args *args);

/* Rewrite a kernel-returned AF_UNIX name of an emulated vsock socket into
 * a sockaddr_vm, in place. Returns 1 when rewritten. `buf` holds at least
 * 16 bytes. */
int tawcroot_vsock_rewrite_name(void *buf, long *lenp);

/* 0 when the accepted `fd` belongs to an emulated vsock port and its peer
 * is another app; 1 for everything else. */
int tawcroot_vsock_peer_ok(int fd);

/* IOCTL_VM_SOCKETS_GET_LOCAL_CID on any fd. TAWC_ENOSYS otherwise. */
long tawcroot_vsock_ioctl(int fd, unsigned int cmd, long arg);

/* Local CID of this instance, 0 when emulation is off. */
uint32_t tawcroot_vsock_local_cid(void);
