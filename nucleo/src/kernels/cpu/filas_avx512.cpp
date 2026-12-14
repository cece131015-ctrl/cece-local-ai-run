// filas_avx512.cpp - productos de filas de pesos cuantizados por tandas de hasta 8 tokens, con AVX-512 (BW + VNNI).
//
// Cada fila de pesos se desempaqueta a bytes una sola vez por tanda y cada token solo añade sus productos (vpmaddubsw
// + vpdpwssd).  Sirve al escribir (1 token), al comprobar la escritura especulativa (2-9) y al leer el prompt (tandas
// de 8 sobre trozos de filas que siguen en la caché L2).  La entrada llega ya intercalada por tandas (Entrada lo hace
// una vez al prepararla).  Las sumas enteras son exactamente las de ggml (mismos bytes de entrada, mismos productos); solo cambia
// el orden en que se suman los floats de los bloques, como entre dos versiones de ggml.
//
// Formatos: Q4_K y Q6_K con la entrada en Q8_K (la de ggml); Q8_0 y Q5_0 con la entrada en Q8_0 preparada aquí
// (bytes con signo cambiado, escalas repetidas por carril y la corrección del -16 de Q5_0 ya sumada).
#include "filas.hpp"

#include <immintrin.h>

#include <algorithm>
#include <cstring>

namespace cece::nucleo::avx512 {
namespace {

struct BQ8K { float d; int8_t qs[256]; int16_t bsums[16]; };
struct BQ4K { uint16_t d, dmin; uint8_t scales[12]; uint8_t qs[128]; };
struct BQ6K { uint8_t ql[128]; uint8_t qh[64]; int8_t scales[16]; uint16_t d; };
struct BQ8_0 { uint16_t d; int8_t qs[32]; };
struct BQ5_0 { uint16_t d; uint8_t qh[4]; uint8_t qs[16]; };
static_assert(sizeof(BQ8K) == 292 && sizeof(BQ4K) == 144 && sizeof(BQ6K) == 210 && sizeof(BQ8_0) == 34 && sizeof(BQ5_0) == 22);

// F16 -> float con F16C (en MSVC no existe _cvtsh_ss)
inline float f16(uint16_t h) { return _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128((int) h))); }

// Las sumas finales de los NT acumuladores de una fila (un token cada uno), juntas: mitades de 512 a 256 bits, un árbol
// de hadd para los 8 y las dos mitades de 128.  Cada token se suma siempre en el mismo orden,
// ((x0+x1)+(x2+x3)) + ((x4+x5)+(x6+x7)), vaya solo o con otros: así un token da el mismo resultado bit a bit solo o en
// una tanda (la escritura especulativa comprueba en tandas y tiene que dar lo mismo que sin ella).
template <int NT>
inline void guardar(const __m512 (&acc)[NT], float * y, int64_t ldy, int r) {
    if constexpr (NT == 1) {
        const __m256 h = _mm256_add_ps(_mm512_castps512_ps256(acc[0]), _mm512_extractf32x8_ps(acc[0], 1));
        const __m256 a = _mm256_hadd_ps(h, h);
        const __m256 b = _mm256_hadd_ps(a, a);
        y[r] = _mm_cvtss_f32(_mm_add_ss(_mm256_castps256_ps128(b), _mm256_extractf128_ps(b, 1)));
    } else {
        __m256 h[8];
        for (int t = 0; t < 8; ++t)
            h[t] = t < NT ? _mm256_add_ps(_mm512_castps512_ps256(acc[t < NT ? t : 0]), _mm512_extractf32x8_ps(acc[t < NT ? t : 0], 1))
                          : _mm256_setzero_ps();
        const __m256 s01 = _mm256_hadd_ps(h[0], h[1]), s23 = _mm256_hadd_ps(h[2], h[3]);
        const __m256 s45 = _mm256_hadd_ps(h[4], h[5]), s67 = _mm256_hadd_ps(h[6], h[7]);
        const __m256 a = _mm256_hadd_ps(s01, s23), b = _mm256_hadd_ps(s45, s67);
        const __m256 tot = _mm256_add_ps(_mm256_permute2f128_ps(a, b, 0x20), _mm256_permute2f128_ps(a, b, 0x31));
        alignas(32) float v[8];
        _mm256_store_ps(v, tot);
        for (int t = 0; t < NT; ++t) y[t * ldy + r] = v[t];
    }
}

