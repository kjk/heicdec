/* hevc_simd.c -- SSE4.1 and AArch64 NEON acceleration.
 *
 * - IDCT: 4-wide parallel 1D butterflies (lanes = columns/rows)
 */
#include "heic_internal.h"

/* Build with -DHEIC_NO_SIMD to force the scalar fallbacks (debugging, or to
   compare the two paths). */
#if !defined(HEIC_NO_SIMD) && \
    (defined(_M_X64) || defined(__x86_64__) || defined(_M_IX86) || defined(__i386__))
#define HEIC_X86 1
#include <emmintrin.h> /* SSE2 */
#include <tmmintrin.h> /* SSSE3: shuffle_epi8 */
#include <smmintrin.h> /* SSE4.1: mullo/min/max_epi32, packus_epi32 */
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#else
#define HEIC_X86 0
#endif

#if HEIC_NEON
#include <arm_neon.h>
#endif

#if HEIC_X86
static int g_simd;
#endif

void heic_simd_init(void)
{
#if HEIC_X86
    g_simd = 0;
    {
#if defined(_MSC_VER)
        int info[4] = {0, 0, 0, 0};
        __cpuid(info, 1);
        if (info[2] & (1 << 19)) g_simd = 1; /* SSE4.1 */
#elif defined(__GNUC__) || defined(__clang__)
        if (__builtin_cpu_supports("sse4.1")) g_simd = 1;
#else
        g_simd = 1; /* assume SSE4.1 on unknown x86 toolchain */
#endif
    }
#endif
}

#if HEIC_X86
typedef __m128i heic_idct_vec;
#define HEIC_IDCT_SIMD_ENABLED g_simd

static inline __m128i hs_mul(__m128i a, int32_t c)
{
    return _mm_mullo_epi32(a, _mm_set1_epi32(c));
}
static inline __m128i hs_add(__m128i a, __m128i b) { return _mm_add_epi32(a, b); }
static inline __m128i hs_sub(__m128i a, __m128i b) { return _mm_sub_epi32(a, b); }

static inline __m128i hs_clip16_shift(__m128i v, __m128i add, int shift)
{
    __m128i r = _mm_srai_epi32(_mm_add_epi32(v, add), shift);
    r = _mm_min_epi32(r, _mm_set1_epi32(32767));
    r = _mm_max_epi32(r, _mm_set1_epi32(-32768));
    return r;
}

static inline heic_idct_vec hs_splat(int32_t value) { return _mm_set1_epi32(value); }

#elif HEIC_NEON
typedef int32x4_t heic_idct_vec;
#define HEIC_IDCT_SIMD_ENABLED 1

static inline int32x4_t hs_mul(int32x4_t a, int32_t c) { return vmulq_n_s32(a, c); }
static inline int32x4_t hs_add(int32x4_t a, int32x4_t b) { return vaddq_s32(a, b); }
static inline int32x4_t hs_sub(int32x4_t a, int32x4_t b) { return vsubq_s32(a, b); }
static inline int32x4_t hs_splat(int32_t value) { return vdupq_n_s32(value); }

static inline int32x4_t hs_clip16_shift(int32x4_t v, int32x4_t add, int shift)
{
    int32x4_t r = vshlq_s32(vaddq_s32(v, add), vdupq_n_s32(-shift));
    return vmovl_s16(vqmovn_s32(r));
}
#endif

#if HEIC_X86 || HEIC_NEON

/* ---- IDCT8: 4 columns × 2 batches ---- */

static void idct8_1d_x4(const heic_idct_vec s[8], heic_idct_vec d[8], int shift)
{
    heic_idct_vec add = hs_splat(1 << (shift - 1));
    heic_idct_vec o0 = hs_add(hs_add(hs_mul(s[1], 89), hs_mul(s[3], 75)),
                        hs_add(hs_mul(s[5], 50), hs_mul(s[7], 18)));
    heic_idct_vec o1 = hs_add(hs_add(hs_mul(s[1], 75), hs_mul(s[3], -18)),
                        hs_add(hs_mul(s[5], -89), hs_mul(s[7], -50)));
    heic_idct_vec o2 = hs_add(hs_add(hs_mul(s[1], 50), hs_mul(s[3], -89)),
                        hs_add(hs_mul(s[5], 18), hs_mul(s[7], 75)));
    heic_idct_vec o3 = hs_add(hs_add(hs_mul(s[1], 18), hs_mul(s[3], -50)),
                        hs_add(hs_mul(s[5], 75), hs_mul(s[7], -89)));
    heic_idct_vec ee0 = hs_add(hs_mul(s[0], 64), hs_mul(s[4], 64));
    heic_idct_vec ee1 = hs_sub(hs_mul(s[0], 64), hs_mul(s[4], 64));
    heic_idct_vec eo0 = hs_add(hs_mul(s[2], 83), hs_mul(s[6], 36));
    heic_idct_vec eo1 = hs_sub(hs_mul(s[2], 36), hs_mul(s[6], 83));
    heic_idct_vec e0 = hs_add(ee0, eo0), e1 = hs_add(ee1, eo1);
    heic_idct_vec e2 = hs_sub(ee1, eo1), e3 = hs_sub(ee0, eo0);
    d[0] = hs_clip16_shift(hs_add(e0, o0), add, shift);
    d[1] = hs_clip16_shift(hs_add(e1, o1), add, shift);
    d[2] = hs_clip16_shift(hs_add(e2, o2), add, shift);
    d[3] = hs_clip16_shift(hs_add(e3, o3), add, shift);
    d[4] = hs_clip16_shift(hs_sub(e3, o3), add, shift);
    d[5] = hs_clip16_shift(hs_sub(e2, o2), add, shift);
    d[6] = hs_clip16_shift(hs_sub(e1, o1), add, shift);
    d[7] = hs_clip16_shift(hs_sub(e0, o0), add, shift);
}

#if HEIC_X86
static void load4_cols_i16(const int16_t *c, int n, int col, heic_idct_vec *s, int nfreq)
{
    int k;
    for (k = 0; k < nfreq; k++) {
        const int16_t *p = c + k * n + col;
        s[k] = _mm_setr_epi32(p[0], p[1], p[2], p[3]);
    }
}

static void store4_cols_i32(int32_t *tmp, int n, int col, const heic_idct_vec *d, int nfreq)
{
    int k;
    for (k = 0; k < nfreq; k++) {
        int32_t *p = tmp + k * n + col;
        _mm_storeu_si128((heic_idct_vec *)p, d[k]);
    }
}

static void load4_rows_i32(const int32_t *tmp, int n, int row, heic_idct_vec *s, int nfreq)
{
    int k;
    for (k = 0; k < nfreq; k++) {
        s[k] = _mm_setr_epi32(tmp[row * n + k], tmp[(row + 1) * n + k],
                              tmp[(row + 2) * n + k], tmp[(row + 3) * n + k]);
    }
}

static void store4_rows_i16(int16_t *out, int n, int row, const heic_idct_vec *d, int nfreq)
{
    int k, r;
    int32_t lane[4];
    for (k = 0; k < nfreq; k++) {
        _mm_storeu_si128((heic_idct_vec *)lane, d[k]);
        for (r = 0; r < 4; r++)
            out[(row + r) * n + k] = (int16_t)lane[r];
    }
}

#else
static void load4_cols_i16(const int16_t *c, int n, int col, heic_idct_vec *s, int nfreq)
{
    int k;
    for (k = 0; k < nfreq; k++)
        s[k] = vmovl_s16(vld1_s16(c + k * n + col));
}

static void store4_cols_i32(int32_t *tmp, int n, int col, const heic_idct_vec *d, int nfreq)
{
    int k;
    for (k = 0; k < nfreq; k++)
        vst1q_s32(tmp + k * n + col, d[k]);
}

static inline void hs_transpose4(int32x4_t a, int32x4_t b, int32x4_t c, int32x4_t d,
                                 int32x4_t out[4])
{
    int32x4_t ab0 = vzip1q_s32(a, b), ab1 = vzip2q_s32(a, b);
    int32x4_t cd0 = vzip1q_s32(c, d), cd1 = vzip2q_s32(c, d);
    out[0] = vcombine_s32(vget_low_s32(ab0), vget_low_s32(cd0));
    out[1] = vcombine_s32(vget_high_s32(ab0), vget_high_s32(cd0));
    out[2] = vcombine_s32(vget_low_s32(ab1), vget_low_s32(cd1));
    out[3] = vcombine_s32(vget_high_s32(ab1), vget_high_s32(cd1));
}

static void load4_rows_i32(const int32_t *tmp, int n, int row, heic_idct_vec *s, int nfreq)
{
    const int32_t *p = tmp + row * n;
    int k;
    for (k = 0; k < nfreq; k += 4)
        hs_transpose4(vld1q_s32(p + k), vld1q_s32(p + n + k),
                      vld1q_s32(p + 2 * n + k), vld1q_s32(p + 3 * n + k), s + k);
}

static void store4_rows_i16(int16_t *out, int n, int row, const heic_idct_vec *d, int nfreq)
{
    int16_t *p = out + row * n;
    int k, r;
    for (k = 0; k < nfreq; k += 4) {
        int32x4_t rows[4];
        hs_transpose4(d[k], d[k + 1], d[k + 2], d[k + 3], rows);
        for (r = 0; r < 4; r++)
            vst1_s16(p + r * n + k, vmovn_s32(rows[r]));
    }
}
#endif

/* ---- IDCT16 4-wide ---- */

