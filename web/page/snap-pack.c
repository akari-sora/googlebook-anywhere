// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 ImL1s
// snap-pack.c: what the workers of snap.ts do with each block of the saved memory: pack it (LZ4's block format, made here from its
// description), unpack it, and a checksum. snap-worker.ts holds the same module, compiled, in base64 (PACK):
//   zig cc -target wasm32-freestanding -mcpu=generic+simd128+bulk_memory -O3 -nostdlib -Wl,--no-entry -Wl,--strip-all -Wl,-z,stack-size=4096
//     -Wl,--export=sum,--export=pack,--export=unpack,--export=lanes,--export=raw,--export=packed -o snap-pack.wasm snap-pack.c && base64 < snap-pack.wasm
// bench/snap-pack-test.mjs compares all three with plain ones, with damaged blocks too.
#include <wasm_simd128.h>
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned u32; typedef unsigned long long u64;
enum { RAW = 2 << 20, PACKED = 4 << 20, SPARE = 64, BITS = 14, NEAR = 65535, TAIL = 12, LAST = 5 };
v128_t lanes[8]; u8 raw[RAW + SPARE], packed[PACKED + SPARE]; static u32 seen[1 << BITS]; // a copy may write up to 31 bytes past its end: SPARE

/** Eight 64-bit lanes: for every 64 bytes, a += the word, then b += a. lanes: the a's, then the b's; they go on from call to call. n: a multiple of 64. */
void sum(const u8 *p, u32 n) {
	v128_t a0 = lanes[0], a1 = lanes[1], a2 = lanes[2], a3 = lanes[3], b0 = lanes[4], b1 = lanes[5], b2 = lanes[6], b3 = lanes[7];
	for (const u8 *e = p + n; p < e; p += 64) {
		a0 = wasm_i64x2_add(a0, wasm_v128_load(p)); a1 = wasm_i64x2_add(a1, wasm_v128_load(p + 16)); a2 = wasm_i64x2_add(a2, wasm_v128_load(p + 32)); a3 = wasm_i64x2_add(a3, wasm_v128_load(p + 48));
		b0 = wasm_i64x2_add(b0, a0); b1 = wasm_i64x2_add(b1, a1); b2 = wasm_i64x2_add(b2, a2); b3 = wasm_i64x2_add(b3, a3);
	}
	lanes[0] = a0; lanes[1] = a1; lanes[2] = a2; lanes[3] = a3; lanes[4] = b0; lanes[5] = b1; lanes[6] = b2; lanes[7] = b3;
}
static inline u32 get4(const u8 *p) { u32 v; __builtin_memcpy(&v, p, 4); return v; }
static inline u32 get2(const u8 *p) { u16 v; __builtin_memcpy(&v, p, 2); return v; }
static inline void put16(u8 *to, const u8 *from) { wasm_v128_store(to, wasm_v128_load(from)); }
static inline u32 slot(u32 v) { return v * 2654435761u >> (32 - BITS); }
/** The rest of a length of 15 (or 15 + 4) and more, in bytes of 255. */
static inline u8 *more(u8 *o, u32 n) { for (; n >= 255; n -= 255) *o++ = 255; *o++ = n; return o; }

/** raw[0, n) packed to `o`: how many bytes it takes, or 0 when that is not less than n (n bytes always mean: not packed). */
u32 pack(u8 *o, u32 n) {
	const u8 *p = raw, *end = raw + n, *stop = end - TAIL, *from = raw; u8 *const start = o, *const full = o + n - 1; if (n <= TAIL + 1) return 0;
	__builtin_memset(seen, 0, sizeof seen); p++;
	for (;;) {
		const u8 *m; u32 tries = 1 << 6; // the longer nothing repeats, the bigger the steps
		for (;;) { if (p > stop) goto rest; u32 v = get4(p), h = slot(v); m = raw + seen[h]; seen[h] = p - raw; if (p - m <= NEAR && get4(m) == v) break; p += tries++ >> 6; }
		while (p > from && m > raw && p[-1] == m[-1]) p--, m--;
		u32 lit = p - from; if (o + lit + lit / 255 + 16 > full) return 0;
		u8 *t = o++; *t = (lit < 15 ? lit : 15) << 4; if (lit >= 15) o = more(o, lit - 15);
		for (u32 i = 0; i < lit; i += 16) put16(o + i, from + i); o += lit; u16 back = p - m; __builtin_memcpy(o, &back, 2); o += 2;
		const u8 *q = p + 4; m += 4; for (const u8 *most = end - LAST; q < most;) { if (q + 16 <= most) { u32 same = wasm_i8x16_bitmask(wasm_i8x16_eq(wasm_v128_load(q), wasm_v128_load(m))); if (same == 0xffff) { q += 16; m += 16; continue; } q += __builtin_ctz(~same); break; } if (*q != *m) break; q++; m++; }
		u32 len = q - p - 4; *t |= len < 15 ? len : 15; if (len >= 15) { if (o + len / 255 + 16 > full) return 0; o = more(o, len - 15); }
		from = p = q; if (p > stop) break; seen[slot(get4(p - 2))] = p - 2 - raw;
	}
rest:;
	u32 lit = end - from; if (o + lit + lit / 255 + 2 > full) return 0; *o++ = (lit < 15 ? lit : 15) << 4; if (lit >= 15) o = more(o, lit - 15); __builtin_memcpy(o, from, lit); return o + lit - start;
}

/** The n bytes at `p` unpacked to raw: 1 when they are whole and give exactly `want` bytes. Damaged ones give 0 and never write outside of raw. */
u32 unpack(const u8 *p, u32 n, u32 want) {
	const u8 *const end = p + n; u8 *o = raw, *const full = raw + want; if (want > RAW) return 0;
	for (;;) {
		if (p >= end) return 0; u32 t = *p++, lit = t >> 4, b; if (lit == 15) do { if (p >= end) return 0; lit += b = *p++; } while (b == 255);
		if (lit > (u32)(end - p) || lit > (u32)(full - o)) return 0; put16(o, p); for (u32 i = 16; i < lit; i += 16) put16(o + i, p + i); p += lit; o += lit;
		if (p == end) return o == full; if (end - p < 2) return 0; u32 back = get2(p), len = t & 15; p += 2; if (!back || back > (u32)(o - raw)) return 0;
		if (len == 15) do { if (p >= end) return 0; len += b = *p++; } while (b == 255); len += 4; if (len > (u32)(full - o)) return 0;
		const u8 *m = o - back; u8 *const to = o + len; if (back >= 16) { do { put16(o, m); o += 16; m += 16; } while (o < to); }
		else { v128_t x = wasm_v128_load(m); const u32 step = back == 1 || back == 2 || back == 4 || back == 8 ? 16 : 16 - 16 % back; u8 at[16]; for (u32 i = 0; i < 16; i++) at[i] = i % back; x = wasm_i8x16_swizzle(x, wasm_v128_load(at)); do { wasm_v128_store(o, x); o += step; } while (o < to); }
		o = to;
	}
}