// Pide a la caché la fila que viene `dist` bytes después (las filas de un experto son cortas: el procesador solo no
// llega a adivinarlo).
inline void adelantar(const uint8_t * p, size_t bytes) {
    for (size_t o = 0; o < bytes; o += 64) _mm_prefetch((const char *) (p + o), _MM_HINT_T0);
}

// ------------------------------------------------------------------------------------------------ Q4_K x Q8_K
// ⚡ Las 8 escalas y los 8 mínimos de 6 bits de un bloque Q4_K, en bytes [sc0..sc7, m0..m7], sin pasar por la pila
// (antes se copiaban a un uint32_t[4] y se volvían a leer como vector: el procesador no puede reenviar cuatro
// escrituras pequeñas a una lectura grande y esperaba en cada bloque; así el núcleo calcula ~40 % más por núcleo).
// Mismos bytes que get_scale_min_k4 de ggml.
inline __m128i escalas_q4k(const uint8_t * sc12) {
    const __m128i v = _mm_loadu_si128((const __m128i *) sc12);         // los 12 bytes y 4 de qs, que no se usan
    const __m128i a = _mm_shuffle_epi32(v, _MM_SHUFFLE(2, 1, 2, 0));   // [u0, u2, u1, u2]
    const __m128i b = _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 1, 0, 0));   // [u0, u0, u1, u1]
    const __m128i lo = _mm_and_si128(_mm_srlv_epi32(a, _mm_set_epi32(4, 0, 0, 0)),
                                     _mm_set_epi32(0x0f0f0f0f, 0x3f3f3f3f, 0x0f0f0f0f, 0x3f3f3f3f));
    const __m128i hi = _mm_and_si128(_mm_srli_epi32(b, 2), _mm_set_epi32(0x30303030, 0, 0x30303030, 0));
    return _mm_or_si128(lo, hi);
}

