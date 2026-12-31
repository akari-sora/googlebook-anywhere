/* Unit tests for fwmark_guest.h: which FwmarkCommand the sendmsg hook
 * rewrites before it reaches the host's /dev/socket/fwmarkd. */

#include <cleat/test.h>
#include <stdint.h>
#include <string.h>

#include "fwmark_guest.h"

static void make_cmd(uint8_t c[TAWC_FWMARK_CMD_SIZE], uint32_t id, uint32_t net)
{
	const uint32_t w[4] = {id, net, 1234, 77};
	memcpy(c, w, sizeof w);
}

static uint32_t cmd_netid(const uint8_t c[TAWC_FWMARK_CMD_SIZE])
{
	uint32_t n;
	memcpy(&n, c + 4, 4);
	return n;
}

test(fwmark_guest_select_network_guest_netid_becomes_unset)
{
	uint8_t c[TAWC_FWMARK_CMD_SIZE];
	make_cmd(c, 2, 100);
	test_int_eq(tawc_fwmark_unset_guest_netid(c), 1);
	test_int_eq(cmd_netid(c), 0);
	make_cmd(c, 2, 65535);
	test_int_eq(tawc_fwmark_unset_guest_netid(c), 1);
	test_int_eq(cmd_netid(c), 0);
	uint32_t w[4];
	memcpy(w, c, sizeof w);
	test_int_eq(w[0], 2);
	test_int_eq(w[2], 1234);
	test_int_eq(w[3], 77);
}

test(fwmark_guest_fixed_netids_pass)
{
	uint8_t c[TAWC_FWMARK_CMD_SIZE];
	const uint32_t fixed[] = {0, 51, 52, 99, 65536};
	for (unsigned i = 0; i < sizeof fixed / sizeof fixed[0]; i++) {
		make_cmd(c, 2, fixed[i]);
		test_int_eq(tawc_fwmark_unset_guest_netid(c), 0);
		test_int_eq(cmd_netid(c), fixed[i]);
	}
}

test(fwmark_guest_other_commands_pass)
{
	uint8_t c[TAWC_FWMARK_CMD_SIZE];
	const uint32_t ids[] = {0, 1, 3, 4, 5, 6, 7};
	for (unsigned i = 0; i < sizeof ids / sizeof ids[0]; i++) {
		make_cmd(c, ids[i], 100);
		test_int_eq(tawc_fwmark_unset_guest_netid(c), 0);
		test_int_eq(cmd_netid(c), 100);
	}
}

/* The 44-byte form of Android 17 QPR hosts (API 37.2). */
static uint32_t word(const uint8_t *b, unsigned i)
{
	uint32_t v;
	memcpy(&v, b + 4 * i, 4);
	return v;
}

test(fwmark_guest_v2_select_network)
{
	uint8_t c[TAWC_FWMARK_CMD_SIZE], out[TAWC_FWMARK_V2_SIZE];
	memset(out, 0xaa, sizeof out);
	make_cmd(c, 2, 0);
	test_int_eq(tawc_fwmark_to_v2(c, 0, out), 1);
	test_int_eq(word(out, 0), 2);
	test_int_eq(word(out, 1), 0);
	test_int_eq(word(out, 2), 1234);
	test_int_eq(word(out, 3), 77);
	for (unsigned i = 4; i < TAWC_FWMARK_V2_SIZE / 4; i++) test_int_eq(word(out, i), 0);
}

test(fwmark_guest_v2_renumbers)
{
	uint8_t c[TAWC_FWMARK_CMD_SIZE], out[TAWC_FWMARK_V2_SIZE];
	const uint32_t map[][2] = {{0, 0}, {1, 1}, {2, 2}, {3, 3}, {4, 4}, {7, 5}, {8, 6}, {9, 7}, {10, 8}, {11, 9}};
	for (unsigned i = 0; i < sizeof map / sizeof map[0]; i++) {
		make_cmd(c, map[i][0], 5);
		test_int_eq(tawc_fwmark_to_v2(c, 0, out), 1);
		test_int_eq(word(out, 0), map[i][1]);
	}
	const uint32_t gone[] = {5, 6, 12, 0xffffffffu};
	for (unsigned i = 0; i < sizeof gone / sizeof gone[0]; i++) {
		make_cmd(c, gone[i], 5);
		test_int_eq(tawc_fwmark_to_v2(c, 0, out), 0);
	}
}

test(fwmark_guest_v2_connect_address)
{
	uint8_t c[TAWC_FWMARK_CMD_SIZE], out[TAWC_FWMARK_V2_SIZE], info[TAWC_FWMARK_INFO_SIZE];
	for (unsigned i = 0; i < sizeof info; i++) info[i] = (uint8_t)(i + 1);
	make_cmd(c, 1, 0);
	test_int_eq(tawc_fwmark_to_v2(c, info, out), 1);
	/* The error and latency words are dropped; the 28-byte address follows the four command words. */
	test_int_eq(memcmp(out + 16, info + 8, 28), 0);
}