static void idct16_1d_x4(const heic_idct_vec s[16], heic_idct_vec d[16], int shift)
{
    heic_idct_vec add = hs_splat(1 << (shift - 1));
    heic_idct_vec s1 = s[1], s3 = s[3], s5 = s[5], s7 = s[7];
    heic_idct_vec s9 = s[9], s11 = s[11], s13 = s[13], s15 = s[15];
    heic_idct_vec o0, o1, o2, o3, o4, o5, o6, o7;
    heic_idct_vec eo0, eo1, eo2, eo3, eee0, eee1, eeo0, eeo1;
    heic_idct_vec ee0, ee1, ee2, ee3, e0, e1, e2, e3, e4, e5, e6, e7;

#define M4(a, c0, b, c1, c, c2, d, c3)                                         \
    hs_add(hs_add(hs_mul((a), (c0)), hs_mul((b), (c1))),                     \
           hs_add(hs_mul((c), (c2)), hs_mul((d), (c3))))

    o0 = hs_add(M4(s1, 90, s3, 87, s5, 80, s7, 70), M4(s9, 57, s11, 43, s13, 25, s15, 9));
    o1 = hs_add(M4(s1, 87, s3, 57, s5, 9, s7, -43), M4(s9, -80, s11, -90, s13, -70, s15, -25));
    o2 = hs_add(M4(s1, 80, s3, 9, s5, -70, s7, -87), M4(s9, -25, s11, 57, s13, 90, s15, 43));
    o3 = hs_add(M4(s1, 70, s3, -43, s5, -87, s7, 9), M4(s9, 90, s11, 25, s13, -80, s15, -57));
    o4 = hs_add(M4(s1, 57, s3, -80, s5, -25, s7, 90), M4(s9, -9, s11, -87, s13, 43, s15, 70));
    o5 = hs_add(M4(s1, 43, s3, -90, s5, 57, s7, 25), M4(s9, -87, s11, 70, s13, 9, s15, -80));
    o6 = hs_add(M4(s1, 25, s3, -70, s5, 90, s7, -80), M4(s9, 43, s11, 9, s13, -57, s15, 87));
    o7 = hs_add(M4(s1, 9, s3, -25, s5, 43, s7, -57), M4(s9, 70, s11, -80, s13, 87, s15, -90));

    eo0 = M4(s[2], 89, s[6], 75, s[10], 50, s[14], 18);
    eo1 = M4(s[2], 75, s[6], -18, s[10], -89, s[14], -50);
    eo2 = M4(s[2], 50, s[6], -89, s[10], 18, s[14], 75);
    eo3 = M4(s[2], 18, s[6], -50, s[10], 75, s[14], -89);
    eee0 = hs_add(hs_mul(s[0], 64), hs_mul(s[8], 64));
    eee1 = hs_sub(hs_mul(s[0], 64), hs_mul(s[8], 64));
    eeo0 = hs_add(hs_mul(s[4], 83), hs_mul(s[12], 36));
    eeo1 = hs_sub(hs_mul(s[4], 36), hs_mul(s[12], 83));
    ee0 = hs_add(eee0, eeo0);
    ee1 = hs_add(eee1, eeo1);
    ee2 = hs_sub(eee1, eeo1);
    ee3 = hs_sub(eee0, eeo0);
    e0 = hs_add(ee0, eo0);
    e1 = hs_add(ee1, eo1);
    e2 = hs_add(ee2, eo2);
    e3 = hs_add(ee3, eo3);
    e4 = hs_sub(ee3, eo3);
    e5 = hs_sub(ee2, eo2);
    e6 = hs_sub(ee1, eo1);
    e7 = hs_sub(ee0, eo0);
    d[0] = hs_clip16_shift(hs_add(e0, o0), add, shift);
    d[1] = hs_clip16_shift(hs_add(e1, o1), add, shift);
    d[2] = hs_clip16_shift(hs_add(e2, o2), add, shift);
    d[3] = hs_clip16_shift(hs_add(e3, o3), add, shift);
    d[4] = hs_clip16_shift(hs_add(e4, o4), add, shift);
    d[5] = hs_clip16_shift(hs_add(e5, o5), add, shift);
    d[6] = hs_clip16_shift(hs_add(e6, o6), add, shift);
    d[7] = hs_clip16_shift(hs_add(e7, o7), add, shift);
    d[8] = hs_clip16_shift(hs_sub(e7, o7), add, shift);
    d[9] = hs_clip16_shift(hs_sub(e6, o6), add, shift);
    d[10] = hs_clip16_shift(hs_sub(e5, o5), add, shift);
    d[11] = hs_clip16_shift(hs_sub(e4, o4), add, shift);
    d[12] = hs_clip16_shift(hs_sub(e3, o3), add, shift);
    d[13] = hs_clip16_shift(hs_sub(e2, o2), add, shift);
    d[14] = hs_clip16_shift(hs_sub(e1, o1), add, shift);
    d[15] = hs_clip16_shift(hs_sub(e0, o0), add, shift);
#undef M4
}

/* ---- IDCT32 4-wide (hot path for 4:4:4 / large stills) ---- */

static void idct32_1d_x4(const heic_idct_vec s[32], heic_idct_vec d[32], int shift)
{
    heic_idct_vec add = hs_splat(1 << (shift - 1));
    heic_idct_vec s1 = s[1], s3 = s[3], s5 = s[5], s7 = s[7];
    heic_idct_vec s9 = s[9], s11 = s[11], s13 = s[13], s15 = s[15];
    heic_idct_vec s17 = s[17], s19 = s[19], s21 = s[21], s23 = s[23];
    heic_idct_vec s25 = s[25], s27 = s[27], s29 = s[29], s31 = s[31];
    heic_idct_vec o0, o1, o2, o3, o4, o5, o6, o7, o8, o9, o10, o11, o12, o13, o14, o15;
    heic_idct_vec eo0, eo1, eo2, eo3, eo4, eo5, eo6, eo7;
    heic_idct_vec eeo0, eeo1, eeo2, eeo3, eeee0, eeee1, eeeo0, eeeo1;
    heic_idct_vec eee0, eee1, eee2, eee3, ee0, ee1, ee2, ee3, ee4, ee5, ee6, ee7;
    heic_idct_vec e0, e1, e2, e3, e4, e5, e6, e7, e8, e9, e10, e11, e12, e13, e14, e15;

#define A2(a, ca, b, cb) hs_add(hs_mul((a), (ca)), hs_mul((b), (cb)))
#define A4(a, ca, b, cb, c, cc, d, cd)                                         \
    hs_add(A2((a), (ca), (b), (cb)), A2((c), (cc), (d), (cd)))
#define A8(a, ca, b, cb, c, cc, d, cd, e, ce, f, cf, g, cg, h, ch)             \
    hs_add(A4((a), (ca), (b), (cb), (c), (cc), (d), (cd)),                     \
           A4((e), (ce), (f), (cf), (g), (cg), (h), (ch)))

    o0 = A8(s1, 90, s3, 90, s5, 88, s7, 85, s9, 82, s11, 78, s13, 73, s15, 67);
    o0 = hs_add(o0, A8(s17, 61, s19, 54, s21, 46, s23, 38, s25, 31, s27, 22, s29, 13, s31, 4));
    o1 = A8(s1, 90, s3, 82, s5, 67, s7, 46, s9, 22, s11, -4, s13, -31, s15, -54);
    o1 = hs_add(o1, A8(s17, -73, s19, -85, s21, -90, s23, -88, s25, -78, s27, -61, s29, -38, s31, -13));
    o2 = A8(s1, 88, s3, 67, s5, 31, s7, -13, s9, -54, s11, -82, s13, -90, s15, -78);
    o2 = hs_add(o2, A8(s17, -46, s19, -4, s21, 38, s23, 73, s25, 90, s27, 85, s29, 61, s31, 22));
    o3 = A8(s1, 85, s3, 46, s5, -13, s7, -67, s9, -90, s11, -73, s13, -22, s15, 38);
    o3 = hs_add(o3, A8(s17, 82, s19, 88, s21, 54, s23, -4, s25, -61, s27, -90, s29, -78, s31, -31));
    o4 = A8(s1, 82, s3, 22, s5, -54, s7, -90, s9, -61, s11, 13, s13, 78, s15, 85);
    o4 = hs_add(o4, A8(s17, 31, s19, -46, s21, -90, s23, -67, s25, 4, s27, 73, s29, 88, s31, 38));
    o5 = A8(s1, 78, s3, -4, s5, -82, s7, -73, s9, 13, s11, 85, s13, 67, s15, -22);
    o5 = hs_add(o5, A8(s17, -88, s19, -61, s21, 31, s23, 90, s25, 54, s27, -38, s29, -90, s31, -46));
    o6 = A8(s1, 73, s3, -31, s5, -90, s7, -22, s9, 78, s11, 67, s13, -38, s15, -90);
    o6 = hs_add(o6, A8(s17, -13, s19, 82, s21, 61, s23, -46, s25, -88, s27, -4, s29, 85, s31, 54));
    o7 = A8(s1, 67, s3, -54, s5, -78, s7, 38, s9, 85, s11, -22, s13, -90, s15, 4);
    o7 = hs_add(o7, A8(s17, 90, s19, 13, s21, -88, s23, -31, s25, 82, s27, 46, s29, -73, s31, -61));
    o8 = A8(s1, 61, s3, -73, s5, -46, s7, 82, s9, 31, s11, -88, s13, -13, s15, 90);
    o8 = hs_add(o8, A8(s17, -4, s19, -90, s21, 22, s23, 85, s25, -38, s27, -78, s29, 54, s31, 67));
    o9 = A8(s1, 54, s3, -85, s5, -4, s7, 88, s9, -46, s11, -61, s13, 82, s15, 13);
    o9 = hs_add(o9, A8(s17, -90, s19, 38, s21, 67, s23, -78, s25, -22, s27, 90, s29, -31, s31, -73));
    o10 = A8(s1, 46, s3, -90, s5, 38, s7, 54, s9, -90, s11, 31, s13, 61, s15, -88);
    o10 = hs_add(o10, A8(s17, 22, s19, 67, s21, -85, s23, 13, s25, 73, s27, -82, s29, 4, s31, 78));
    o11 = A8(s1, 38, s3, -88, s5, 73, s7, -4, s9, -67, s11, 90, s13, -46, s15, -31);
    o11 = hs_add(o11, A8(s17, 85, s19, -78, s21, 13, s23, 61, s25, -90, s27, 54, s29, 22, s31, -82));
    o12 = A8(s1, 31, s3, -78, s5, 90, s7, -61, s9, 4, s11, 54, s13, -88, s15, 82);
    o12 = hs_add(o12, A8(s17, -38, s19, -22, s21, 73, s23, -90, s25, 67, s27, -13, s29, -46, s31, 85));
    o13 = A8(s1, 22, s3, -61, s5, 85, s7, -90, s9, 73, s11, -38, s13, -4, s15, 46);
    o13 = hs_add(o13, A8(s17, -78, s19, 90, s21, -82, s23, 54, s25, -13, s27, -31, s29, 67, s31, -88));
    o14 = A8(s1, 13, s3, -38, s5, 61, s7, -78, s9, 88, s11, -90, s13, 85, s15, -73);
    o14 = hs_add(o14, A8(s17, 54, s19, -31, s21, 4, s23, 22, s25, -46, s27, 67, s29, -82, s31, 90));
    o15 = A8(s1, 4, s3, -13, s5, 22, s7, -31, s9, 38, s11, -46, s13, 54, s15, -61);
    o15 = hs_add(o15, A8(s17, 67, s19, -73, s21, 78, s23, -82, s25, 85, s27, -88, s29, 90, s31, -90));

    {
        heic_idct_vec s0 = s[0], s2 = s[2], s4 = s[4], s6 = s[6];
        heic_idct_vec s8 = s[8], s10 = s[10], s12 = s[12], s14 = s[14];
        heic_idct_vec s16 = s[16], s18 = s[18], s20 = s[20], s22 = s[22];
        heic_idct_vec s24 = s[24], s26 = s[26], s28 = s[28], s30 = s[30];
        eo0 = A8(s2, 90, s6, 87, s10, 80, s14, 70, s18, 57, s22, 43, s26, 25, s30, 9);
        eo1 = A8(s2, 87, s6, 57, s10, 9, s14, -43, s18, -80, s22, -90, s26, -70, s30, -25);
        eo2 = A8(s2, 80, s6, 9, s10, -70, s14, -87, s18, -25, s22, 57, s26, 90, s30, 43);
        eo3 = A8(s2, 70, s6, -43, s10, -87, s14, 9, s18, 90, s22, 25, s26, -80, s30, -57);
        eo4 = A8(s2, 57, s6, -80, s10, -25, s14, 90, s18, -9, s22, -87, s26, 43, s30, 70);
        eo5 = A8(s2, 43, s6, -90, s10, 57, s14, 25, s18, -87, s22, 70, s26, 9, s30, -80);
        eo6 = A8(s2, 25, s6, -70, s10, 90, s14, -80, s18, 43, s22, 9, s26, -57, s30, 87);
        eo7 = A8(s2, 9, s6, -25, s10, 43, s14, -57, s18, 70, s22, -80, s26, 87, s30, -90);
        eeo0 = A4(s4, 89, s12, 75, s20, 50, s28, 18);
        eeo1 = A4(s4, 75, s12, -18, s20, -89, s28, -50);
        eeo2 = A4(s4, 50, s12, -89, s20, 18, s28, 75);
        eeo3 = A4(s4, 18, s12, -50, s20, 75, s28, -89);
        eeee0 = A2(s0, 64, s16, 64);
        eeee1 = A2(s0, 64, s16, -64);
        eeeo0 = A2(s8, 83, s24, 36);
        eeeo1 = A2(s8, 36, s24, -83);
        eee0 = hs_add(eeee0, eeeo0);
        eee1 = hs_add(eeee1, eeeo1);
        eee2 = hs_sub(eeee1, eeeo1);
        eee3 = hs_sub(eeee0, eeeo0);
        ee0 = hs_add(eee0, eeo0);
        ee1 = hs_add(eee1, eeo1);
        ee2 = hs_add(eee2, eeo2);
        ee3 = hs_add(eee3, eeo3);
        ee4 = hs_sub(eee3, eeo3);
        ee5 = hs_sub(eee2, eeo2);
        ee6 = hs_sub(eee1, eeo1);
        ee7 = hs_sub(eee0, eeo0);
        e0 = hs_add(ee0, eo0);
        e1 = hs_add(ee1, eo1);
        e2 = hs_add(ee2, eo2);
        e3 = hs_add(ee3, eo3);
        e4 = hs_add(ee4, eo4);
        e5 = hs_add(ee5, eo5);
        e6 = hs_add(ee6, eo6);
        e7 = hs_add(ee7, eo7);
        e8 = hs_sub(ee7, eo7);
        e9 = hs_sub(ee6, eo6);
        e10 = hs_sub(ee5, eo5);
        e11 = hs_sub(ee4, eo4);
        e12 = hs_sub(ee3, eo3);
        e13 = hs_sub(ee2, eo2);
        e14 = hs_sub(ee1, eo1);
        e15 = hs_sub(ee0, eo0);
        d[0] = hs_clip16_shift(hs_add(e0, o0), add, shift);
        d[1] = hs_clip16_shift(hs_add(e1, o1), add, shift);
        d[2] = hs_clip16_shift(hs_add(e2, o2), add, shift);
        d[3] = hs_clip16_shift(hs_add(e3, o3), add, shift);
        d[4] = hs_clip16_shift(hs_add(e4, o4), add, shift);
        d[5] = hs_clip16_shift(hs_add(e5, o5), add, shift);
        d[6] = hs_clip16_shift(hs_add(e6, o6), add, shift);
        d[7] = hs_clip16_shift(hs_add(e7, o7), add, shift);
        d[8] = hs_clip16_shift(hs_add(e8, o8), add, shift);
        d[9] = hs_clip16_shift(hs_add(e9, o9), add, shift);
        d[10] = hs_clip16_shift(hs_add(e10, o10), add, shift);
        d[11] = hs_clip16_shift(hs_add(e11, o11), add, shift);
        d[12] = hs_clip16_shift(hs_add(e12, o12), add, shift);
        d[13] = hs_clip16_shift(hs_add(e13, o13), add, shift);
        d[14] = hs_clip16_shift(hs_add(e14, o14), add, shift);
        d[15] = hs_clip16_shift(hs_add(e15, o15), add, shift);
        d[16] = hs_clip16_shift(hs_sub(e15, o15), add, shift);
        d[17] = hs_clip16_shift(hs_sub(e14, o14), add, shift);
        d[18] = hs_clip16_shift(hs_sub(e13, o13), add, shift);
        d[19] = hs_clip16_shift(hs_sub(e12, o12), add, shift);
        d[20] = hs_clip16_shift(hs_sub(e11, o11), add, shift);
        d[21] = hs_clip16_shift(hs_sub(e10, o10), add, shift);
        d[22] = hs_clip16_shift(hs_sub(e9, o9), add, shift);
        d[23] = hs_clip16_shift(hs_sub(e8, o8), add, shift);
        d[24] = hs_clip16_shift(hs_sub(e7, o7), add, shift);
        d[25] = hs_clip16_shift(hs_sub(e6, o6), add, shift);
        d[26] = hs_clip16_shift(hs_sub(e5, o5), add, shift);
        d[27] = hs_clip16_shift(hs_sub(e4, o4), add, shift);
        d[28] = hs_clip16_shift(hs_sub(e3, o3), add, shift);
        d[29] = hs_clip16_shift(hs_sub(e2, o2), add, shift);
        d[30] = hs_clip16_shift(hs_sub(e1, o1), add, shift);
        d[31] = hs_clip16_shift(hs_sub(e0, o0), add, shift);
    }
#undef A8
#undef A4
#undef A2
}