// xq: la entrada con los NT tokens intercalados por bloque (bloque 0 de los NT tokens, bloque 1...).
template <int NT>
void filas_q4_K(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const int nb = (int) (cols / 256);
    const __m512i m4 = _mm512_set1_epi8(0x0F);
    // índices de escala para permutexvar_epi16: carriles 0-15 -> escala a, 16-31 -> escala b
    alignas(64) static const int16_t idx[4][32] = {
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1},
        {2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3},
        {4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5},
        {6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7}};
    alignas(32) static const int16_t idx_m[16] = {8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15};
    const __m512i i0 = _mm512_load_si512(idx[0]), i1 = _mm512_load_si512(idx[1]), i2 = _mm512_load_si512(idx[2]),
                  i3 = _mm512_load_si512(idx[3]);
    const __m256i im = _mm256_load_si256((const __m256i *) idx_m);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const BQ4K * x = (const BQ4K *) (w + (size_t) r * bw);
        adelantar((const uint8_t *) x + dist, bw);
        __m512 acc[NT];
        for (int t = 0; t < NT; ++t) acc[t] = _mm512_setzero_ps();
        for (int i = 0; i < nb; ++i) {
            // escalas (0-7) y mínimos (8-15) en int16
            const __m256i sm = _mm256_cvtepu8_epi16(escalas_q4k(x[i].scales));
            const __m512i sm5 = _mm512_castsi256_si512(sm);
            const __m512i s0 = _mm512_permutexvar_epi16(i0, sm5), s1 = _mm512_permutexvar_epi16(i1, sm5),
                          s2 = _mm512_permutexvar_epi16(i2, sm5), s3 = _mm512_permutexvar_epi16(i3, sm5);
            const __m256i mins = _mm256_permutexvar_epi16(im, sm);
            // 256 valores: 4 tramos de 64 en el orden natural
            const __m512i qa = _mm512_loadu_si512(x[i].qs), qb4 = _mm512_loadu_si512(x[i].qs + 64);
            const __m512i la = _mm512_and_si512(qa, m4), ha = _mm512_and_si512(_mm512_srli_epi16(qa, 4), m4);
            const __m512i lb = _mm512_and_si512(qb4, m4), hb = _mm512_and_si512(_mm512_srli_epi16(qb4, 4), m4);
            // la = [0..31 | 64..95], ha = [32..63 | 96..127] -> [0..63], [64..127]
            const __m512i v0 = _mm512_shuffle_i64x2(la, ha, 0x44), v1 = _mm512_shuffle_i64x2(la, ha, 0xEE);
            const __m512i v2 = _mm512_shuffle_i64x2(lb, hb, 0x44), v3 = _mm512_shuffle_i64x2(lb, hb, 0xEE);
            const __m512 dx = _mm512_set1_ps(f16(x[i].d)), mx = _mm512_set1_ps(-f16(x[i].dmin));
            for (int t = 0; t < NT; ++t) {
                const BQ8K * q = (const BQ8K *) xq + (size_t) i * NT + t;
                // escala por subbloque con vpdpwssd (multiplica y suma en una instrucción)
                __m512i s = _mm512_madd_epi16(s0, _mm512_maddubs_epi16(v0, _mm512_loadu_si512(q->qs)));
                s = _mm512_dpwssd_epi32(s, s1, _mm512_maddubs_epi16(v1, _mm512_loadu_si512(q->qs + 64)));
                s = _mm512_dpwssd_epi32(s, s2, _mm512_maddubs_epi16(v2, _mm512_loadu_si512(q->qs + 128)));
                s = _mm512_dpwssd_epi32(s, s3, _mm512_maddubs_epi16(v3, _mm512_loadu_si512(q->qs + 192)));
                const __m256i pm = _mm256_madd_epi16(mins, _mm256_loadu_si256((const __m256i *) q->bsums));
                // d·suma - dmin·mínimos, por la escala de la entrada (un solo acumulador por token)
                const __m512 f = _mm512_fmadd_ps(_mm512_cvtepi32_ps(_mm512_zextsi256_si512(pm)), mx, _mm512_mul_ps(_mm512_cvtepi32_ps(s), dx));
                acc[t] = _mm512_fmadd_ps(f, _mm512_set1_ps(q->d), acc[t]);
            }
        }
        guardar<NT>(acc, y, ldy, r);
    }
}

