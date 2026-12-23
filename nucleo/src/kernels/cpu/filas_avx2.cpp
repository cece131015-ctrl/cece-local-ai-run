// filas_avx2.cpp - lo mismo que filas_avx512.cpp para las CPU sin AVX-512 (Ryzen hasta Zen 3, Intel N100/N150, Core de
// 12.ª a 14.ª): filas de pesos cuantizados por tandas de hasta 8 tokens, con AVX2.
//
// Sin esto cada fila era una llamada aparte (cuantas más filas, más llamadas) y nadie pedía a la caché la fila
// siguiente.  Las sumas enteras son exactamente las de ggml; un token da el mismo resultado, bit a bit, solo o en una
// tanda (la escritura especulativa comprueba en tandas).
#include "filas.hpp"

#include <immintrin.h>

#include <algorithm>
#include <cstring>

namespace cece::nucleo::avx2 {
namespace {

struct BQ8K { float d; int8_t qs[256]; int16_t bsums[16]; };
struct BQ4K { uint16_t d, dmin; uint8_t scales[12]; uint8_t qs[128]; };
struct BQ6K { uint8_t ql[128]; uint8_t qh[64]; int8_t scales[16]; uint16_t d; };
struct BQ8_0 { uint16_t d; int8_t qs[32]; };
struct BQ5_0 { uint16_t d; uint8_t qh[4]; uint8_t qs[16]; };
static_assert(sizeof(BQ8K) == 292 && sizeof(BQ4K) == 144 && sizeof(BQ6K) == 210 && sizeof(BQ8_0) == 34 && sizeof(BQ5_0) == 22);

inline float f16(uint16_t h) { return _mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128((int) h))); }

// La suma final de un token: siempre en el mismo orden, vaya solo o en una tanda.
inline float sumar(__m256 v) {
    const __m128 a = _mm_add_ps(_mm256_castps256_ps128(v), _mm256_extractf128_ps(v, 1));
    const __m128 b = _mm_add_ps(a, _mm_movehl_ps(a, a));
    return _mm_cvtss_f32(_mm_add_ss(b, _mm_shuffle_ps(b, b, 1)));
}

inline void adelantar(const uint8_t * p, size_t bytes) {
    for (size_t o = 0; o < bytes; o += 64) _mm_prefetch((const char *) (p + o), _MM_HINT_T0);
}

inline __m256i cargar(const void * p) { return _mm256_loadu_si256((const __m256i *) p); }

// Las 8 escalas y los 8 mínimos de 6 bits de un bloque Q4_K, en bytes [sc0..sc7, m0..m7] (ver filas_avx512.cpp).
inline __m128i escalas_q4k(const uint8_t * sc12) {
    const __m128i v = _mm_loadu_si128((const __m128i *) sc12);
    const __m128i a = _mm_shuffle_epi32(v, _MM_SHUFFLE(2, 1, 2, 0));
    const __m128i b = _mm_shuffle_epi32(v, _MM_SHUFFLE(1, 1, 0, 0));
    const __m128i lo = _mm_and_si128(_mm_srlv_epi32(a, _mm_set_epi32(4, 0, 0, 0)),
                                     _mm_set_epi32(0x0f0f0f0f, 0x3f3f3f3f, 0x0f0f0f0f, 0x3f3f3f3f));
    const __m128i hi = _mm_and_si128(_mm_srli_epi32(b, 2), _mm_set_epi32(0x30303030, 0, 0x30303030, 0));
    return _mm_or_si128(lo, hi);
}