static int only_dc_n(const int16_t *c, int n)
{
    int i, nn = n * n;
#if HEIC_NEON
    if (vget_lane_u64(vreinterpret_u64_s16(vset_lane_s16(0, vld1_s16(c), 0)), 0))
        return 0;
    for (i = 4; i < nn; i += 4)
        if (vget_lane_u64(vreinterpret_u64_s16(vld1_s16(c + i)), 0)) return 0;
#else
    for (i = 1; i < nn; i++)
        if (c[i]) return 0;
#endif
    return 1;
}

static void dc_fill_n(int16_t *out, int n, int16_t dc, int bit_depth)
{
    int shift1 = 7, shift2 = 20 - bit_depth;
    int32_t add1 = 1 << (shift1 - 1), add2 = 1 << (shift2 - 1);
    int32_t v1 = (64 * (int32_t)dc + add1) >> shift1;
    int16_t v;
    int i, nn = n * n;
    if (v1 < -32768) v1 = -32768;
    if (v1 > 32767) v1 = 32767;
    v1 = (64 * v1 + add2) >> shift2;
    if (v1 < -32768) v1 = -32768;
    if (v1 > 32767) v1 = 32767;
    v = (int16_t)v1;
    for (i = 0; i < nn; i++) out[i] = v;
}

/* True if columns [col, col+3] are all zero across nfreq rows. */
static int col4_group_zero(const int16_t *c, int n, int col, int nfreq)
{
    int k;
    for (k = 0; k < nfreq; k++) {
        const int16_t *p = c + k * n + col;
#if HEIC_NEON
        if (vget_lane_u64(vreinterpret_u64_s16(vld1_s16(p)), 0)) return 0;
#else
        if (p[0] | p[1] | p[2] | p[3]) return 0;
#endif
    }
    return 1;
}

int heic_simd_idct8(const int16_t *coeffs, int16_t *output, int bit_depth)
{
    int shift1 = 7, shift2 = 20 - bit_depth;
    int32_t tmp[64];
    int col, row;
    heic_idct_vec s[8], d[8];
    if (!HEIC_IDCT_SIMD_ENABLED) return 0;
    if (only_dc_n(coeffs, 8)) {
        dc_fill_n(output, 8, coeffs[0], bit_depth);
        return 1;
    }
    memset(tmp, 0, sizeof(tmp));
    for (col = 0; col < 8; col += 4) {
        if (col4_group_zero(coeffs, 8, col, 8)) continue;
        load4_cols_i16(coeffs, 8, col, s, 8);
        idct8_1d_x4(s, d, shift1);
        store4_cols_i32(tmp, 8, col, d, 8);
    }
    for (row = 0; row < 8; row += 4) {
        load4_rows_i32(tmp, 8, row, s, 8);
        idct8_1d_x4(s, d, shift2);
        store4_rows_i16(output, 8, row, d, 8);
    }
    return 1;
}

int heic_simd_idct16(const int16_t *coeffs, int16_t *output, int bit_depth)
{
    int shift1 = 7, shift2 = 20 - bit_depth;
    int32_t *tmp = heic_idct_scratch_buf();
    int col, row;
    heic_idct_vec s[16], d[16];
    if (!HEIC_IDCT_SIMD_ENABLED) return 0;
    if (only_dc_n(coeffs, 16)) {
        dc_fill_n(output, 16, coeffs[0], bit_depth);
        return 1;
    }
    memset(tmp, 0, 256 * sizeof(int32_t));
    for (col = 0; col < 16; col += 4) {
        if (col4_group_zero(coeffs, 16, col, 16)) continue;
        load4_cols_i16(coeffs, 16, col, s, 16);
        idct16_1d_x4(s, d, shift1);
        store4_cols_i32(tmp, 16, col, d, 16);
    }
    for (row = 0; row < 16; row += 4) {
        load4_rows_i32(tmp, 16, row, s, 16);
        idct16_1d_x4(s, d, shift2);
        store4_rows_i16(output, 16, row, d, 16);
    }
    return 1;
}

int heic_simd_idct32(const int16_t *coeffs, int16_t *output, int bit_depth)
{
    int shift1 = 7, shift2 = 20 - bit_depth;
    int32_t *tmp = heic_idct_scratch_buf();
    int col, row;
    heic_idct_vec s[32], d[32];
    if (!HEIC_IDCT_SIMD_ENABLED) return 0;
    if (only_dc_n(coeffs, 32)) {
        dc_fill_n(output, 32, coeffs[0], bit_depth);
        return 1;
    }
    memset(tmp, 0, 1024 * sizeof(int32_t));
    for (col = 0; col < 32; col += 4) {
        if (col4_group_zero(coeffs, 32, col, 32)) continue;
        load4_cols_i16(coeffs, 32, col, s, 32);
        idct32_1d_x4(s, d, shift1);
        store4_cols_i32(tmp, 32, col, d, 32);
    }
    for (row = 0; row < 32; row += 4) {
        load4_rows_i32(tmp, 32, row, s, 32);
        idct32_1d_x4(s, d, shift2);
        store4_rows_i16(output, 32, row, d, 32);
    }
    return 1;
}

static void ycc_rgb_tail(const uint16_t *yp, const uint16_t *cbp,
                        const uint16_t *crp, uint8_t *row, int x0, int w,
                        int subsampled, int phase, int full, const int32_t yv[256],
                        const int32_t cr_r[256], const int32_t cb_g[256],
                        const int32_t cr_g[256], const int32_t cb_b[256])
{
    int x;
    for (x = x0; x < w; x++) {
        int cx = subsampled ? (phase + x) >> 1 : x;
        int Y = (int)yp[x] & 255, Cb = (int)cbp[cx] & 255, Cr = (int)crp[cx] & 255;
        int rr, gg, bb;
        if (full) {
            rr = yv[Y] + ((cr_r[Cr] + 128) >> 8);
            gg = yv[Y] + ((cb_g[Cb] + cr_g[Cr] + 128) >> 8);
            bb = yv[Y] + ((cb_b[Cb] + 128) >> 8);
        } else {
            rr = (yv[Y] + cr_r[Cr] + 4096) >> 13;
            gg = (yv[Y] + cb_g[Cb] + cr_g[Cr] + 4096) >> 13;
            bb = (yv[Y] + cb_b[Cb] + 4096) >> 13;
        }
        if (rr < 0) rr = 0;
        else if (rr > 255) rr = 255;
        if (gg < 0) gg = 0;
        else if (gg > 255) gg = 255;
        if (bb < 0) bb = 0;
        else if (bb > 255) bb = 255;
        row[x * 3 + 0] = (uint8_t)rr;
        row[x * 3 + 1] = (uint8_t)gg;
        row[x * 3 + 2] = (uint8_t)bb;
    }
}

#endif

#if HEIC_X86

/* residual: plane[i] = clip(plane[i] + res[i], 0, max_val) */
int heic_simd_add_residual(uint16_t *plane, int stride, int x0, int y0,
                           const int16_t *residual, int size, int max_val)
{
    int py, px;
    __m128i vzero;
    if (!g_simd) return 0;
    if (max_val > 65535) return 0;
    vzero = _mm_setzero_si128();
    for (py = 0; py < size; py++) {
        uint16_t *dst = plane + (y0 + py) * stride + x0;
        const int16_t *src = residual + py * size;
        px = 0;
        for (; px + 8 <= size; px += 8) {
            __m128i d = _mm_loadu_si128((const __m128i *)(dst + px));
            __m128i r = _mm_loadu_si128((const __m128i *)(src + px));
            /* Promote to 32-bit, add, clamp, pack. */
            __m128i d_lo = _mm_unpacklo_epi16(d, vzero);
            __m128i d_hi = _mm_unpackhi_epi16(d, vzero);
            __m128i r_lo = _mm_cvtepi16_epi32(r);
            __m128i r_hi = _mm_cvtepi16_epi32(_mm_srli_si128(r, 8));
            __m128i s_lo = _mm_add_epi32(d_lo, r_lo);
            __m128i s_hi = _mm_add_epi32(d_hi, r_hi);
            s_lo = _mm_max_epi32(s_lo, _mm_setzero_si128());
            s_hi = _mm_max_epi32(s_hi, _mm_setzero_si128());
            s_lo = _mm_min_epi32(s_lo, _mm_set1_epi32(max_val));
            s_hi = _mm_min_epi32(s_hi, _mm_set1_epi32(max_val));
            _mm_storeu_si128((__m128i *)(dst + px), _mm_packus_epi32(s_lo, s_hi));
        }
        for (; px < size; px++) {
            int32_t v = (int32_t)dst[px] + (int32_t)src[px];
            if (v < 0) v = 0;
            else if (v > max_val) v = max_val;
            dst[px] = (uint16_t)v;
        }
    }
    return 1;
}