// ------------------------------------------------------------------------------------------------ Q6_K x Q8_K
template <int NT>
void filas_q6_K(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const int nb = (int) (cols / 256);
    const __m512i m15 = _mm512_set1_epi8(0x0F);
    // bits altos: mitad baja de cada registro (valores l) y mitad alta (l + 32)
    const __m512i mask_lo = _mm512_inserti64x4(_mm512_set1_epi8(3), _mm256_set1_epi8(12), 1);
    const __m512i mask_hi = _mm512_inserti64x4(_mm512_set1_epi8(48), _mm256_set1_epi8((char) 192), 1);
    const __m512i sh_lo = _mm512_inserti64x4(_mm512_set1_epi16(4), _mm256_set1_epi16(2), 1);
    const __m512i sh_hi = _mm512_inserti64x4(_mm512_set1_epi16(0), _mm256_set1_epi16(2), 1);
    alignas(64) static const int16_t idx[4][32] = {
        {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3},
        {4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 7, 7, 7, 7, 7, 7, 7},
        {8, 8, 8, 8, 8, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9, 9, 10, 10, 10, 10, 10, 10, 10, 10, 11, 11, 11, 11, 11, 11, 11, 11},
        {12, 12, 12, 12, 12, 12, 12, 12, 13, 13, 13, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15}};
    const __m512i i0 = _mm512_load_si512(idx[0]), i1 = _mm512_load_si512(idx[1]), i2 = _mm512_load_si512(idx[2]),
                  i3 = _mm512_load_si512(idx[3]);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const BQ6K * x = (const BQ6K *) (w + (size_t) r * bw);
        adelantar((const uint8_t *) x + dist, bw);
        __m512 acc[NT];
        for (int t = 0; t < NT; ++t) acc[t] = _mm512_setzero_ps();
        for (int i = 0; i < nb; ++i) {
            const __m256i sc16 = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *) x[i].scales));
            const __m512i sc5 = _mm512_castsi256_si512(sc16);
            const __m512i s0 = _mm512_permutexvar_epi16(i0, sc5), s1 = _mm512_permutexvar_epi16(i1, sc5),
                          s2 = _mm512_permutexvar_epi16(i2, sc5), s3 = _mm512_permutexvar_epi16(i3, sc5);
            __m512i v[4];
            for (int h = 0; h < 2; ++h) {
                const __m512i ql = _mm512_loadu_si512(x[i].ql + 64 * h);
                const __m512i qh = _mm512_broadcast_i64x4(_mm256_loadu_si256((const __m256i *) (x[i].qh + 32 * h)));
                const __m512i hl = _mm512_sllv_epi16(_mm512_and_si512(qh, mask_lo), sh_lo);
                const __m512i hh = _mm512_srlv_epi16(_mm512_and_si512(qh, mask_hi), sh_hi);
                v[2 * h] = _mm512_or_si512(_mm512_and_si512(ql, m15), hl);
                v[2 * h + 1] = _mm512_or_si512(_mm512_and_si512(_mm512_srli_epi16(ql, 4), m15), hh);
            }
            const __m512 dx = _mm512_set1_ps(f16(x[i].d));
            for (int t = 0; t < NT; ++t) {
                const BQ8K * q = (const BQ8K *) xq + (size_t) i * NT + t;
                // el -32 de cada valor: 32 * sum(escala * suma de 16 valores de la entrada)
                const __m256i corr = _mm256_slli_epi32(_mm256_madd_epi16(sc16, _mm256_loadu_si256((const __m256i *) q->bsums)), 5);
                __m512i s = _mm512_sub_epi32(_mm512_madd_epi16(s0, _mm512_maddubs_epi16(v[0], _mm512_loadu_si512(q->qs))), _mm512_zextsi256_si512(corr));
                s = _mm512_dpwssd_epi32(s, s1, _mm512_maddubs_epi16(v[1], _mm512_loadu_si512(q->qs + 64)));
                s = _mm512_dpwssd_epi32(s, s2, _mm512_maddubs_epi16(v[2], _mm512_loadu_si512(q->qs + 128)));
                s = _mm512_dpwssd_epi32(s, s3, _mm512_maddubs_epi16(v[3], _mm512_loadu_si512(q->qs + 192)));
                acc[t] = _mm512_fmadd_ps(_mm512_mul_ps(_mm512_cvtepi32_ps(s), dx), _mm512_set1_ps(q->d), acc[t]);
            }
        }
        guardar<NT>(acc, y, ldy, r);
    }
}

// --------------------------------------------------------------------------------------- Q8_0 y Q5_0 x Q8_0
// Entrada preparada, por cada par de bloques (64 valores): 64 bytes de valores, 16 floats con la escala de cada carril
// y (solo Q5_0) 16 int32 con la corrección del -16.  Bytes: Q8_0 -> 128 por par, Q5_0 -> 192 por par.
constexpr size_t kParQ8 = 128, kParQ5 = 192;