// ------------------------------------------------------------------------------------------------ Q4_K x Q8_K
template <int NT>
void filas_q4_K(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const int nb = (int) (cols / 256);
    const __m256i m4 = _mm256_set1_epi8(0x0F);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const BQ4K * x = (const BQ4K *) (w + (size_t) r * bw);
        adelantar((const uint8_t *) x + dist, bw);
        __m256 acc[NT];
        for (int t = 0; t < NT; ++t) acc[t] = _mm256_setzero_ps();
        for (int i = 0; i < nb; ++i) {
            const __m128i sm = escalas_q4k(x[i].scales);
            // cada escala, repetida en los 16 carriles de int16 de su tramo de 32 valores
            const __m256i sc = _mm256_broadcastsi128_si256(_mm_cvtepu8_epi16(sm));
            const __m256i mins = _mm256_shuffle_epi8(_mm256_permute4x64_epi64(_mm256_castsi128_si256(_mm_cvtepu8_epi16(_mm_srli_si128(sm, 8))),
                                                                              _MM_SHUFFLE(1, 1, 0, 0)),
                                                     _mm256_setr_epi8(0, 1, 0, 1, 2, 3, 2, 3, 4, 5, 4, 5, 6, 7, 6, 7, 0, 1, 0, 1, 2, 3, 2, 3, 4, 5,
                                                                      4, 5, 6, 7, 6, 7));
            const __m256 dx = _mm256_set1_ps(f16(x[i].d)), mx = _mm256_set1_ps(-f16(x[i].dmin));
            __m256i s[NT];
            for (int t = 0; t < NT; ++t) s[t] = _mm256_setzero_si256();
#define CECE_TRAMO(j)                                                                                                  \
    {                                                                                                                  \
        const __m256i q = cargar(x[i].qs + 32 * (j));                                                                  \
        const __m256i lo = _mm256_and_si256(q, m4), hi = _mm256_and_si256(_mm256_srli_epi16(q, 4), m4);                \
        const __m256i sl = _mm256_shuffle_epi8(sc, _mm256_set1_epi16((short) ((4 * (j) + 1) * 256 + 4 * (j))));       \
        const __m256i sh = _mm256_shuffle_epi8(sc, _mm256_set1_epi16((short) ((4 * (j) + 3) * 256 + 4 * (j) + 2)));   \
        for (int t = 0; t < NT; ++t) {                                                                                 \
            const int8_t * v = ((const BQ8K *) xq + (size_t) i * NT + t)->qs + 64 * (j);                               \
            const __m256i a = _mm256_madd_epi16(sl, _mm256_maddubs_epi16(lo, cargar(v)));                              \
            const __m256i b = _mm256_madd_epi16(sh, _mm256_maddubs_epi16(hi, cargar(v + 32)));                         \
            s[t] = _mm256_add_epi32(s[t], _mm256_add_epi32(a, b));                                                     \
        }                                                                                                              \
    }
            CECE_TRAMO(0)
            CECE_TRAMO(1)
            CECE_TRAMO(2)
            CECE_TRAMO(3)
#undef CECE_TRAMO
            for (int t = 0; t < NT; ++t) {
                const BQ8K * q = (const BQ8K *) xq + (size_t) i * NT + t;
                const __m256i pm = _mm256_madd_epi16(mins, cargar(q->bsums));
                const __m256 f = _mm256_fmadd_ps(_mm256_cvtepi32_ps(pm), mx, _mm256_mul_ps(_mm256_cvtepi32_ps(s[t]), dx));
                acc[t] = _mm256_fmadd_ps(f, _mm256_set1_ps(q->d), acc[t]);
            }
        }
        for (int t = 0; t < NT; ++t) y[t * ldy + r] = sumar(acc[t]);
    }
}

// ------------------------------------------------------------------------------------------------ Q6_K x Q8_K
#define CECE_16(a) a, a + 1, a, a + 1, a, a + 1, a, a + 1, a, a + 1, a, a + 1, a, a + 1, a, a + 1
alignas(32) const int8_t kIdx6[4][32] = {
    {CECE_16(0), CECE_16(2)}, {CECE_16(4), CECE_16(6)}, {CECE_16(8), CECE_16(10)}, {CECE_16(12), CECE_16(14)}};
#undef CECE_16