/* Clamp four epi32 lanes to 0..255. */
static inline __m128i clamp_u8_epi32(__m128i v)
{
    v = _mm_max_epi32(v, _mm_setzero_si128());
    v = _mm_min_epi32(v, _mm_set1_epi32(255));
    return v;
}

/* Pack 4 R, 4 G, 4 B (epi32 0..255) into 12 RGB bytes at dst via SSSE3. */
static inline void store_rgb4(__m128i r, __m128i g, __m128i b, uint8_t *dst)
{
    __m128i r8 = _mm_packus_epi16(_mm_packus_epi32(r, r), _mm_setzero_si128());
    __m128i g8 = _mm_packus_epi16(_mm_packus_epi32(g, g), _mm_setzero_si128());
    __m128i b8 = _mm_packus_epi16(_mm_packus_epi32(b, b), _mm_setzero_si128());
    /* Concatenate rrrr|gggg|bbbb into one register, then shuffle to RGBRGB... */
    __m128i rgb = _mm_set_epi32(0, _mm_cvtsi128_si32(b8), _mm_cvtsi128_si32(g8),
                                _mm_cvtsi128_si32(r8));
    static const char k_shuf[16] = {0, 4, 8, 1, 5, 9, 2, 6, 10, 3, 7, 11, -1, -1, -1, -1};
    __m128i out = _mm_shuffle_epi8(rgb, _mm_loadu_si128((const __m128i *)k_shuf));
    _mm_storel_epi64((__m128i *)dst, out);
    {
        unsigned t = (unsigned)_mm_extract_epi32(out, 2);
        dst[8] = (uint8_t)t;
        dst[9] = (uint8_t)(t >> 8);
        dst[10] = (uint8_t)(t >> 16);
        dst[11] = (uint8_t)(t >> 24);
    }
}

int heic_simd_ycc_444_row(const uint16_t *yp, const uint16_t *cbp, const uint16_t *crp,
                          uint8_t *row, int w, int full, const int32_t yv[256],
                          const int32_t cr_r[256], const int32_t cb_g[256],
                          const int32_t cr_g[256], const int32_t cb_b[256])
{
    int x;
    if (!g_simd || w < 4) return 0;
    if (full) {
        __m128i round = _mm_set1_epi32(128);
        __m128i mask = _mm_set1_epi16(255);
        __m128i center = _mm_set1_epi32(128);
        __m128i k_cr_r = _mm_set1_epi32(cr_r[129]);
        __m128i k_cb_g = _mm_set1_epi32(cb_g[129]);
        __m128i k_cr_g = _mm_set1_epi32(cr_g[129]);
        __m128i k_cb_b = _mm_set1_epi32(cb_b[129]);
        for (x = 0; x + 4 <= w; x += 4) {
            __m128i Y = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp + x)), mask));
            __m128i Cb = _mm_sub_epi32(
                _mm_cvtepu16_epi32(
                    _mm_and_si128(_mm_loadl_epi64((const __m128i *)(cbp + x)), mask)),
                center);
            __m128i Cr = _mm_sub_epi32(
                _mm_cvtepu16_epi32(
                    _mm_and_si128(_mm_loadl_epi64((const __m128i *)(crp + x)), mask)),
                center);
            __m128i CrR = _mm_mullo_epi32(Cr, k_cr_r);
            __m128i CbG = _mm_mullo_epi32(Cb, k_cb_g);
            __m128i CrG = _mm_mullo_epi32(Cr, k_cr_g);
            __m128i CbB = _mm_mullo_epi32(Cb, k_cb_b);
            __m128i rr = clamp_u8_epi32(
                _mm_add_epi32(Y, _mm_srai_epi32(_mm_add_epi32(CrR, round), 8)));
            __m128i gg = clamp_u8_epi32(_mm_add_epi32(
                Y, _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(CbG, CrG), round), 8)));
            __m128i bb = clamp_u8_epi32(
                _mm_add_epi32(Y, _mm_srai_epi32(_mm_add_epi32(CbB, round), 8)));
            store_rgb4(rr, gg, bb, row + x * 3);
        }
    } else {
        /* Limited: clamp Y/C then fixed-point multiplies (no LUT gathers).
         * yv[17]==9576; cr_r[129]==coeff*(129-128) matches limited scales. */
        __m128i round = _mm_set1_epi32(4096);
        __m128i mask = _mm_set1_epi16(255);
        __m128i y_lo = _mm_set1_epi32(16), y_hi = _mm_set1_epi32(235);
        __m128i c_lo = _mm_set1_epi32(16), c_hi = _mm_set1_epi32(240);
        __m128i center = _mm_set1_epi32(128);
        __m128i k_y = _mm_set1_epi32(yv[17] ? yv[17] : 9576);
        __m128i k_cr_r = _mm_set1_epi32(cr_r[129]);
        __m128i k_cb_g = _mm_set1_epi32(cb_g[129]);
        __m128i k_cr_g = _mm_set1_epi32(cr_g[129]);
        __m128i k_cb_b = _mm_set1_epi32(cb_b[129]);
        for (x = 0; x + 4 <= w; x += 4) {
            __m128i Y = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp + x)), mask));
            __m128i Cb = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(cbp + x)), mask));
            __m128i Cr = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(crp + x)), mask));
            __m128i Yv, Cbz, Crz, CrR, CbG, CrG, CbB, rr, gg, bb;
            Y = _mm_min_epi32(_mm_max_epi32(Y, y_lo), y_hi);
            Cb = _mm_min_epi32(_mm_max_epi32(Cb, c_lo), c_hi);
            Cr = _mm_min_epi32(_mm_max_epi32(Cr, c_lo), c_hi);
            Yv = _mm_mullo_epi32(_mm_sub_epi32(Y, y_lo), k_y);
            Cbz = _mm_sub_epi32(Cb, center);
            Crz = _mm_sub_epi32(Cr, center);
            CrR = _mm_mullo_epi32(Crz, k_cr_r);
            CbG = _mm_mullo_epi32(Cbz, k_cb_g);
            CrG = _mm_mullo_epi32(Crz, k_cr_g);
            CbB = _mm_mullo_epi32(Cbz, k_cb_b);
            rr = clamp_u8_epi32(
                _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(Yv, CrR), round), 13));
            gg = clamp_u8_epi32(_mm_srai_epi32(
                _mm_add_epi32(_mm_add_epi32(_mm_add_epi32(Yv, CbG), CrG), round), 13));
            bb = clamp_u8_epi32(
                _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(Yv, CbB), round), 13));
            store_rgb4(rr, gg, bb, row + x * 3);
        }
    }
    /* Tail */
    for (; x < w; x++) {
        int Y = (int)yp[x] & 255, Cb = (int)cbp[x] & 255, Cr = (int)crp[x] & 255;
        int rr, gg, bb;
        if (full) {
            rr = yv[Y] + ((cr_r[Cr] + 128) >> 8);
            gg = yv[Y] + ((cb_g[Cb] + cr_g[Cr] + 128) >> 8);
            bb = yv[Y] + ((cb_b[Cb] + 128) >> 8);
        } else {
            rr = (yv[Y] + cr_r[Cr] + 4096) >> 13;
            gg = (yv[Y] + cb_g[Cb] + cr_g[Cr] + 4096) >> 13;
            bb = (yv[Y] + cb_b[Cb] + 4096) >> 13;
        }
        if (rr < 0) rr = 0;
        else if (rr > 255) rr = 255;
        if (gg < 0) gg = 0;
        else if (gg > 255) gg = 255;
        if (bb < 0) bb = 0;
        else if (bb > 255) bb = 255;
        row[x * 3 + 0] = (uint8_t)rr;
        row[x * 3 + 1] = (uint8_t)gg;
        row[x * 3 + 2] = (uint8_t)bb;
    }
    return 1;
}

/* Expand 2 or 3 subsampled chroma samples into 4 epi32 lanes with 4:2:0 phase. */
static inline __m128i chroma420_epi32(const uint16_t *p, int phase)
{
    int a = (int)(p[0] & 255), b = (int)(p[1] & 255);
    /* p[2] only exists for the odd phase; at phase 0 it can be one sample
       past the end of the chroma plane. */
    if (phase)
        return _mm_setr_epi32(a, b, b, (int)(p[2] & 255));
    return _mm_setr_epi32(a, a, b, b);
}

static inline __m128i chroma420_centered(const uint16_t *p, int phase)
{
    return _mm_sub_epi32(chroma420_epi32(p, phase), _mm_set1_epi32(128));
}

/* Limited-range clamp of 4:2:0 chroma then (C-128). */
static inline __m128i chroma420_limited_z(const uint16_t *p, int phase)
{
    __m128i v = chroma420_epi32(p, phase);
    v = _mm_min_epi32(_mm_max_epi32(v, _mm_set1_epi32(16)), _mm_set1_epi32(240));
    return _mm_sub_epi32(v, _mm_set1_epi32(128));
}

int heic_simd_ycc_420_row(const uint16_t *yp, const uint16_t *cbp, const uint16_t *crp,
                          uint8_t *row, int w, int phase, int full,
                          const int32_t yv[256], const int32_t cr_r[256],
                          const int32_t cb_g[256], const int32_t cr_g[256],
                          const int32_t cb_b[256])
{
    int x;
    if (!g_simd || w < 4) return 0;
    if (full) {
        /* Direct fixed-point like 4:4:4 full path — avoid 5 scalar LUT gathers. */
        __m128i round = _mm_set1_epi32(128);
        __m128i mask = _mm_set1_epi16(255);
        __m128i k_cr_r = _mm_set1_epi32(cr_r[129]); /* coeff * 1 */
        __m128i k_cb_g = _mm_set1_epi32(cb_g[129]);
        __m128i k_cr_g = _mm_set1_epi32(cr_g[129]);
        __m128i k_cb_b = _mm_set1_epi32(cb_b[129]);
        for (x = 0; x + 4 <= w; x += 4) {
            const uint16_t *cb = cbp + ((phase + x) >> 1);
            const uint16_t *cr = crp + ((phase + x) >> 1);
            __m128i Y = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp + x)), mask));
            __m128i Cb = chroma420_centered(cb, phase);
            __m128i Cr = chroma420_centered(cr, phase);
            __m128i CrR = _mm_mullo_epi32(Cr, k_cr_r);
            __m128i CbG = _mm_mullo_epi32(Cb, k_cb_g);
            __m128i CrG = _mm_mullo_epi32(Cr, k_cr_g);
            __m128i CbB = _mm_mullo_epi32(Cb, k_cb_b);
            __m128i rr = clamp_u8_epi32(
                _mm_add_epi32(Y, _mm_srai_epi32(_mm_add_epi32(CrR, round), 8)));
            __m128i gg = clamp_u8_epi32(_mm_add_epi32(
                Y, _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(CbG, CrG), round), 8)));
            __m128i bb = clamp_u8_epi32(
                _mm_add_epi32(Y, _mm_srai_epi32(_mm_add_epi32(CbB, round), 8)));
            store_rgb4(rr, gg, bb, row + x * 3);
        }
    } else {
        /* Limited-range: clamp + multiplies (same scales as LUT at index 129/17). */
        __m128i round = _mm_set1_epi32(4096);
        __m128i mask = _mm_set1_epi16(255);
        __m128i y_lo = _mm_set1_epi32(16), y_hi = _mm_set1_epi32(235);
        __m128i k_y = _mm_set1_epi32(yv[17] ? yv[17] : 9576);
        __m128i k_cr_r = _mm_set1_epi32(cr_r[129]);
        __m128i k_cb_g = _mm_set1_epi32(cb_g[129]);
        __m128i k_cr_g = _mm_set1_epi32(cr_g[129]);
        __m128i k_cb_b = _mm_set1_epi32(cb_b[129]);
        for (x = 0; x + 4 <= w; x += 4) {
            const uint16_t *cb = cbp + ((phase + x) >> 1);
            const uint16_t *cr = crp + ((phase + x) >> 1);
            __m128i Y = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp + x)), mask));
            __m128i Cbz = chroma420_limited_z(cb, phase);
            __m128i Crz = chroma420_limited_z(cr, phase);
            __m128i Yv, CrR, CbG, CrG, CbB, rr, gg, bb;
            Y = _mm_min_epi32(_mm_max_epi32(Y, y_lo), y_hi);
            Yv = _mm_mullo_epi32(_mm_sub_epi32(Y, y_lo), k_y);
            CrR = _mm_mullo_epi32(Crz, k_cr_r);
            CbG = _mm_mullo_epi32(Cbz, k_cb_g);
            CrG = _mm_mullo_epi32(Crz, k_cr_g);
            CbB = _mm_mullo_epi32(Cbz, k_cb_b);
            rr = clamp_u8_epi32(
                _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(Yv, CrR), round), 13));
            gg = clamp_u8_epi32(_mm_srai_epi32(
                _mm_add_epi32(_mm_add_epi32(_mm_add_epi32(Yv, CbG), CrG), round), 13));
            bb = clamp_u8_epi32(
                _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(Yv, CbB), round), 13));
            store_rgb4(rr, gg, bb, row + x * 3);
        }
    }
    ycc_rgb_tail(yp, cbp, crp, row, x, w, 1, phase, full, yv, cr_r, cb_g, cr_g, cb_b);
    return 1;
}

