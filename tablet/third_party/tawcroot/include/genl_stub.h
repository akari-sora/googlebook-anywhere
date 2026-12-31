/* SPDX-License-Identifier: MIT */
#ifndef TAWCROOT_GENL_STUB_H
#define TAWCROOT_GENL_STUB_H

/* Generic netlink (NETLINK_GENERIC) for a guest whose host app may not
 * open one. Android's NetworkStack loads libnetworkstackutilsjni, whose
 * JNI_OnLoad (API 37+) does genl_connect() + genl_ctrl_resolve(
 * "nl_android_apf") and returns JNI_ERR when genl_connect fails for
 * euid 0 / 1000 / 1073; the NetworkStack then dies the moment
 * ConnectivityService asks it for a NetworkMonitor, and system_server
 * aborts with "Lost network stack".
 *
 * The socket becomes a stub (see open_uevent_stub) and every request
 * written to it is answered at once on the stub itself with what a
 * kernel without the requested family says: NLMSG_ERROR, -ENOENT,
 * echoing the request header. Nothing ever blocks waiting for a reply
 * that can't come; libnl's resolve fails cleanly and the caller carries
 * on without the family. */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TAWC_GENL_NLMSG_ERROR 2u
#define TAWC_GENL_NLM_F_CAPPED 0x100u
#define TAWC_GENL_HDR 16u

struct tawc_genl_err_reply {
	uint32_t len;
	uint16_t type, flags;
	uint32_t seq, pid;
	int32_t error;
	uint8_t request_header[TAWC_GENL_HDR];
};
_Static_assert(sizeof(struct tawc_genl_err_reply) == 36, "nlmsghdr + nlmsgerr is 36 bytes");

/* Builds the reply for the netlink message at `*off` in `req` (`have`
 * bytes) and advances `*off` past it (4-byte aligned). Returns 1 when
 * `out` holds a reply, 0 when no complete message header is left. */
static inline int tawc_genl_next_reply(const uint8_t *req, size_t have, size_t *off,
				       struct tawc_genl_err_reply *out)
{
	size_t o = *off;
	if (o > have || have - o < TAWC_GENL_HDR) return 0;
	uint32_t len;
	memcpy(&len, req + o, 4);
	if (len < TAWC_GENL_HDR) return 0;
	memset(out, 0, sizeof *out);
	out->len = (uint32_t)sizeof *out;
	out->type = TAWC_GENL_NLMSG_ERROR;
	out->flags = TAWC_GENL_NLM_F_CAPPED;
	memcpy(&out->seq, req + o + 8, 4);
	memcpy(&out->pid, req + o + 12, 4);
	out->error = -2;  /* ENOENT: no such family / object */
	memcpy(out->request_header, req + o, TAWC_GENL_HDR);
	size_t step = ((size_t)len + 3u) & ~(size_t)3u;
	*off = (step > have - o) ? have : o + step;
	return 1;
}

#endif
