/* SPDX-License-Identifier: MIT */
/* A cleat test like the rest of tests/unit (it had its own main(), which
 * the tests orchestrator cannot link: duplicate symbol main). */
#include <cleat/test.h>

#include <string.h>
#include "genl_stub.h"

#define CHECK(c) test_true(c)

static size_t put_msg(uint8_t *b, uint32_t len, uint16_t type, uint16_t flags, uint32_t seq, uint32_t pid)
{
	memset(b, 0xab, len);
	memcpy(b, &len, 4); memcpy(b + 4, &type, 2); memcpy(b + 6, &flags, 2);
	memcpy(b + 8, &seq, 4); memcpy(b + 12, &pid, 4);
	return len;
}

test(unit_genl_stub_error_replies)
{
	uint8_t buf[256];
	struct tawc_genl_err_reply r;
	size_t off = 0;

	/* libnl CTRL_CMD_GETFAMILY "nl_android_apf": 16 hdr + 4 genl + 4+15 attr = 39 -> 40 aligned */
	size_t n = put_msg(buf, 39, 0x10, 0x5, 1734567890u, 4242u);
	CHECK(tawc_genl_next_reply(buf, n, &off, &r) == 1);
	CHECK(r.len == 36 && r.type == 2 && r.flags == 0x100);
	CHECK(r.seq == 1734567890u && r.pid == 4242u && r.error == -2);
	CHECK(memcmp(r.request_header, buf, 16) == 0);
	CHECK(off == n);  /* clamped: 40 > 39 */
	CHECK(tawc_genl_next_reply(buf, n, &off, &r) == 0);

	/* two messages in one datagram */
	off = 0;
	size_t a = put_msg(buf, 20, 0x10, 0x5, 7, 1);
	put_msg(buf + 20, 24, 0x10, 0x5, 8, 1);
	CHECK(tawc_genl_next_reply(buf, 44, &off, &r) == 1 && r.seq == 7 && off == a);
	CHECK(tawc_genl_next_reply(buf, 44, &off, &r) == 1 && r.seq == 8 && off == 44);
	CHECK(tawc_genl_next_reply(buf, 44, &off, &r) == 0);

	/* short or bogus input: no reply, no overrun */
	off = 0;
	CHECK(tawc_genl_next_reply(buf, 15, &off, &r) == 0);
	put_msg(buf, 16, 0, 0, 0, 0);
	uint32_t bad = 3; memcpy(buf, &bad, 4);
	off = 0;
	CHECK(tawc_genl_next_reply(buf, 16, &off, &r) == 0);
	off = 300;
	CHECK(tawc_genl_next_reply(buf, 16, &off, &r) == 0);
}