/* Two luma rows sharing one 4:2:0 chroma line — reuses chroma multiplies. */
int heic_simd_ycc_420_2rows(const uint16_t *yp0, const uint16_t *yp1,
                            const uint16_t *cbp, const uint16_t *crp,
                            uint8_t *row0, uint8_t *row1, int w, int phase,
                            int full, const int32_t yv[256],
                            const int32_t cr_r[256], const int32_t cb_g[256],
                            const int32_t cr_g[256], const int32_t cb_b[256])
{
    int x;
    if (!g_simd || w < 4 || !yp1 || !row1) return 0;
    if (full) {
        __m128i round = _mm_set1_epi32(128);
        __m128i mask = _mm_set1_epi16(255);
        __m128i k_cr_r = _mm_set1_epi32(cr_r[129]);
        __m128i k_cb_g = _mm_set1_epi32(cb_g[129]);
        __m128i k_cr_g = _mm_set1_epi32(cr_g[129]);
        __m128i k_cb_b = _mm_set1_epi32(cb_b[129]);
        for (x = 0; x + 4 <= w; x += 4) {
            const uint16_t *cb = cbp + ((phase + x) >> 1);
            const uint16_t *cr = crp + ((phase + x) >> 1);
            __m128i Y0 = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp0 + x)), mask));
            __m128i Y1 = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp1 + x)), mask));
            __m128i Cb = chroma420_centered(cb, phase);
            __m128i Cr = chroma420_centered(cr, phase);
            __m128i CrR = _mm_mullo_epi32(Cr, k_cr_r);
            __m128i CbG = _mm_mullo_epi32(Cb, k_cb_g);
            __m128i CrG = _mm_mullo_epi32(Cr, k_cr_g);
            __m128i CbB = _mm_mullo_epi32(Cb, k_cb_b);
            __m128i dR = _mm_srai_epi32(_mm_add_epi32(CrR, round), 8);
            __m128i dG =
                _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(CbG, CrG), round), 8);
            __m128i dB = _mm_srai_epi32(_mm_add_epi32(CbB, round), 8);
            store_rgb4(clamp_u8_epi32(_mm_add_epi32(Y0, dR)),
                       clamp_u8_epi32(_mm_add_epi32(Y0, dG)),
                       clamp_u8_epi32(_mm_add_epi32(Y0, dB)), row0 + x * 3);
            store_rgb4(clamp_u8_epi32(_mm_add_epi32(Y1, dR)),
                       clamp_u8_epi32(_mm_add_epi32(Y1, dG)),
                       clamp_u8_epi32(_mm_add_epi32(Y1, dB)), row1 + x * 3);
        }
    } else {
        __m128i round = _mm_set1_epi32(4096);
        __m128i mask = _mm_set1_epi16(255);
        __m128i y_lo = _mm_set1_epi32(16), y_hi = _mm_set1_epi32(235);
        __m128i k_y = _mm_set1_epi32(yv[17] ? yv[17] : 9576);
        __m128i k_cr_r = _mm_set1_epi32(cr_r[129]);
        __m128i k_cb_g = _mm_set1_epi32(cb_g[129]);
        __m128i k_cr_g = _mm_set1_epi32(cr_g[129]);
        __m128i k_cb_b = _mm_set1_epi32(cb_b[129]);
        for (x = 0; x + 4 <= w; x += 4) {
            const uint16_t *cb = cbp + ((phase + x) >> 1);
            const uint16_t *cr = crp + ((phase + x) >> 1);
            __m128i Y0 = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp0 + x)), mask));
            __m128i Y1 = _mm_cvtepu16_epi32(
                _mm_and_si128(_mm_loadl_epi64((const __m128i *)(yp1 + x)), mask));
            __m128i Cbz = chroma420_limited_z(cb, phase);
            __m128i Crz = chroma420_limited_z(cr, phase);
            __m128i CrR = _mm_mullo_epi32(Crz, k_cr_r);
            __m128i CbG = _mm_mullo_epi32(Cbz, k_cb_g);
            __m128i CrG = _mm_mullo_epi32(Crz, k_cr_g);
            __m128i CbB = _mm_mullo_epi32(Cbz, k_cb_b);
            __m128i dR = _mm_add_epi32(CrR, round);
            __m128i dG = _mm_add_epi32(_mm_add_epi32(CbG, CrG), round);
            __m128i dB = _mm_add_epi32(CbB, round);
            __m128i Yv0, Yv1;
            Y0 = _mm_min_epi32(_mm_max_epi32(Y0, y_lo), y_hi);
            Y1 = _mm_min_epi32(_mm_max_epi32(Y1, y_lo), y_hi);
            Yv0 = _mm_mullo_epi32(_mm_sub_epi32(Y0, y_lo), k_y);
            Yv1 = _mm_mullo_epi32(_mm_sub_epi32(Y1, y_lo), k_y);
            store_rgb4(clamp_u8_epi32(_mm_srai_epi32(_mm_add_epi32(Yv0, dR), 13)),
                       clamp_u8_epi32(_mm_srai_epi32(_mm_add_epi32(Yv0, dG), 13)),
                       clamp_u8_epi32(_mm_srai_epi32(_mm_add_epi32(Yv0, dB), 13)),
                       row0 + x * 3);
            store_rgb4(clamp_u8_epi32(_mm_srai_epi32(_mm_add_epi32(Yv1, dR), 13)),
                       clamp_u8_epi32(_mm_srai_epi32(_mm_add_epi32(Yv1, dG), 13)),
                       clamp_u8_epi32(_mm_srai_epi32(_mm_add_epi32(Yv1, dB), 13)),
                       row1 + x * 3);
        }
    }
    ycc_rgb_tail(yp0, cbp, crp, row0, x, w, 1, phase, full, yv, cr_r, cb_g, cr_g, cb_b);
    ycc_rgb_tail(yp1, cbp, crp, row1, x, w, 1, phase, full, yv, cr_r, cb_g, cr_g, cb_b);
    return 1;
}

/* Chroma weak filter on 4 samples along an edge.
 * base_q0 = address of first q0 sample; next samples are +across (1 for horiz
 * edge along x, or stride for vert edge along y). p1,p0,q0,q1 are at
 * base-2*across_step, base-across_step, base, base+across_step where
 * across_step is 1 for vertical edges (samples side-by-side) and stride for
 * horizontal edges. */
int heic_simd_chroma_edge4(uint16_t *plane, int stride, size_t base_q0, int across,
                           int tc, int max_val, int along_is_stride)
{
    size_t along = along_is_stride ? (size_t)stride : 1;
    size_t ac = (size_t)across;
    __m128i p1, p0, q0, q1, delta, p0n, q0n, vtc, vmtc, vmax;
    size_t b0, b1, b2, b3;
    if (!g_simd || tc <= 0) return 0;
    b0 = base_q0;
    b1 = base_q0 + along;
    b2 = base_q0 + 2 * along;
    b3 = base_q0 + 3 * along;
    /* Load p1,p0,q0,q1 for 4 edge samples. */
    p1 = _mm_setr_epi32(plane[b0 - 2 * ac], plane[b1 - 2 * ac], plane[b2 - 2 * ac],
                        plane[b3 - 2 * ac]);
    p0 = _mm_setr_epi32(plane[b0 - ac], plane[b1 - ac], plane[b2 - ac], plane[b3 - ac]);
    q0 = _mm_setr_epi32(plane[b0], plane[b1], plane[b2], plane[b3]);
    q1 = _mm_setr_epi32(plane[b0 + ac], plane[b1 + ac], plane[b2 + ac], plane[b3 + ac]);
    /* delta = ((q0 - p0)*4 + p1 - q1 + 4) >> 3 */
    delta = _mm_sub_epi32(q0, p0);
    delta = _mm_slli_epi32(delta, 2);
    delta = _mm_add_epi32(delta, p1);
    delta = _mm_sub_epi32(delta, q1);
    delta = _mm_add_epi32(delta, _mm_set1_epi32(4));
    delta = _mm_srai_epi32(delta, 3);
    vtc = _mm_set1_epi32(tc);
    vmtc = _mm_set1_epi32(-tc);
    delta = _mm_min_epi32(delta, vtc);
    delta = _mm_max_epi32(delta, vmtc);
    vmax = _mm_set1_epi32(max_val);
    p0n = _mm_add_epi32(p0, delta);
    q0n = _mm_sub_epi32(q0, delta);
    p0n = _mm_max_epi32(p0n, _mm_setzero_si128());
    q0n = _mm_max_epi32(q0n, _mm_setzero_si128());
    p0n = _mm_min_epi32(p0n, vmax);
    q0n = _mm_min_epi32(q0n, vmax);
    {
        int32_t pn[4], qn[4];
        _mm_storeu_si128((__m128i *)pn, p0n);
        _mm_storeu_si128((__m128i *)qn, q0n);
        plane[b0 - ac] = (uint16_t)pn[0];
        plane[b1 - ac] = (uint16_t)pn[1];
        plane[b2 - ac] = (uint16_t)pn[2];
        plane[b3 - ac] = (uint16_t)pn[3];
        plane[b0] = (uint16_t)qn[0];
        plane[b1] = (uint16_t)qn[1];
        plane[b2] = (uint16_t)qn[2];
        plane[b3] = (uint16_t)qn[3];
    }
    return 1;
}

static inline __m128i load4_along(const uint16_t *plane, size_t base, size_t along)
{
    return _mm_setr_epi32(plane[base], plane[base + along], plane[base + 2 * along],
                          plane[base + 3 * along]);
}

static inline void store4_along(uint16_t *plane, size_t base, size_t along, __m128i v)
{
    int32_t t[4];
    _mm_storeu_si128((__m128i *)t, v);
    plane[base] = (uint16_t)t[0];
    plane[base + along] = (uint16_t)t[1];
    plane[base + 2 * along] = (uint16_t)t[2];
    plane[base + 3 * along] = (uint16_t)t[3];
}

static inline __m128i clamp_i32(__m128i v, int lo, int hi)
{
    v = _mm_max_epi32(v, _mm_set1_epi32(lo));
    v = _mm_min_epi32(v, _mm_set1_epi32(hi));
    return v;
}