template <int NT>
void filas_q6_K(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const int nb = (int) (cols / 256);
    const __m256i m4 = _mm256_set1_epi8(0x0F), m2 = _mm256_set1_epi8(3);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const BQ6K * x = (const BQ6K *) (w + (size_t) r * bw);
        adelantar((const uint8_t *) x + dist, bw);
        __m256 acc[NT];
        for (int t = 0; t < NT; ++t) acc[t] = _mm256_setzero_ps();
        for (int i = 0; i < nb; ++i) {
            const __m128i sc8 = _mm_loadu_si128((const __m128i *) x[i].scales);
            const __m256i sc16 = _mm256_cvtepi8_epi16(sc8);
            const __m256 dx = _mm256_set1_ps(f16(x[i].d));
            __m256i s[NT];
            for (int t = 0; t < NT; ++t) {
                // el -32 de cada valor: 32 * suma(escala * suma de 16 valores de la entrada)
                const BQ8K * q = (const BQ8K *) xq + (size_t) i * NT + t;
                s[t] = _mm256_sub_epi32(_mm256_setzero_si256(), _mm256_slli_epi32(_mm256_madd_epi16(sc16, cargar(q->bsums)), 5));
            }
            for (int h = 0; h < 2; ++h) {
                const __m256i sm = h ? _mm256_permute4x64_epi64(sc16, _MM_SHUFFLE(3, 2, 3, 2)) : _mm256_permute4x64_epi64(sc16, _MM_SHUFFLE(1, 0, 1, 0));
                const __m256i l0 = cargar(x[i].ql + 64 * h), l1 = cargar(x[i].ql + 64 * h + 32), qh = cargar(x[i].qh + 32 * h);
                const __m256i v[4] = {
                    _mm256_or_si256(_mm256_and_si256(l0, m4), _mm256_slli_epi16(_mm256_and_si256(qh, m2), 4)),
                    _mm256_or_si256(_mm256_and_si256(l1, m4), _mm256_slli_epi16(_mm256_and_si256(_mm256_srli_epi16(qh, 2), m2), 4)),
                    _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi16(l0, 4), m4),
                                    _mm256_slli_epi16(_mm256_and_si256(_mm256_srli_epi16(qh, 4), m2), 4)),
                    _mm256_or_si256(_mm256_and_si256(_mm256_srli_epi16(l1, 4), m4),
                                    _mm256_slli_epi16(_mm256_and_si256(_mm256_srli_epi16(qh, 6), m2), 4))};
                for (int j = 0; j < 4; ++j) {
                    // 16 valores con una escala y 16 con la siguiente
                    const __m256i e = _mm256_shuffle_epi8(sm, _mm256_load_si256((const __m256i *) kIdx6[j]));
                    for (int t = 0; t < NT; ++t) {
                        const int8_t * q = ((const BQ8K *) xq + (size_t) i * NT + t)->qs + 128 * h + 32 * j;
                        s[t] = _mm256_add_epi32(s[t], _mm256_madd_epi16(e, _mm256_maddubs_epi16(v[j], cargar(q))));
                    }
                }
            }
            for (int t = 0; t < NT; ++t) {
                const BQ8K * q = (const BQ8K *) xq + (size_t) i * NT + t;
                acc[t] = _mm256_fmadd_ps(_mm256_mul_ps(_mm256_cvtepi32_ps(s[t]), dx), _mm256_set1_ps(q->d), acc[t]);
            }
        }
        for (int t = 0; t < NT; ++t) y[t * ldy + r] = sumar(acc[t]);
    }
}

// ------------------------------------------------------------------------------- Q8_0 y Q5_0 x Q8_0 (la de ggml)
struct BPrep { float d; int8_t qs[32]; };
static_assert(sizeof(BPrep) == 36);

inline __m256 pares(__m256i wv, __m256i wa, __m256i q) {  // suma de productos con signo, de 4 en 4 (wa = |wv|)
    const __m256i p = _mm256_maddubs_epi16(wa, _mm256_sign_epi8(q, wv));
    return _mm256_cvtepi32_ps(_mm256_madd_epi16(p, _mm256_set1_epi16(1)));
}

