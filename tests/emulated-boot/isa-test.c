/* Checks GFNI, AVX-VNNI and VPCLMULQDQ on the CPU it runs on. The expected values come from a bit-by-bit model of the
 * instruction definitions written for this test, from FIPS-197, and from the CPU's own older instructions.
 * isa-test: exit 0 = all right. isa-test absent: every instruction must raise SIGILL. */
#include <immintrin.h>
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef union { uint8_t b[32]; int8_t sb[32]; int16_t w[16]; int32_t d[8]; uint64_t q[4]; __m256i y; __m128i x[2]; } V;
static int bad, good;
static void ok(int c, const char *n) { if (c) good++; else { bad++; printf("FAIL %s\n", n); } }
static uint64_t seed = 88172645463325252ull;
static uint64_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return seed; }
static V rv(void) { V v; for (int i = 0; i < 4; i++) v.q[i] = rnd(); return v; }
/* polynomial product first, then long division by 0x11b */
static uint8_t mul(uint8_t a, uint8_t b) {
    unsigned p = 0;
    for (int i = 0; i < 8; i++) for (int j = 0; j < 8; j++) if ((a >> i & 1) && (b >> j & 1)) p ^= 1u << (i + j);
    for (int i = 14; i >= 8; i--) if (p >> i & 1) p ^= 0x11bu << (i - 8);
    return p;
}
static uint8_t inv(uint8_t a) { for (int i = 1; i < 256; i++) if (mul(a, i) == 1) return i; return 0; }
static uint8_t aff(uint64_t m, uint8_t x, uint8_t imm) {
    uint8_t r = 0;
    for (int i = 0; i < 8; i++) {
        uint8_t row = m >> (8 * (7 - i)); int p = imm >> i & 1;
        for (int k = 0; k < 8; k++) p ^= (row >> k & 1) & (x >> k & 1);
        r |= p << i;
    }
    return r;
}
static int32_t fit(int64_t v, int sat) {
    if (sat && v > 2147483647LL) return 2147483647; if (sat && v < -2147483648LL) return -2147483647 - 1;
    return (int32_t)(uint32_t)(uint64_t)v;
}
static V bus(V d, V u, V s, int sat, int n) {
    V r = d; memset(r.b + 4 * n, 0, 32 - 4 * n);
    for (int i = 0; i < n; i++) { int64_t t = d.d[i]; for (int k = 0; k < 4; k++) t += (int)u.b[4 * i + k] * s.sb[4 * i + k]; r.d[i] = fit(t, sat); }
    return r;
}
static V wss(V d, V a, V b, int sat, int n) {
    V r = d; memset(r.b + 4 * n, 0, 32 - 4 * n);
    for (int i = 0; i < n; i++) { int64_t t = d.d[i]; for (int k = 0; k < 2; k++) t += (int64_t)a.w[2 * i + k] * b.w[2 * i + k]; r.d[i] = fit(t, sat); }
    return r;
}
static sigjmp_buf jb; static void ill(int s) { (void)s; siglongjmp(jb, 1); }
#define ILL(name, ...) do { int hit = sigsetjmp(jb, 1); if (!hit) { __asm__ volatile(__VA_ARGS__ ::: "xmm0", "xmm1", "xmm2"); } ok(hit, "must be refused: " name); } while (0)
#define EQ(a, b) (memcmp((a).b, (b).b, 32) == 0)
int main(int argc, char **argv) {
    signal(SIGILL, ill);
    if (argc > 1 && !strcmp(argv[1], "absent")) {
        ILL("gf2p8mulb", ".byte 0x66,0x0f,0x38,0xcf,0xc1"); ILL("gf2p8affineqb", ".byte 0x66,0x0f,0x3a,0xce,0xc1,0");
        ILL("gf2p8affineinvqb", ".byte 0x66,0x0f,0x3a,0xcf,0xc1,0"); ILL("vpdpbusd", ".byte 0xc4,0xe2,0x71,0x50,0xc2");
        ILL("vpclmulqdq ymm", ".byte 0xc4,0xe3,0x75,0x44,0xc2,0"); goto out;
    }
    ILL("VEX.W1 vpdpbusd", ".byte 0xc4,0xe2,0xf1,0x50,0xc2"); ILL("legacy 0f38 50", ".byte 0x66,0x0f,0x38,0x50,0xc2");
    ILL("VEX.W1 vgf2p8mulb", ".byte 0xc4,0xe2,0xf1,0xcf,0xc2"); ILL("VEX.W0 vgf2p8affineqb", ".byte 0xc4,0xe3,0x71,0xce,0xc2,0");
    ILL("VEX.W0 vgf2p8affineinvqb", ".byte 0xc4,0xe3,0x71,0xcf,0xc2,0"); ILL("no 66 prefix", ".byte 0x0f,0x38,0xcf,0xc1");
    /* FIPS-197 4.2, 4.2.1, and the S-box from the CPU's own AESENCLAST */
    { V a = {{0x57, 0x57, 0x53, 0x57}}, b = {{0x83, 0x13, 0xca, 0x02}}; V r; r.y = _mm256_setzero_si256(); r.x[0] = _mm_gf2p8mul_epi8(a.x[0], b.x[0]);
      ok(r.b[0] == 0xc1 && r.b[1] == 0xfe && r.b[2] == 0x01 && r.b[3] == 0xae, "FIPS-197 products"); }
    { int e1 = 0, e2 = 0; __m128i m = _mm_set1_epi64x(0xF1E3C78F1F3E7CF8ull), id = _mm_set1_epi64x(0x0102040810204080ull);
      for (int i = 0; i < 256; i++) { __m128i x = _mm_set1_epi8(i);
        e1 |= _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_gf2p8affineinv_epi64_epi8(x, m, 0x63), _mm_aesenclast_si128(x, _mm_setzero_si128()))) != 0xffff;
        e2 |= _mm_movemask_epi8(_mm_cmpeq_epi8(_mm_gf2p8affine_epi64_epi8(x, id, 0), x)) != 0xffff; }
      ok(!e1, "affineinv = AES S-box"); ok(!e2, "identity matrix"); }
    int e[24] = {0};
    for (int a = 0; a < 256; a++) for (int b = 0; b < 256; b += 32) { V x, y, r; for (int i = 0; i < 32; i++) x.b[i] = a, y.b[i] = b + i;
        r.y = _mm256_gf2p8mul_epi8(x.y, y.y); for (int i = 0; i < 32; i++) e[0] |= r.b[i] != mul(a, b + i); }
    for (int n = 0; n < 20000; n++) {
        V d = rv(), a = rv(), b = rv(), r, w; if (n % 4 == 0) for (int i = 0; i < 8; i++) d.d[i] = i & 1 ? 2147483000 : -2147483000;
        if (n % 8 == 0) for (int i = 0; i < 32; i++) a.b[i] = 255, b.b[i] = i & 4 ? 0x80 : 0x7f;
        if (n % 8 == 4) for (int i = 0; i < 16; i++) a.w[i] = -32768, b.w[i] = i & 2 ? -32768 : 32767;
        r.y = _mm256_gf2p8affine_epi64_epi8(a.y, b.y, 0xa5); for (int i = 0; i < 32; i++) w.b[i] = aff(b.q[i / 8], a.b[i], 0xa5); e[1] |= !EQ(r, w);
        if (n < 2000) { r.y = _mm256_gf2p8affineinv_epi64_epi8(a.y, b.y, 0x1f); for (int i = 0; i < 32; i++) w.b[i] = aff(b.q[i / 8], inv(a.b[i]), 0x1f); e[2] |= !EQ(r, w); }
#define Y(op) __asm__("%{vex%} " op " %2, %1, %0" : "=x"(r.y) : "x"(a.y), "x"(b.y), "0"(d.y))
#define M(op) __asm__("%{vex%} " op " %2, %1, %0" : "=x"(r.y) : "x"(a.y), "m"(b.y), "0"(d.y))
#define X(op) __asm__("%{vex%} " op " %x2, %x1, %x0" : "=x"(r.y) : "x"(a.y), "x"(b.y), "0"(d.y))
        w = bus(d, a, b, 0, 8); Y("vpdpbusd"); e[3] |= !EQ(r, w); M("vpdpbusd"); e[4] |= !EQ(r, w); w = bus(d, a, b, 0, 4); X("vpdpbusd"); e[5] |= !EQ(r, w);
        w = bus(d, a, b, 1, 8); Y("vpdpbusds"); e[6] |= !EQ(r, w); w = bus(d, a, b, 1, 4); X("vpdpbusds"); e[7] |= !EQ(r, w);
        w = wss(d, a, b, 0, 8); Y("vpdpwssd"); e[8] |= !EQ(r, w); M("vpdpwssd"); e[9] |= !EQ(r, w); w = wss(d, a, b, 0, 4); X("vpdpwssd"); e[10] |= !EQ(r, w);
        w = wss(d, a, b, 1, 8); Y("vpdpwssds"); e[11] |= !EQ(r, w); w = wss(d, a, b, 1, 4); X("vpdpwssds"); e[12] |= !EQ(r, w);
        /* destination = source registers */
        { V t = a; __asm__("%{vex%} vpdpbusd %0, %0, %0" : "+x"(t.y)); w = bus(a, a, a, 0, 8); e[13] |= !EQ(t, w); }
        /* the legacy form keeps the upper half */
        { V t = a; __asm__("gf2p8mulb %x1, %x0" : "+x"(t.y) : "x"(b.y)); for (int i = 0; i < 32; i++) w.b[i] = i < 16 ? mul(a.b[i], b.b[i]) : a.b[i]; e[14] |= !EQ(t, w); }
        { V t; __asm__("vgf2p8mulb %x2, %x1, %x0" : "=x"(t.y) : "x"(a.y), "x"(b.y)); for (int i = 16; i < 32; i++) w.b[i] = 0; e[15] |= !EQ(t, w); }
#define C(i) r.y = _mm256_clmulepi64_epi128(a.y, b.y, i); w.x[0] = _mm_clmulepi64_si128(a.x[0], b.x[0], i); w.x[1] = _mm_clmulepi64_si128(a.x[1], b.x[1], i); e[16] |= !EQ(r, w);
        C(0x00) C(0x01) C(0x10) C(0x11)
        { unsigned long long lo = 0, hi = 0; for (int i = 0; i < 64; i++) if (b.q[2] >> i & 1) { lo ^= a.q[3] << i; if (i) hi ^= a.q[3] >> (64 - i); }
          r.y = _mm256_clmulepi64_epi128(a.y, b.y, 0x01); e[17] |= r.q[2] != lo || r.q[3] != hi; }
    }
    static const char *N[] = {"gf2p8mulb, all pairs", "vgf2p8affineqb", "vgf2p8affineinvqb", "vpdpbusd ymm", "vpdpbusd mem", "vpdpbusd xmm", "vpdpbusds ymm", "vpdpbusds xmm",
        "vpdpwssd ymm", "vpdpwssd mem", "vpdpwssd xmm", "vpdpwssds ymm", "vpdpwssds xmm", "vpdpbusd same register", "gf2p8mulb legacy keeps upper", "vgf2p8mulb xmm clears upper",
        "vpclmulqdq = two pclmulqdq", "vpclmulqdq against long multiplication"};
    for (int i = 0; i < 18; i++) ok(!e[i], N[i]);
out:
    printf("%d right, %d wrong\n", good, bad); return bad != 0;
}