int heic_simd_luma_filter4(uint16_t *plane, size_t base_p, size_t base_q,
                           size_t step_along, size_t step_across, int strong, int d_ep,
                           int d_eq, int tc, int max_val)
{
    __m128i p0, p1, p2, p3, q0, q1, q2, q3;
    if (!g_simd || tc <= 0) return 0;
    p0 = load4_along(plane, base_p, step_along);
    p1 = load4_along(plane, base_p - step_across, step_along);
    p2 = load4_along(plane, base_p - 2 * step_across, step_along);
    q0 = load4_along(plane, base_q, step_along);
    q1 = load4_along(plane, base_q + step_across, step_along);
    q2 = load4_along(plane, base_q + 2 * step_across, step_along);

    if (strong) {
        int tc2 = 2 * tc;
        __m128i four = _mm_set1_epi32(4);
        __m128i two = _mm_set1_epi32(2);
        __m128i p0f, p1f, p2f, q0f, q1f, q2f;
        p3 = load4_along(plane, base_p - 3 * step_across, step_along);
        q3 = load4_along(plane, base_q + 3 * step_across, step_along);
        /* p0' = (p2 + 2*p1 + 2*p0 + 2*q0 + q1 + 4) >> 3 */
        p0f = _mm_add_epi32(p2, _mm_slli_epi32(p1, 1));
        p0f = _mm_add_epi32(p0f, _mm_slli_epi32(p0, 1));
        p0f = _mm_add_epi32(p0f, _mm_slli_epi32(q0, 1));
        p0f = _mm_add_epi32(p0f, q1);
        p0f = _mm_srai_epi32(_mm_add_epi32(p0f, four), 3);
        /* tc clip: clamp(p0f, p0-tc2, p0+tc2) then 0..max */
        p0f = _mm_min_epi32(p0f, _mm_add_epi32(p0, _mm_set1_epi32(tc2)));
        p0f = _mm_max_epi32(p0f, _mm_sub_epi32(p0, _mm_set1_epi32(tc2)));
        p0f = clamp_i32(p0f, 0, max_val);

        p1f = _mm_add_epi32(_mm_add_epi32(p2, p1), _mm_add_epi32(p0, q0));
        p1f = _mm_srai_epi32(_mm_add_epi32(p1f, two), 2);
        p1f = _mm_min_epi32(p1f, _mm_add_epi32(p1, _mm_set1_epi32(tc2)));
        p1f = _mm_max_epi32(p1f, _mm_sub_epi32(p1, _mm_set1_epi32(tc2)));
        p1f = clamp_i32(p1f, 0, max_val);

        p2f = _mm_add_epi32(_mm_slli_epi32(p3, 1), _mm_add_epi32(_mm_mullo_epi32(p2, _mm_set1_epi32(3)), p1));
        p2f = _mm_add_epi32(p2f, _mm_add_epi32(p0, q0));
        p2f = _mm_srai_epi32(_mm_add_epi32(p2f, four), 3);
        p2f = _mm_min_epi32(p2f, _mm_add_epi32(p2, _mm_set1_epi32(tc2)));
        p2f = _mm_max_epi32(p2f, _mm_sub_epi32(p2, _mm_set1_epi32(tc2)));
        p2f = clamp_i32(p2f, 0, max_val);

        q0f = _mm_add_epi32(p1, _mm_slli_epi32(p0, 1));
        q0f = _mm_add_epi32(q0f, _mm_slli_epi32(q0, 1));
        q0f = _mm_add_epi32(q0f, _mm_slli_epi32(q1, 1));
        q0f = _mm_add_epi32(q0f, q2);
        q0f = _mm_srai_epi32(_mm_add_epi32(q0f, four), 3);
        q0f = _mm_min_epi32(q0f, _mm_add_epi32(q0, _mm_set1_epi32(tc2)));
        q0f = _mm_max_epi32(q0f, _mm_sub_epi32(q0, _mm_set1_epi32(tc2)));
        q0f = clamp_i32(q0f, 0, max_val);

        q1f = _mm_add_epi32(_mm_add_epi32(p0, q0), _mm_add_epi32(q1, q2));
        q1f = _mm_srai_epi32(_mm_add_epi32(q1f, two), 2);
        q1f = _mm_min_epi32(q1f, _mm_add_epi32(q1, _mm_set1_epi32(tc2)));
        q1f = _mm_max_epi32(q1f, _mm_sub_epi32(q1, _mm_set1_epi32(tc2)));
        q1f = clamp_i32(q1f, 0, max_val);

        q2f = _mm_add_epi32(p0, q0);
        q2f = _mm_add_epi32(q2f, q1);
        q2f = _mm_add_epi32(q2f, _mm_mullo_epi32(q2, _mm_set1_epi32(3)));
        q2f = _mm_add_epi32(q2f, _mm_slli_epi32(q3, 1));
        q2f = _mm_srai_epi32(_mm_add_epi32(q2f, four), 3);
        q2f = _mm_min_epi32(q2f, _mm_add_epi32(q2, _mm_set1_epi32(tc2)));
        q2f = _mm_max_epi32(q2f, _mm_sub_epi32(q2, _mm_set1_epi32(tc2)));
        q2f = clamp_i32(q2f, 0, max_val);

        store4_along(plane, base_p, step_along, p0f);
        store4_along(plane, base_p - step_across, step_along, p1f);
        store4_along(plane, base_p - 2 * step_across, step_along, p2f);
        store4_along(plane, base_q, step_along, q0f);
        store4_along(plane, base_q + step_across, step_along, q1f);
        store4_along(plane, base_q + 2 * step_across, step_along, q2f);
    } else {
        /* delta = (9*(q0-p0) - 3*(q1-p1) + 8) >> 4 */
        __m128i diff0 = _mm_sub_epi32(q0, p0);
        __m128i diff1 = _mm_sub_epi32(q1, p1);
        __m128i delta =
            _mm_sub_epi32(_mm_mullo_epi32(diff0, _mm_set1_epi32(9)),
                          _mm_mullo_epi32(diff1, _mm_set1_epi32(3)));
        __m128i absd, mask, thr;
        delta = _mm_srai_epi32(_mm_add_epi32(delta, _mm_set1_epi32(8)), 4);
        absd = _mm_abs_epi32(delta); /* SSSE3 */
        thr = _mm_set1_epi32(10 * tc);
        mask = _mm_cmplt_epi32(absd, thr); /* absd < 10*tc */
        delta = clamp_i32(delta, -tc, tc);
        delta = _mm_and_si128(delta, mask);
        {
            __m128i p0n = clamp_i32(_mm_add_epi32(p0, delta), 0, max_val);
            __m128i q0n = clamp_i32(_mm_sub_epi32(q0, delta), 0, max_val);
            /* Only write where mask; blend with original */
            p0n = _mm_blendv_epi8(p0, p0n, mask);
            q0n = _mm_blendv_epi8(q0, q0n, mask);
            store4_along(plane, base_p, step_along, p0n);
            store4_along(plane, base_q, step_along, q0n);
            if (d_ep) {
                int tch = tc >> 1;
                __m128i dp = _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(p2, p0), _mm_set1_epi32(1)), 1);
                dp = _mm_sub_epi32(dp, p1);
                dp = _mm_add_epi32(dp, delta);
                dp = _mm_srai_epi32(dp, 1);
                dp = clamp_i32(dp, -tch, tch);
                dp = _mm_and_si128(dp, mask);
                {
                    __m128i p1n = clamp_i32(_mm_add_epi32(p1, dp), 0, max_val);
                    p1n = _mm_blendv_epi8(p1, p1n, mask);
                    store4_along(plane, base_p - step_across, step_along, p1n);
                }
            }
            if (d_eq) {
                int tch = tc >> 1;
                __m128i dq =
                    _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(q2, q0), _mm_set1_epi32(1)), 1);
                dq = _mm_sub_epi32(dq, q1);
                dq = _mm_sub_epi32(dq, delta);
                dq = _mm_srai_epi32(dq, 1);
                dq = clamp_i32(dq, -tch, tch);
                dq = _mm_and_si128(dq, mask);
                {
                    __m128i q1n = clamp_i32(_mm_add_epi32(q1, dq), 0, max_val);
                    q1n = _mm_blendv_epi8(q1, q1n, mask);
                    store4_along(plane, base_q + step_across, step_along, q1n);
                }
            }
        }
    }
    return 1;
}

int heic_simd_dequant(int16_t *coeffs, int n, int32_t combined, int shift)
{
    int i;
    __m128i c, add, z;
    if (!g_simd || shift < 0 || combined > 65536 || n < 8) return 0;
    c = _mm_set1_epi32(combined);
    add = shift > 0 ? _mm_set1_epi32(1 << (shift - 1)) : _mm_setzero_si128();
    z = _mm_setzero_si128();
    for (i = 0; i + 8 <= n; i += 8) {
        __m128i v = _mm_loadu_si128((const __m128i *)(coeffs + i));
        __m128i a, b;
        /* Sparse residuals: most 8-packs are zero after CABAC. */
        if (_mm_movemask_epi8(_mm_cmpeq_epi16(v, z)) == 0xFFFF)
            continue;
        a = _mm_cvtepi16_epi32(v);
        b = _mm_cvtepi16_epi32(_mm_srli_si128(v, 8));
        a = _mm_srai_epi32(_mm_add_epi32(_mm_mullo_epi32(a, c), add), shift);
        b = _mm_srai_epi32(_mm_add_epi32(_mm_mullo_epi32(b, c), add), shift);
        a = clamp_i32(a, -32768, 32767);
        b = clamp_i32(b, -32768, 32767);
        _mm_storeu_si128((__m128i *)(coeffs + i), _mm_packs_epi32(a, b));
    }
    for (; i < n; i++) {
        int32_t v;
        if (coeffs[i] == 0) continue;
        v = ((int32_t)coeffs[i] * combined + (shift > 0 ? (1 << (shift - 1)) : 0)) >> shift;
        if (v < -32768) v = -32768;
        if (v > 32767) v = 32767;
        coeffs[i] = (int16_t)v;
    }
    return 1;
}

int heic_simd_intra_ang_row(uint16_t *dst, const int32_t *ref, int n, int a, int b,
                            int max_val)
{
    int i;
    __m128i va, vb, round, vmax;
    if (!g_simd || n < 4) return 0;
    va = _mm_set1_epi32(a);
    vb = _mm_set1_epi32(b);
    round = _mm_set1_epi32(16);
    vmax = _mm_set1_epi32(max_val);
    for (i = 0; i + 4 <= n; i += 4) {
        __m128i r0 = _mm_loadu_si128((const __m128i *)(ref + i));
        __m128i r1 = _mm_loadu_si128((const __m128i *)(ref + i + 1));
        __m128i pred =
            _mm_srai_epi32(_mm_add_epi32(_mm_add_epi32(_mm_mullo_epi32(va, r0),
                                                       _mm_mullo_epi32(vb, r1)),
                                         round),
                           5);
        pred = clamp_i32(pred, 0, max_val);
        {
            int32_t t[4];
            _mm_storeu_si128((__m128i *)t, pred);
            dst[i] = (uint16_t)t[0];
            dst[i + 1] = (uint16_t)t[1];
            dst[i + 2] = (uint16_t)t[2];
            dst[i + 3] = (uint16_t)t[3];
        }
        (void)vmax;
    }
    for (; i < n; i++) {
        int32_t pred = (a * ref[i] + b * ref[i + 1] + 16) >> 5;
        if (pred < 0) pred = 0;
        if (pred > max_val) pred = max_val;
        dst[i] = (uint16_t)pred;
    }
    return 1;
}