// Dos acumuladores por token (bloques pares e impares): la suma de floats no espera a la anterior.
template <int NT, class Desempaquetar>
inline void filas_q8(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy, size_t bloque,
                     Desempaquetar && des) {
    const int nb = (int) (cols / 32);
    const size_t dist = std::max<size_t>(1536, bw);
    for (int r = 0; r < nr; ++r) {
        const uint8_t * x = w + (size_t) r * bw;
        adelantar(x + dist, bw);
        __m256 a[NT], b[NT];
        for (int t = 0; t < NT; ++t) a[t] = b[t] = _mm256_setzero_ps();
        auto paso = [&](int i, __m256 (&acc)[NT]) {
            const uint8_t * p = x + (size_t) i * bloque;
            uint16_t h;
            std::memcpy(&h, p, 2);
            const __m256i wv = des(p), wa = _mm256_sign_epi8(wv, wv);
            const __m256 d = _mm256_set1_ps(f16(h));
            for (int t = 0; t < NT; ++t) {
                const BPrep * q = (const BPrep *) xq + (size_t) i * NT + t;
                acc[t] = _mm256_fmadd_ps(_mm256_mul_ps(d, _mm256_broadcast_ss(&q->d)), pares(wv, wa, cargar(q->qs)), acc[t]);
            }
        };
        int i = 0;
        for (; i + 1 < nb; i += 2) {
            paso(i, a);
            paso(i + 1, b);
        }
        if (i < nb) paso(i, a);
        for (int t = 0; t < NT; ++t) y[t * ldy + r] = sumar(_mm256_add_ps(a[t], b[t]));
    }
}

template <int NT>
void filas_q8_0(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    filas_q8<NT>(cols, w, bw, nr, xq, y, ldy, sizeof(BQ8_0), [](const uint8_t * p) { return cargar(p + 2); });
}

template <int NT>
void filas_q5_0(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, float * y, int64_t ldy) {
    const __m128i m4 = _mm_set1_epi8(0x0F);
    const __m256i reparte = _mm256_setr_epi8(0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 3);
    const __m256i bits = _mm256_set1_epi64x((long long) 0x8040201008040201ULL), alto = _mm256_set1_epi8((char) 0xF0);
    filas_q8<NT>(cols, w, bw, nr, xq, y, ldy, sizeof(BQ5_0), [&](const uint8_t * p) {
        const __m128i q4 = _mm_loadu_si128((const __m128i *) (p + 6));
        const __m256i n = _mm256_inserti128_si256(_mm256_castsi128_si256(_mm_and_si128(q4, m4)), _mm_and_si128(_mm_srli_epi16(q4, 4), m4), 1);
        int32_t qh;
        std::memcpy(&qh, p + 2, 4);
        // sin el quinto bit, el valor es negativo (-16 + 4 bits): los bits altos a 1
        const __m256i b = _mm256_and_si256(_mm256_shuffle_epi8(_mm256_set1_epi32(qh), reparte), bits);
        return _mm256_or_si256(n, _mm256_andnot_si256(_mm256_cmpeq_epi8(b, bits), alto));
    });
}

// De Q8_0 a lo que leen filas_q8_0 y filas_q5_0: los mismos bytes y la escala ya en float.
void preparar_q8(const uint8_t * src, uint8_t * dst, int64_t cols) {
    const BQ8_0 * b = (const BQ8_0 *) src;
    for (int64_t i = 0; i < cols / 32; ++i) {
        BPrep o;
        o.d = f16(b[i].d);
        std::memcpy(o.qs, b[i].qs, 32);
        std::memcpy(dst + (size_t) i * sizeof o, &o, sizeof o);
    }
}

size_t bytes_q8_K(int64_t cols) { return (size_t) (cols / 256) * sizeof(BQ8K); }
size_t bytes_q8_0(int64_t cols) { return (size_t) (cols / 32) * sizeof(BPrep); }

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
    static const KernelFilas q80 {Tipo::Q8_0, 32, bytes_q8_0, sizeof(BPrep), preparar_q8, filas_q8_0_tanda};
    static const KernelFilas q50 {Tipo::Q8_0, 32, bytes_q8_0, sizeof(BPrep), preparar_q8, filas_q5_0_tanda};
    switch (t) {
        case Tipo::Q4_K: return &q4k;
        case Tipo::Q6_K: return &q6k;
        case Tipo::Q8_0: return &q80;
        case Tipo::Q5_0: return &q50;
        default: return nullptr;
    }
}

}  // namespace cece::nucleo::avx2
