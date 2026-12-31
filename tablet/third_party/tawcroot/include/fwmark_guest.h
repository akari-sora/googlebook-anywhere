/* SPDX-License-Identifier: MIT */
#ifndef TAWCROOT_FWMARK_GUEST_H
#define TAWCROOT_FWMARK_GUEST_H

/* The guest's libnetd_client reaches the HOST netd through the
 * passed-through /dev/socket/fwmarkd (see translate_unix_sockaddr).
 * FwmarkCommand (system/netd/include/FwmarkCommand.h) is 16 bytes up to
 * Android 17 (tawc_fwmark_to_v2 below has the newer hosts' form):
 *   u32 cmdId; u32 netId; u32 uid; u32 trafficCtrlInfo;
 * cmdId 2 is SELECT_NETWORK (ON_ACCEPT 0, ON_CONNECT 1, SELECT_NETWORK 2).
 *
 * netIds of 100 and up are assigned by the GUEST ConnectivityService
 * (the RhNetAgent stand-in network). The host netd has no such network:
 * SELECT_NETWORK with one returns -ENONET, so Network.bindSocket(),
 * Network.openConnection() and NetworkMonitor's probes fail. The guest
 * network IS the host app's network, so the right host-side request is
 * "no explicit network" (NETID_UNSET = 0): the host routes the socket by
 * the app's uid, exactly like an unbound socket. netd's fixed netIds
 * below 100 (dummy 51, unreachable 52, local 99) pass through unchanged. */

#include <stdint.h>
#include <string.h>

#define TAWC_FWMARK_CMD_SIZE        16
#define TAWC_FWMARK_SELECT_NETWORK  2u
#define TAWC_FWMARK_GUEST_NETID_MIN 100u
#define TAWC_FWMARK_GUEST_NETID_MAX 65535u

/* Rewrites a SELECT_NETWORK command for a guest netId to NETID_UNSET in
 * place. Returns 1 when it rewrote, 0 when the command is left alone. */
static inline int tawc_fwmark_unset_guest_netid(uint8_t cmd[TAWC_FWMARK_CMD_SIZE])
{
	uint32_t id, net;
	memcpy(&id, cmd, 4);
	memcpy(&net, cmd + 4, 4);
	if (id != TAWC_FWMARK_SELECT_NETWORK) return 0;
	if (net < TAWC_FWMARK_GUEST_NETID_MIN || net > TAWC_FWMARK_GUEST_NETID_MAX) return 0;
	net = 0;
	memcpy(cmd + 4, &net, 4);
	return 1;
}

/* Android 17 QPR hosts (seen: API 37.2, build CE4A.260930.018) speak another
 * fwmarkd protocol: one 44-byte message, {u32 cmdId; u32 netId; u32 uid;
 * u32 trafficCtrlInfo; 28-byte sockaddr}, and renumbered ids. A guest built
 * for the older protocol (this guest) sends 16 bytes, plus a 36-byte
 * FwmarkConnectInfo {i32 error; u32 latencyMs; 28-byte sockaddr} on
 * connect/sendto/sendmsg/sendmmsg, and such a netd answers -EBADMSG to
 * every message under 44 bytes: Network.bindSocket() fails (it shows as
 * EPERM), NetworkMonitor never validates the guest's network, socket tags
 * are lost. Both layouts read from the two libnetd_client.so (12-22). */
#define TAWC_FWMARK_INFO_SIZE       36
#define TAWC_FWMARK_V2_SIZE         44

/* Builds the 44-byte command from the guest's 16-byte one and its optional
 * connect info (NULL when absent). Returns 1, or 0 for a command the new
 * protocol does not have (QUERY_USER_ACCESS, ON_CONNECT_COMPLETE, unknown):
 * those go out unchanged and the host refuses them. */
static inline int tawc_fwmark_to_v2(const uint8_t cmd[TAWC_FWMARK_CMD_SIZE],
				    const uint8_t *info,
				    uint8_t out[TAWC_FWMARK_V2_SIZE])
{
	/* index: old id. ON_ACCEPT, ON_CONNECT, SELECT_NETWORK,
	 * PROTECT_FROM_VPN, SELECT_FOR_USER, QUERY_USER_ACCESS (gone),
	 * ON_CONNECT_COMPLETE (gone), TAG_SOCKET, UNTAG_SOCKET, ON_SENDMMSG,
	 * ON_SENDMSG, ON_SENDTO. */
	static const int8_t ids[12] = { 0, 1, 2, 3, 4, -1, -1, 5, 6, 7, 8, 9 };
	uint32_t id;
	memcpy(&id, cmd, 4);
	if (id >= sizeof ids || ids[id] < 0) return 0;
	id = (uint32_t)ids[id];
	memcpy(out, &id, 4);
	memcpy(out + 4, cmd + 4, 12);
	if (info) memcpy(out + 16, info + 8, 28);
	else memset(out + 16, 0, 28);
	return 1;
}

#endif