int heic_simd_u16_to_i32_avail(const uint16_t *src, int32_t *border, int *avail, int n)
{
    int i;
    if (!g_simd || n < 4) return 0;
    for (i = 0; i + 4 <= n; i += 4) {
        __m128i v = _mm_loadl_epi64((const __m128i *)(src + i)); /* 4×u16 */
        __m128i z = _mm_setzero_si128();
        __m128i lo = _mm_unpacklo_epi16(v, z); /* 4×i32 */
        _mm_storeu_si128((__m128i *)(border + i), lo);
        avail[i] = avail[i + 1] = avail[i + 2] = avail[i + 3] = 1;
    }
    for (; i < n; i++) {
        border[i] = src[i];
        avail[i] = 1;
    }
    return 1;
}

/* sign(a): +1 / 0 / -1 via compares (no branch). */
static inline __m128i isign4(__m128i a)
{
    __m128i gt = _mm_cmpgt_epi32(a, _mm_setzero_si128());
    __m128i lt = _mm_cmplt_epi32(a, _mm_setzero_si128());
    return _mm_or_si128(_mm_and_si128(gt, _mm_set1_epi32(1)),
                        _mm_and_si128(lt, _mm_set1_epi32(-1)));
}

int heic_simd_sao_edge_h_row(const uint16_t *srow, uint16_t *drow, int x0, int x1,
                             const int offset_table[5], int max_val)
{
    int x;
    if (!g_simd || x1 - x0 < 4) return 0;
    for (x = x0; x + 4 <= x1; x += 4) {
        __m128i s = _mm_setr_epi32(srow[x], srow[x + 1], srow[x + 2], srow[x + 3]);
        __m128i n0 = _mm_setr_epi32(srow[x - 1], srow[x], srow[x + 1], srow[x + 2]);
        __m128i n1 = _mm_setr_epi32(srow[x + 1], srow[x + 2], srow[x + 3], srow[x + 4]);
        __m128i e = _mm_add_epi32(_mm_set1_epi32(2),
                                  _mm_add_epi32(isign4(_mm_sub_epi32(s, n0)),
                                                isign4(_mm_sub_epi32(s, n1))));
        int32_t ei[4], si[4];
        int k;
        _mm_storeu_si128((__m128i *)ei, e);
        _mm_storeu_si128((__m128i *)si, s);
        for (k = 0; k < 4; k++) {
            int off = offset_table[ei[k]];
            if (off) {
                int v = si[k] + off;
                if (v < 0) v = 0;
                else if (v > max_val) v = max_val;
                drow[x + k] = (uint16_t)v;
            }
        }
    }
    for (; x < x1; x++) {
        int sample = (int)srow[x];
        int edge_idx = 2 + (sample > srow[x - 1] ? 1 : sample < srow[x - 1] ? -1 : 0) +
                       (sample > srow[x + 1] ? 1 : sample < srow[x + 1] ? -1 : 0);
        int off = offset_table[edge_idx];
        if (off) {
            int v = sample + off;
            if (v < 0) v = 0;
            else if (v > max_val) v = max_val;
            drow[x] = (uint16_t)v;
        }
    }
    return 1;
}

int heic_simd_sao_edge_v_row(const uint16_t *src, uint16_t *dst, int stride, int y,
                             int x0, int x1, const int offset_table[5], int max_val)
{
    int x;
    const uint16_t *srow = src + (size_t)y * (size_t)stride;
    const uint16_t *up = src + (size_t)(y - 1) * (size_t)stride;
    const uint16_t *dn = src + (size_t)(y + 1) * (size_t)stride;
    uint16_t *drow = dst + (size_t)y * (size_t)stride;
    if (!g_simd || x1 - x0 < 4) return 0;
    for (x = x0; x + 4 <= x1; x += 4) {
        __m128i s = _mm_setr_epi32(srow[x], srow[x + 1], srow[x + 2], srow[x + 3]);
        __m128i n0 = _mm_setr_epi32(up[x], up[x + 1], up[x + 2], up[x + 3]);
        __m128i n1 = _mm_setr_epi32(dn[x], dn[x + 1], dn[x + 2], dn[x + 3]);
        __m128i e = _mm_add_epi32(_mm_set1_epi32(2),
                                  _mm_add_epi32(isign4(_mm_sub_epi32(s, n0)),
                                                isign4(_mm_sub_epi32(s, n1))));
        int32_t ei[4], si[4];
        int k;
        _mm_storeu_si128((__m128i *)ei, e);
        _mm_storeu_si128((__m128i *)si, s);
        for (k = 0; k < 4; k++) {
            int off = offset_table[ei[k]];
            if (off) {
                int v = si[k] + off;
                if (v < 0) v = 0;
                else if (v > max_val) v = max_val;
                drow[x + k] = (uint16_t)v;
            }
        }
    }
    for (; x < x1; x++) {
        int sample = (int)srow[x];
        int edge_idx = 2 + (sample > up[x] ? 1 : sample < up[x] ? -1 : 0) +
                       (sample > dn[x] ? 1 : sample < dn[x] ? -1 : 0);
        int off = offset_table[edge_idx];
        if (off) {
            int v = sample + off;
            if (v < 0) v = 0;
            else if (v > max_val) v = max_val;
            drow[x] = (uint16_t)v;
        }
    }
    return 1;
}

/* Motion-compensation interpolation: an N-tap (4 or 8) filter along one
   direction. src and out are in int16 units; tap k of output (x, y) reads
   src[y * row_step + x + k * tap_step]. The result is (sum >> shift)
   truncated to 16 bits, exactly like the scalar code. Inputs must fit in
   int16 (reference samples of at most 15 bits, or first-pass output). */
int heic_simd_mc_filter(const void *src, ptrdiff_t tap_step, ptrdiff_t row_step,
                        const int16_t *coef, int taps, int w, int h, int shift,
                        int16_t *out, ptrdiff_t out_stride)
{
    const __m128i lo16 = _mm_setr_epi8(0, 1, 4, 5, 8, 9, 12, 13,
                                       -1, -1, -1, -1, -1, -1, -1, -1);
    __m128i c[4], sh;
    int pairs = taps >> 1, k, x, y;
    if (!g_simd || (taps != 4 && taps != 8) || w < 4) return 0;
    for (k = 0; k < pairs; k++)
        c[k] = _mm_set1_epi32((int)(((uint32_t)(uint16_t)coef[2 * k + 1] << 16)
                                    | (uint16_t)coef[2 * k]));
    sh = _mm_cvtsi32_si128(shift);
    for (y = 0; y < h; y++) {
        const int16_t *s = (const int16_t *)src + y * row_step;
        int16_t *o = out + y * out_stride;
        for (x = 0; x + 8 <= w; x += 8) {
            __m128i lo = _mm_setzero_si128(), hi = _mm_setzero_si128();
            for (k = 0; k < pairs; k++) {
                __m128i a = _mm_loadu_si128(
                    (const __m128i *)(s + x + (2 * k) * tap_step));
                __m128i b = _mm_loadu_si128(
                    (const __m128i *)(s + x + (2 * k + 1) * tap_step));
                lo = _mm_add_epi32(
                    lo, _mm_madd_epi16(_mm_unpacklo_epi16(a, b), c[k]));
                hi = _mm_add_epi32(
                    hi, _mm_madd_epi16(_mm_unpackhi_epi16(a, b), c[k]));
            }
            lo = _mm_shuffle_epi8(_mm_sra_epi32(lo, sh), lo16);
            hi = _mm_shuffle_epi8(_mm_sra_epi32(hi, sh), lo16);
            _mm_storeu_si128((__m128i *)(o + x), _mm_unpacklo_epi64(lo, hi));
        }
        if (x + 4 <= w) {
            __m128i lo = _mm_setzero_si128();
            for (k = 0; k < pairs; k++) {
                __m128i a = _mm_loadl_epi64(
                    (const __m128i *)(s + x + (2 * k) * tap_step));
                __m128i b = _mm_loadl_epi64(
                    (const __m128i *)(s + x + (2 * k + 1) * tap_step));
                lo = _mm_add_epi32(
                    lo, _mm_madd_epi16(_mm_unpacklo_epi16(a, b), c[k]));
            }
            lo = _mm_shuffle_epi8(_mm_sra_epi32(lo, sh), lo16);
            _mm_storel_epi64((__m128i *)(o + x), lo);
            x += 4;
        }
        for (; x < w; x++) {
            int sum = 0;
            for (k = 0; k < taps; k++) sum += s[x + k * tap_step] * coef[k];
            o[x] = (int16_t)(sum >> shift);
        }
    }
    return 1;
}

/* One row of prediction output: dst[i] = clip((a[i] + b[i] + round) >> shift,
   0, max_val); b may be NULL (uni-prediction). */
int heic_simd_mc_put_row(const int16_t *a, const int16_t *b, int n, int shift,
                         int max_val, uint16_t *dst)
{
    __m128i rnd, sh, mx;
    int i;
    if (!g_simd || n < 8 || shift < 1 || max_val > 0x7FFF) return 0;
    rnd = _mm_set1_epi32(1 << (shift - 1));
    sh = _mm_cvtsi32_si128(shift);
    mx = _mm_set1_epi16((short)max_val);
    for (i = 0; i < n; i += 8) {
        __m128i va, lo, hi;
        if (i + 8 > n) i = n - 8; /* overlap the last full vector */
        va = _mm_loadu_si128((const __m128i *)(a + i));
        lo = _mm_cvtepi16_epi32(va);
        hi = _mm_cvtepi16_epi32(_mm_srli_si128(va, 8));
        if (b) {
            __m128i vb = _mm_loadu_si128((const __m128i *)(b + i));
            lo = _mm_add_epi32(lo, _mm_cvtepi16_epi32(vb));
            hi = _mm_add_epi32(hi, _mm_cvtepi16_epi32(_mm_srli_si128(vb, 8)));
        }
        lo = _mm_sra_epi32(_mm_add_epi32(lo, rnd), sh);
        hi = _mm_sra_epi32(_mm_add_epi32(hi, rnd), sh);
        _mm_storeu_si128((__m128i *)(dst + i),
                         _mm_min_epu16(_mm_packus_epi32(lo, hi), mx));
    }
    return 1;
}

/* The same filter for bit depths above 12, from uint16 samples to int32.
   Samples do not fit in int16, so they are biased by -32768 for madd; every
   interpolation filter sums to 64, which makes the bias 32768 * 64 = 1 << 21
   on the sum. */
int heic_simd_mc_filter_u16_wide(const uint16_t *src, ptrdiff_t tap_step,
                                 ptrdiff_t row_step, const int16_t *coef,
                                 int taps, int w, int h, int shift,
                                 int32_t *out, ptrdiff_t out_stride)
{
    const __m128i bias = _mm_set1_epi16(-32768);
    const __m128i unbias = _mm_set1_epi32(1 << 21);
    __m128i c[4], sh;
    int pairs = taps >> 1, k, x, y;
    if (!g_simd || (taps != 4 && taps != 8) || w < 4) return 0;
    for (k = 0; k < pairs; k++)
        c[k] = _mm_set1_epi32((int)(((uint32_t)(uint16_t)coef[2 * k + 1] << 16)
                                    | (uint16_t)coef[2 * k]));
    sh = _mm_cvtsi32_si128(shift);
    for (y = 0; y < h; y++) {
        const uint16_t *s = src + y * row_step;
        int32_t *o = out + y * out_stride;
        for (x = 0; x < w; x += 4) {
            __m128i acc = unbias;
            if (x + 4 > w) x = w - 4; /* overlap the last full vector */
            for (k = 0; k < pairs; k++) {
                __m128i a = _mm_loadl_epi64(
                    (const __m128i *)(s + x + (2 * k) * tap_step));
                __m128i b = _mm_loadl_epi64(
                    (const __m128i *)(s + x + (2 * k + 1) * tap_step));
                __m128i ab = _mm_xor_si128(_mm_unpacklo_epi16(a, b), bias);
                acc = _mm_add_epi32(acc, _mm_madd_epi16(ab, c[k]));
            }
            _mm_storeu_si128((__m128i *)(o + x), _mm_sra_epi32(acc, sh));
        }
    }
    return 1;
}