template <int NT>
void filas_q8_0(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const int np = (int) (cols / 64);
    const __m512i uno = _mm512_set1_epi8(1);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const BQ8_0 * x = (const BQ8_0 *) (w + (size_t) r * bw);
        adelantar((const uint8_t *) x + dist, bw);
        __m512 acc[NT];
        for (int t = 0; t < NT; ++t) acc[t] = _mm512_setzero_ps();
        for (int p = 0; p < np; ++p) {
            const BQ8_0 & a = x[2 * p], & b = x[2 * p + 1];
            const __m512i wv = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_loadu_si256((const __m256i *) a.qs)),
                                                  _mm256_loadu_si256((const __m256i *) b.qs), 1);
            // la entrada va como byte sin signo (x + 128): se resta 128 * suma de los pesos de cada carril
            const __m512i corr = _mm512_sub_epi32(_mm512_setzero_si512(), _mm512_slli_epi32(_mm512_dpbusd_epi32(_mm512_setzero_si512(), uno, wv), 7));
            const __m512 dw = _mm512_insertf32x8(_mm512_set1_ps(f16(a.d)), _mm256_set1_ps(f16(b.d)), 1);
            for (int t = 0; t < NT; ++t) {
                const uint8_t * q = xq + ((size_t) p * NT + t) * kParQ8;
                const __m512i s = _mm512_dpbusd_epi32(corr, _mm512_loadu_si512(q), wv);
                const __m512 d = _mm512_mul_ps(dw, _mm512_loadu_ps((const float *) (q + 64)));
                acc[t] = _mm512_fmadd_ps(d, _mm512_cvtepi32_ps(s), acc[t]);
            }
        }
        guardar<NT>(acc, y, ldy, r);
    }
}

template <int NT>
void filas_q5_0(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const int np = (int) (cols / 64);
    const __m256i m4 = _mm256_set1_epi8(0x0F);
    const __m512i bit4 = _mm512_set1_epi8(0x10);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const BQ5_0 * x = (const BQ5_0 *) (w + (size_t) r * bw);
        adelantar((const uint8_t *) x + dist, bw);
        __m512 acc[NT];
        for (int t = 0; t < NT; ++t) acc[t] = _mm512_setzero_ps();
        for (int p = 0; p < np; ++p) {
            const BQ5_0 & a = x[2 * p], & b = x[2 * p + 1];
            const __m256i qs = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_loadu_si128((const __m128i *) a.qs)),
                                                       _mm_loadu_si128((const __m128i *) b.qs), 1);
            const __m256i lo = _mm256_and_si256(qs, m4), hi = _mm256_and_si256(_mm256_srli_epi16(qs, 4), m4);
            // [lo_a lo_b hi_a hi_b] -> [lo_a hi_a lo_b hi_b] (valores 0-15 y 16-31 de cada bloque)
            __m512i wv = _mm512_inserti64x4(_mm512_castsi256_si512(lo), hi, 1);
            wv = _mm512_shuffle_i64x2(wv, wv, _MM_SHUFFLE(3, 1, 2, 0));
            uint32_t ha, hb;
            std::memcpy(&ha, a.qh, 4);
            std::memcpy(&hb, b.qh, 4);
            wv = _mm512_mask_add_epi8(wv, (__mmask64) (((uint64_t) hb << 32) | ha), wv, bit4);  // el quinto bit
            const __m512 dw = _mm512_insertf32x8(_mm512_set1_ps(f16(a.d)), _mm256_set1_ps(f16(b.d)), 1);
            for (int t = 0; t < NT; ++t) {
                const uint8_t * q = xq + ((size_t) p * NT + t) * kParQ5;
                const __m512i s = _mm512_dpbusd_epi32(_mm512_loadu_si512(q + 128), wv, _mm512_loadu_si512(q));
                const __m512 d = _mm512_mul_ps(dw, _mm512_loadu_ps((const float *) (q + 64)));
                acc[t] = _mm512_fmadd_ps(d, _mm512_cvtepi32_ps(s), acc[t]);
            }
        }
        guardar<NT>(acc, y, ldy, r);
    }
}