/* Second (vertical) pass of the 2D case above 12 bits: int32 in and out. */
int heic_simd_mc_filter_i32_wide(const int32_t *src, ptrdiff_t tap_step,
                                 ptrdiff_t row_step, const int16_t *coef,
                                 int taps, int w, int h, int shift,
                                 int32_t *out, ptrdiff_t out_stride)
{
    __m128i c[8], sh;
    int k, x, y;
    if (!g_simd || (taps != 4 && taps != 8) || w < 4) return 0;
    for (k = 0; k < taps; k++) c[k] = _mm_set1_epi32(coef[k]);
    sh = _mm_cvtsi32_si128(shift);
    for (y = 0; y < h; y++) {
        const int32_t *s = src + y * row_step;
        int32_t *o = out + y * out_stride;
        for (x = 0; x < w; x += 4) {
            __m128i acc = _mm_setzero_si128();
            if (x + 4 > w) x = w - 4;
            for (k = 0; k < taps; k++)
                acc = _mm_add_epi32(
                    acc,
                    _mm_mullo_epi32(
                        _mm_loadu_si128(
                            (const __m128i *)(s + x + k * tap_step)),
                        c[k]));
            _mm_storeu_si128((__m128i *)(o + x), _mm_sra_epi32(acc, sh));
        }
    }
    return 1;
}

/* dst[i] = clip((a[i] + (b ? b[i] : 0) + round) >> shift, 0, max_val), from
   int32 prediction samples. */
int heic_simd_mc_put_row_wide(const int32_t *a, const int32_t *b, int n,
                              int round, int shift, int max_val,
                              uint16_t *dst)
{
    __m128i rnd, sh, mx, zero;
    int i;
    if (!g_simd || n < 4) return 0;
    rnd = _mm_set1_epi32(round);
    sh = _mm_cvtsi32_si128(shift);
    mx = _mm_set1_epi32(max_val);
    zero = _mm_setzero_si128();
    for (i = 0; i < n; i += 4) {
        __m128i v;
        if (i + 4 > n) i = n - 4;
        v = _mm_loadu_si128((const __m128i *)(a + i));
        if (b) v = _mm_add_epi32(v, _mm_loadu_si128((const __m128i *)(b + i)));
        v = _mm_sra_epi32(_mm_add_epi32(v, rnd), sh);
        v = _mm_min_epi32(_mm_max_epi32(v, zero), mx);
        _mm_storel_epi64((__m128i *)(dst + i), _mm_packus_epi32(v, v));
    }
    return 1;
}

/* Explicit weighted prediction from int32 samples:
   dst[i] = clip(((a[i] * w0 + (b ? b[i] * w1 : 0) + round) >> shift) + offset,
                 0, max_val).
   The caller guarantees the sum fits in int32. */
int heic_simd_mc_weight_row_wide(const int32_t *a, const int32_t *b, int n,
                                 int w0, int w1, int round, int shift,
                                 int offset, int max_val, uint16_t *dst)
{
    __m128i vw0, vw1, rnd, sh, off, mx, zero;
    int i;
    if (!g_simd || n < 4) return 0;
    vw0 = _mm_set1_epi32(w0);
    vw1 = _mm_set1_epi32(w1);
    rnd = _mm_set1_epi32(round);
    sh = _mm_cvtsi32_si128(shift);
    off = _mm_set1_epi32(offset);
    mx = _mm_set1_epi32(max_val);
    zero = _mm_setzero_si128();
    for (i = 0; i < n; i += 4) {
        __m128i v;
        if (i + 4 > n) i = n - 4; /* overlap the last full vector */
        v = _mm_mullo_epi32(_mm_loadu_si128((const __m128i *)(a + i)), vw0);
        if (b)
            v = _mm_add_epi32(
                v, _mm_mullo_epi32(
                       _mm_loadu_si128((const __m128i *)(b + i)), vw1));
        v = _mm_add_epi32(_mm_sra_epi32(_mm_add_epi32(v, rnd), sh), off);
        v = _mm_min_epi32(_mm_max_epi32(v, zero), mx);
        _mm_storel_epi64((__m128i *)(dst + i), _mm_packus_epi32(v, v));
    }
    return 1;
}

#elif HEIC_NEON

#include "hevc_neon.inc"

#else

int heic_simd_idct8(const int16_t *c, int16_t *o, int bd)
{
    (void)c;
    (void)o;
    (void)bd;
    return 0;
}
int heic_simd_idct16(const int16_t *c, int16_t *o, int bd)
{
    (void)c;
    (void)o;
    (void)bd;
    return 0;
}
int heic_simd_idct32(const int16_t *c, int16_t *o, int bd)
{
    (void)c;
    (void)o;
    (void)bd;
    return 0;
}
int heic_simd_add_residual(uint16_t *p, int s, int x, int y, const int16_t *r, int n,
                           int m)
{
    (void)p;
    (void)s;
    (void)x;
    (void)y;
    (void)r;
    (void)n;
    (void)m;
    return 0;
}
int heic_simd_ycc_444_row(const uint16_t *a, const uint16_t *b, const uint16_t *c,
                          uint8_t *d, int w, int full, const int32_t *e, const int32_t *f,
                          const int32_t *g, const int32_t *h, const int32_t *i)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)w;
    (void)full;
    (void)e;
    (void)f;
    (void)g;
    (void)h;
    (void)i;
    return 0;
}
int heic_simd_ycc_420_row(const uint16_t *a, const uint16_t *b, const uint16_t *c,
                          uint8_t *d, int w, int p, int full, const int32_t *e,
                          const int32_t *f, const int32_t *g, const int32_t *h,
                          const int32_t *i)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)w;
    (void)p;
    (void)full;
    (void)e;
    (void)f;
    (void)g;
    (void)h;
    (void)i;
    return 0;
}
int heic_simd_ycc_420_2rows(const uint16_t *a, const uint16_t *b, const uint16_t *c,
                            const uint16_t *d, uint8_t *e, uint8_t *f, int w, int p,
                            int full, const int32_t *g, const int32_t *h,
                            const int32_t *i, const int32_t *j, const int32_t *k)
{
    (void)a;
    (void)b;
    (void)c;
    (void)d;
    (void)e;
    (void)f;
    (void)w;
    (void)p;
    (void)full;
    (void)g;
    (void)h;
    (void)i;
    (void)j;
    (void)k;
    return 0;
}
int heic_simd_chroma_edge4(uint16_t *p, int s, size_t b, int a, int t, int m, int al)
{
    (void)p;
    (void)s;
    (void)b;
    (void)a;
    (void)t;
    (void)m;
    (void)al;
    return 0;
}
int heic_simd_luma_filter4(uint16_t *p, size_t bp, size_t bq, size_t sa, size_t sc, int st,
                           int dep, int deq, int tc, int mv)
{
    (void)p;
    (void)bp;
    (void)bq;
    (void)sa;
    (void)sc;
    (void)st;
    (void)dep;
    (void)deq;
    (void)tc;
    (void)mv;
    return 0;
}
int heic_simd_dequant(int16_t *c, int n, int32_t comb, int sh)
{
    (void)c;
    (void)n;
    (void)comb;
    (void)sh;
    return 0;
}
int heic_simd_intra_ang_row(uint16_t *d, const int32_t *r, int n, int a, int b, int m)
{
    (void)d;
    (void)r;
    (void)n;
    (void)a;
    (void)b;
    (void)m;
    return 0;
}
int heic_simd_u16_to_i32_avail(const uint16_t *s, int32_t *b, int *a, int n)
{
    (void)s;
    (void)b;
    (void)a;
    (void)n;
    return 0;
}
int heic_simd_sao_edge_h_row(const uint16_t *s, uint16_t *d, int a, int b, const int *o,
                             int m)
{
    (void)s;
    (void)d;
    (void)a;
    (void)b;
    (void)o;
    (void)m;
    return 0;
}
int heic_simd_sao_edge_v_row(const uint16_t *s, uint16_t *d, int st, int y, int a, int b,
                             const int *o, int m)
{
    (void)s;
    (void)d;
    (void)st;
    (void)y;
    (void)a;
    (void)b;
    (void)o;
    (void)m;
    return 0;
}

int heic_simd_mc_filter(const void *src, ptrdiff_t tap_step, ptrdiff_t row_step,
                        const int16_t *coef, int taps, int w, int h, int shift,
                        int16_t *out, ptrdiff_t out_stride)
{
    (void)src;
    (void)tap_step;
    (void)row_step;
    (void)coef;
    (void)taps;
    (void)w;
    (void)h;
    (void)shift;
    (void)out;
    (void)out_stride;
    return 0;
}
int heic_simd_mc_put_row(const int16_t *a, const int16_t *b, int n, int shift,
                         int max_val, uint16_t *dst)
{
    (void)a;
    (void)b;
    (void)n;
    (void)shift;
    (void)max_val;
    (void)dst;
    return 0;
}
int heic_simd_mc_filter_u16_wide(const uint16_t *src, ptrdiff_t tap_step,
                                 ptrdiff_t row_step, const int16_t *coef,
                                 int taps, int w, int h, int shift,
                                 int32_t *out, ptrdiff_t out_stride)
{
    (void)src;
    (void)tap_step;
    (void)row_step;
    (void)coef;
    (void)taps;
    (void)w;
    (void)h;
    (void)shift;
    (void)out;
    (void)out_stride;
    return 0;
}
int heic_simd_mc_filter_i32_wide(const int32_t *src, ptrdiff_t tap_step,
                                 ptrdiff_t row_step, const int16_t *coef,
                                 int taps, int w, int h, int shift,
                                 int32_t *out, ptrdiff_t out_stride)
{
    (void)src;
    (void)tap_step;
    (void)row_step;
    (void)coef;
    (void)taps;
    (void)w;
    (void)h;
    (void)shift;
    (void)out;
    (void)out_stride;
    return 0;
}
int heic_simd_mc_put_row_wide(const int32_t *a, const int32_t *b, int n,
                              int round, int shift, int max_val,
                              uint16_t *dst)
{
    (void)a;
    (void)b;
    (void)n;
    (void)round;
    (void)shift;
    (void)max_val;
    (void)dst;
    return 0;
}
int heic_simd_mc_weight_row_wide(const int32_t *a, const int32_t *b, int n,
                                 int w0, int w1, int round, int shift,
                                 int offset, int max_val, uint16_t *dst)
{
    (void)a;
    (void)b;
    (void)n;
    (void)w0;
    (void)w1;
    (void)round;
    (void)shift;
    (void)offset;
    (void)max_val;
    (void)dst;
    return 0;
}
#endif /* HEIC_X86 */

/* Outside the per-arch blocks above: NEON and other builds take the scalar
   loop in the caller. */
int heic_simd_u8_to_u16_row(uint16_t *dst, const uint8_t *src, int n)
{
#if HEIC_X86
    int x = 0;
    if (!g_simd) return 0;
    /* 16 bytes → 16 u16 per iter (SSE4.1 cvtepu8). */
    for (; x + 16 <= n; x += 16) {
        __m128i b = _mm_loadu_si128((const __m128i *)(src + x));
        _mm_storeu_si128((__m128i *)(dst + x), _mm_cvtepu8_epi16(b));
        _mm_storeu_si128((__m128i *)(dst + x + 8), _mm_cvtepu8_epi16(_mm_srli_si128(b, 8)));
    }
    for (; x + 8 <= n; x += 8) {
        __m128i b = _mm_loadl_epi64((const __m128i *)(src + x));
        _mm_storeu_si128((__m128i *)(dst + x), _mm_cvtepu8_epi16(b));
    }
    for (; x < n; x++) dst[x] = src[x];
    return 1;
#else
    (void)dst;
    (void)src;
    (void)n;
    return 0;
#endif
}