// ------------------------------------------------------------------------------------------- preparar la entrada
// De Q8_0 (ggml) al formato de filas_q8_0: bytes + 128 y la escala de cada bloque repetida en sus 8 carriles.
void preparar_q8_0(const uint8_t * src, uint8_t * dst, int64_t cols) {
    const BQ8_0 * b = (const BQ8_0 *) src;
    const __m512i signo = _mm512_set1_epi8((char) 0x80);
    for (int64_t p = 0; p < cols / 64; ++p) {
        uint8_t * o = dst + (size_t) p * kParQ8;
        const BQ8_0 & a = b[2 * p], & c = b[2 * p + 1];
        const __m512i v = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_loadu_si256((const __m256i *) a.qs)),
                                             _mm256_loadu_si256((const __m256i *) c.qs), 1);
        _mm512_storeu_si512(o, _mm512_xor_si512(v, signo));
        _mm512_storeu_ps(o + 64, _mm512_insertf32x8(_mm512_set1_ps(f16(a.d)), _mm256_set1_ps(f16(c.d)), 1));
    }
}
// De Q8_0 al formato de filas_q5_0: bytes tal cual, escalas por carril y -16 * (suma de cada 4 valores).
void preparar_q5_0(const uint8_t * src, uint8_t * dst, int64_t cols) {
    const BQ8_0 * b = (const BQ8_0 *) src;
    const __m512i uno = _mm512_set1_epi8(1);
    for (int64_t p = 0; p < cols / 64; ++p) {
        uint8_t * o = dst + (size_t) p * kParQ5;
        const BQ8_0 & a = b[2 * p], & c = b[2 * p + 1];
        const __m512i v = _mm512_inserti64x4(_mm512_castsi256_si512(_mm256_loadu_si256((const __m256i *) a.qs)),
                                             _mm256_loadu_si256((const __m256i *) c.qs), 1);
        _mm512_storeu_si512(o, v);
        _mm512_storeu_ps(o + 64, _mm512_insertf32x8(_mm512_set1_ps(f16(a.d)), _mm256_set1_ps(f16(c.d)), 1));
        const __m512i s4 = _mm512_dpbusd_epi32(_mm512_setzero_si512(), uno, v);  // suma de cada 4 (con signo)
        _mm512_storeu_si512(o + 128, _mm512_sub_epi32(_mm512_setzero_si512(), _mm512_slli_epi32(s4, 4)));
    }
}

size_t bytes_q8_K(int64_t cols) { return (size_t) (cols / 256) * sizeof(BQ8K); }
size_t bytes_q8_0(int64_t cols) { return (size_t) (cols / 64) * kParQ8; }
size_t bytes_q5_0(int64_t cols) { return (size_t) (cols / 64) * kParQ5; }

// Una tanda de k (1-8) tokens, ya intercalados por bloque (ver filas.hpp): así el núcleo los encuentra a distancias
// fijas y no gasta registros en punteros.
#define CECE_TANDA(nombre)                                                                                             \
    void nombre##_tanda(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, int k, float * y,     \
                        int64_t ldy) {                                                                                 \
        switch (k) {                                                                                                   \
            case 1: nombre<1>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            case 2: nombre<2>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            case 3: nombre<3>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            case 4: nombre<4>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            case 5: nombre<5>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            case 6: nombre<6>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            case 7: nombre<7>(cols, w, bw, nr, xq, y, ldy); break;                                                     \
            default: nombre<8>(cols, w, bw, nr, xq, y, ldy); break;                                                    \
        }                                                                                                              \
    }
CECE_TANDA(filas_q4_K)
CECE_TANDA(filas_q6_K)
CECE_TANDA(filas_q8_0)
CECE_TANDA(filas_q5_0)
#undef CECE_TANDA

}  // namespace

const KernelFilas * filas_para(Tipo t) {
    static const KernelFilas q4k {Tipo::Q8_K, 256, bytes_q8_K, sizeof(BQ8K), nullptr, filas_q4_K_tanda};
    static const KernelFilas q6k {Tipo::Q8_K, 256, bytes_q8_K, sizeof(BQ8K), nullptr, filas_q6_K_tanda};
    static const KernelFilas q80 {Tipo::Q8_0, 64, bytes_q8_0, kParQ8, preparar_q8_0, filas_q8_0_tanda};
    static const KernelFilas q50 {Tipo::Q8_0, 64, bytes_q5_0, kParQ5, preparar_q5_0, filas_q5_0_tanda};
    switch (t) {
        case Tipo::Q4_K: return &q4k;
        case Tipo::Q6_K: return &q6k;
        case Tipo::Q8_0: return &q80;
        case Tipo::Q5_0: return &q50;
        default: return nullptr;
    }
}

}  // namespace cece::nucleo::avx512
