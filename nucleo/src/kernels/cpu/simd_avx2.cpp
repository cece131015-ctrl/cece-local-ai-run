// simd_avx2.cpp - las operaciones en float del motor con AVX2 + FMA (producto, softmax, atención por bloques).
// Se compila solo con -mavx2 -mfma y se usa solo si la CPU lo tiene; el resto del motor queda para cualquier x86-64.
// La exponencial vectorial es una COPIA de ggml-cpu/vec.h (ggml_v_expf, llama.cpp, licencia MIT) y el softmax sigue
// a ggml_vec_soft_max_f32 (ggml-cpu/vec.cpp): suma en double, como ggml.
#include "simd.hpp"

#include <immintrin.h>

#include <algorithm>
#include <cmath>

#ifndef CECE_NS_SIMD
#define CECE_NS_SIMD avx2  // simd_avx512.cpp lo compila otra vez como avx512
#endif
namespace cece::nucleo::CECE_NS_SIMD {
namespace {

// ---- COPIA de ggml-cpu/vec.h (MIT): exp de 8 floats
inline static __m256 ggml_v_expf(__m256 x) {
  const __m256 r = _mm256_set1_ps(0x1.8p23f);
  const __m256 z = _mm256_fmadd_ps(x, _mm256_set1_ps(0x1.715476p+0f), r);
  const __m256 n = _mm256_sub_ps(z, r);
  const __m256 b = _mm256_fnmadd_ps(n, _mm256_set1_ps(0x1.7f7d1cp-20f),
                                    _mm256_fnmadd_ps(n, _mm256_set1_ps(0x1.62e4p-1f), x));
  const __m256i e = _mm256_slli_epi32(_mm256_castps_si256(z), 23);
  const __m256 k = _mm256_castsi256_ps(
      _mm256_add_epi32(e, _mm256_castps_si256(_mm256_set1_ps(1))));
  const __m256i c = _mm256_castps_si256(
      _mm256_cmp_ps(_mm256_andnot_ps(_mm256_set1_ps(-0.f), n),
                    _mm256_set1_ps(126), _CMP_GT_OQ));
  const __m256 u = _mm256_mul_ps(b, b);
  const __m256 j = _mm256_fmadd_ps(_mm256_fmadd_ps(_mm256_fmadd_ps(_mm256_set1_ps(0x1.0e4020p-7f), b,
                                                                   _mm256_set1_ps(0x1.573e2ep-5f)), u,
                                                   _mm256_fmadd_ps(_mm256_set1_ps(0x1.555e66p-3f), b,
                                                                   _mm256_set1_ps(0x1.fffdb6p-2f))),
                                   u, _mm256_mul_ps(_mm256_set1_ps(0x1.ffffecp-1f), b));
  if (!_mm256_movemask_ps(_mm256_castsi256_ps(c)))
    return _mm256_fmadd_ps(j, k, k);
  const __m256i g = _mm256_and_si256(
      _mm256_castps_si256(_mm256_cmp_ps(n, _mm256_setzero_ps(), _CMP_LE_OQ)),
      _mm256_set1_epi32(0x82000000u));
  const __m256 s1 =
      _mm256_castsi256_ps(_mm256_add_epi32(g, _mm256_set1_epi32(0x7f000000u)));
  const __m256 s2 = _mm256_castsi256_ps(_mm256_sub_epi32(e, g));
  const __m256i d = _mm256_castps_si256(
      _mm256_cmp_ps(_mm256_andnot_ps(_mm256_set1_ps(-0.f), n),
                    _mm256_set1_ps(192), _CMP_GT_OQ));
  return _mm256_or_ps(
      _mm256_and_ps(_mm256_castsi256_ps(d), _mm256_mul_ps(s1, s1)),
      _mm256_andnot_ps(
          _mm256_castsi256_ps(d),
          _mm256_or_ps(
              _mm256_and_ps(_mm256_castsi256_ps(c),
                            _mm256_mul_ps(_mm256_fmadd_ps(s2, j, s2), s1)),
              _mm256_andnot_ps(_mm256_castsi256_ps(c), _mm256_fmadd_ps(k, j, k)))));
}


inline float suma8(__m256 v) {
    __m128 s = _mm_add_ps(_mm256_extractf128_ps(v, 1), _mm256_castps256_ps128(v));
    s = _mm_add_ps(s, _mm_movehl_ps(s, s));
    s = _mm_add_ss(s, _mm_movehdup_ps(s));
    return _mm_cvtss_f32(s);
}

}  // namespace

float producto(const float * a, const float * b, int64_t n) {
    __m256 s0 = _mm256_setzero_ps(), s1 = _mm256_setzero_ps(), s2 = _mm256_setzero_ps(), s3 = _mm256_setzero_ps();
    int64_t i = 0;
    for (; i + 32 <= n; i += 32) {
        s0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), s0);
        s1 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 8), _mm256_loadu_ps(b + i + 8), s1);
        s2 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 16), _mm256_loadu_ps(b + i + 16), s2);
        s3 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 24), _mm256_loadu_ps(b + i + 24), s3);
    }
    for (; i + 8 <= n; i += 8) s0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), s0);
    float s = suma8(_mm256_add_ps(_mm256_add_ps(s0, s1), _mm256_add_ps(s2, s3)));
    for (; i < n; ++i) s += a[i] * b[i];
    return s;
}

// SiLU(g)·u de 8 en 8 (ggml_v_silu de ggml-cpu/vec.h): x / (1 + e^-x) con la exponencial vectorial.  Mismo código de
// 256 bits con y sin AVX-512, para que las dos versiones den los mismos números.
void silu_por(const float * g, const float * u, float * d, int64_t n) {
    const __m256 uno = _mm256_set1_ps(1.0f), menos = _mm256_set1_ps(-0.0f);
    int64_t i = 0;
    for (; i + 8 <= n; i += 8) {
        const __m256 x = _mm256_loadu_ps(g + i);
        const __m256 s = _mm256_div_ps(x, _mm256_add_ps(uno, ggml_v_expf(_mm256_xor_ps(x, menos))));
        _mm256_storeu_ps(d + i, _mm256_mul_ps(s, _mm256_loadu_ps(u + i)));
    }
    for (; i < n; ++i) d[i] = g[i] / (1.0f + std::exp(-g[i])) * u[i];
}

void softmax(float * x, int64_t n) {
    float m = -INFINITY;
    for (int64_t i = 0; i < n; ++i) m = std::max(m, x[i]);
    double s = 0;
    int64_t i = 0;
    const __m256 vm = _mm256_set1_ps(m);
    for (; i + 8 <= n; i += 8) {
        const __m256 v = ggml_v_expf(_mm256_sub_ps(_mm256_loadu_ps(x + i), vm));
        _mm256_storeu_ps(x + i, v);
        s += (double) suma8(v);
    }
    for (; i < n; ++i) {
        const float e = x[i] == -INFINITY ? 0.0f : std::exp(x[i] - m);
        x[i] = e;
        s += e;
    }
    const __m256 inv = _mm256_set1_ps((float) (1.0 / s));
    i = 0;
    for (; i + 8 <= n; i += 8) _mm256_storeu_ps(x + i, _mm256_mul_ps(_mm256_loadu_ps(x + i), inv));
    const float fi = (float) (1.0 / s);
    for (; i < n; ++i) x[i] *= fi;
}

// Varias consultas que comparten la misma K/V (cabezas de un grupo GQA y varios tokens): cada fila de K y de V se
// lee una vez para todas.  npos[i]: posiciones que ve la consulta i (causal).  p: nq * max(npos) floats.
#if defined(__AVX512F__)
namespace {
// 16 vectores (uno por fila, 16 sumas parciales cada uno) -> un vector con la suma de cada fila, en orden.  Sumar
// "en árbol" así cuesta ~3 instrucciones por fila (sumar cada vector por separado, ~8).
inline __m512 sumar16(const __m512 * v) {
    __m512 s1[8], s2[4];
    for (int i = 0; i < 8; ++i)  // por bloque de 128 bits: [a0+a2, b0+b2, a1+a3, b1+b3]
        s1[i] = _mm512_add_ps(_mm512_unpacklo_ps(v[2 * i], v[2 * i + 1]), _mm512_unpackhi_ps(v[2 * i], v[2 * i + 1]));
    for (int i = 0; i < 4; ++i) {  // por bloque: las 4 filas 4i..4i+3
        const __m512d a = _mm512_castps_pd(s1[2 * i]), b = _mm512_castps_pd(s1[2 * i + 1]);
        s2[i] = _mm512_add_ps(_mm512_castpd_ps(_mm512_unpacklo_pd(a, b)), _mm512_castpd_ps(_mm512_unpackhi_pd(a, b)));
    }
    // y los 4 bloques de 128 bits de cada s2[i], sumados en el bloque i del resultado
    const __m512 u01 = _mm512_add_ps(_mm512_shuffle_f32x4(s2[0], s2[1], _MM_SHUFFLE(2, 0, 2, 0)),
                                     _mm512_shuffle_f32x4(s2[0], s2[1], _MM_SHUFFLE(3, 1, 3, 1)));
    const __m512 u23 = _mm512_add_ps(_mm512_shuffle_f32x4(s2[2], s2[3], _MM_SHUFFLE(2, 0, 2, 0)),
                                     _mm512_shuffle_f32x4(s2[2], s2[3], _MM_SHUFFLE(3, 1, 3, 1)));
    return _mm512_add_ps(_mm512_shuffle_f32x4(u01, u23, _MM_SHUFFLE(2, 0, 2, 0)), _mm512_shuffle_f32x4(u01, u23, _MM_SHUFFLE(3, 1, 3, 1)));
}
}  // namespace

// ⚡ AVX-512: las puntuaciones salen de 16 filas de K a la vez (16 acumuladores de 16 floats por consulta y una suma
// en árbol al final), sin sumar cada producto por separado; la salida recorre V con 64 valores por consulta en
// registros.  Unas 2-3 veces menos instrucciones que con AVX2.
void atencion_grupo(const float * const * qs, const int64_t * npos, int nq, const float * K, int64_t ld_k, const float * V,
                    int64_t ld_v, int64_t d_k, int64_t d_v, float escala, float * const * sal, float * p) {
    int64_t maxp = 0;
    for (int i = 0; i < nq; ++i) maxp = std::max(maxp, npos[i]);
    const int64_t dk16 = d_k & ~(int64_t) 15;
    const __mmask16 resto_k = (__mmask16) ((1u << (d_k - dk16)) - 1u);
    const __m512 vesc = _mm512_set1_ps(escala);
    for (int64_t j0 = 0; j0 < maxp; j0 += 16) {
        const int64_t cnt = std::min<int64_t>(16, maxp - j0);
        const float * filas[16];
        for (int r = 0; r < 16; ++r) filas[r] = K + (j0 + std::min<int64_t>(r, cnt - 1)) * ld_k;  // las de más repiten la última
        // las 16 filas siguientes, pedidas ya a la memoria
        if (j0 + 16 < maxp)
            for (int64_t r = j0 + 16; r < std::min<int64_t>(maxp, j0 + 32); ++r)
                for (int64_t d = 0; d < d_k; d += 16) _mm_prefetch((const char *) (K + r * ld_k + d), _MM_HINT_T0);
        for (int i = 0; i < nq; ++i) {
            if (j0 >= npos[i]) continue;
            const float * q = qs[i];
            __m512 acc[16];
            for (int r = 0; r < 16; ++r) acc[r] = _mm512_setzero_ps();
            int64_t d = 0;
            for (; d < dk16; d += 16) {
                const __m512 qv = _mm512_loadu_ps(q + d);
                for (int r = 0; r < 16; ++r) acc[r] = _mm512_fmadd_ps(qv, _mm512_loadu_ps(filas[r] + d), acc[r]);
            }
            if (resto_k) {
                const __m512 qv = _mm512_maskz_loadu_ps(resto_k, q + d);
                for (int r = 0; r < 16; ++r) acc[r] = _mm512_fmadd_ps(qv, _mm512_maskz_loadu_ps(resto_k, filas[r] + d), acc[r]);
            }
            const __m512 sc = _mm512_mul_ps(sumar16(acc), vesc);
            const int64_t validas = std::min<int64_t>(cnt, npos[i] - j0);
            _mm512_mask_storeu_ps(p + i * maxp + j0, (__mmask16) ((1u << validas) - 1u), sc);
        }
    }
    for (int i = 0; i < nq; ++i) softmax(p + i * maxp, npos[i]);
    // salida: 64 valores de 4 consultas en registros (16 acumuladores), recorriendo las filas de V
    for (int i0 = 0; i0 < nq; i0 += 4) {
        const int c = std::min(4, nq - i0);
        int64_t lim = 0;
        for (int i = 0; i < c; ++i) lim = std::max(lim, npos[i0 + i]);
        for (int64_t d = 0; d < d_v; d += 64) {
            const int64_t w = std::min<int64_t>(64, d_v - d);
            __mmask16 m[4];
            for (int u = 0; u < 4; ++u) {
                const int64_t x = std::max<int64_t>(0, std::min<int64_t>(16, w - 16 * u));
                m[u] = (__mmask16) (x >= 16 ? 0xffffu : ((1u << x) - 1u));
            }
            __m512 acc[4][4];
            for (int i = 0; i < 4; ++i)
                for (int u = 0; u < 4; ++u) acc[i][u] = _mm512_setzero_ps();
            for (int64_t j = 0; j < lim; ++j) {
                const float * vj = V + j * ld_v + d;
                _mm_prefetch((const char *) (vj + 16 * ld_v), _MM_HINT_T0);
                if (w > 16) _mm_prefetch((const char *) (vj + 16 * ld_v + 16), _MM_HINT_T0);
                if (w > 32) _mm_prefetch((const char *) (vj + 16 * ld_v + 32), _MM_HINT_T0);
                if (w > 48) _mm_prefetch((const char *) (vj + 16 * ld_v + 48), _MM_HINT_T0);
                __m512 v[4];
                for (int u = 0; u < 4; ++u) v[u] = _mm512_maskz_loadu_ps(m[u], vj + 16 * u);
                for (int i = 0; i < c; ++i) {
                    if (j >= npos[i0 + i]) continue;
                    const __m512 pj = _mm512_set1_ps(p[(i0 + i) * maxp + j]);
                    for (int u = 0; u < 4; ++u) acc[i][u] = _mm512_fmadd_ps(pj, v[u], acc[i][u]);
                }
            }
            for (int i = 0; i < c; ++i)
                for (int u = 0; u < 4; ++u) _mm512_mask_storeu_ps(sal[i0 + i] + d + 16 * u, m[u], acc[i][u]);
        }
    }
}
#else
void atencion_grupo(const float * const * qs, const int64_t * npos, int nq, const float * K, int64_t ld_k, const float * V,
                    int64_t ld_v, int64_t d_k, int64_t d_v, float escala, float * const * sal, float * p) {
    int64_t maxp = 0;
    for (int i = 0; i < nq; ++i) maxp = std::max(maxp, npos[i]);
    // puntuaciones: 4 consultas a la vez contra cada fila de K
    for (int i0 = 0; i0 < nq; i0 += 4) {
        const int c = std::min(4, nq - i0);
        int64_t lim = 0;
        for (int i = 0; i < c; ++i) lim = std::max(lim, npos[i0 + i]);
        for (int64_t j = 0; j < lim; ++j) {
            const float * kj = K + j * ld_k;
            // ⚡ La fila de K que toca dentro de 8: con filas salteadas (cabezas de K intercaladas) el procesador no la
            // pide solo y esperaría a la memoria en cada fila.
            for (int64_t d = 0; d < d_k; d += 16) _mm_prefetch((const char *) (kj + 8 * ld_k + d), _MM_HINT_T0);
            __m256 a0 = _mm256_setzero_ps(), a1 = _mm256_setzero_ps(), a2 = _mm256_setzero_ps(), a3 = _mm256_setzero_ps();
            int64_t d = 0;
            for (; d + 8 <= d_k; d += 8) {
                const __m256 k8 = _mm256_loadu_ps(kj + d);
                a0 = _mm256_fmadd_ps(_mm256_loadu_ps(qs[i0] + d), k8, a0);
                if (c > 1) a1 = _mm256_fmadd_ps(_mm256_loadu_ps(qs[i0 + 1] + d), k8, a1);
                if (c > 2) a2 = _mm256_fmadd_ps(_mm256_loadu_ps(qs[i0 + 2] + d), k8, a2);
                if (c > 3) a3 = _mm256_fmadd_ps(_mm256_loadu_ps(qs[i0 + 3] + d), k8, a3);
            }
            float r[4] = {suma8(a0), suma8(a1), suma8(a2), suma8(a3)};
            for (; d < d_k; ++d)
                for (int i = 0; i < c; ++i) r[i] += qs[i0 + i][d] * kj[d];
            for (int i = 0; i < c; ++i)
                if (j < npos[i0 + i]) p[(i0 + i) * maxp + j] = r[i] * escala;
        }
    }
    for (int i = 0; i < nq; ++i) softmax(p + i * maxp, npos[i]);
    // salida: bloques de 32 valores de 4 consultas en registros, recorriendo las filas de V
    for (int i0 = 0; i0 < nq; i0 += 4) {
        const int c = std::min(4, nq - i0);
        int64_t lim = 0;
        for (int i = 0; i < c; ++i) lim = std::max(lim, npos[i0 + i]);
        int64_t d = 0;
        for (; d + 32 <= d_v; d += 32) {
            __m256 acc[4][4];
            for (int i = 0; i < 4; ++i)
                for (int u = 0; u < 4; ++u) acc[i][u] = _mm256_setzero_ps();
            for (int64_t j = 0; j < lim; ++j) {
                const float * vj = V + j * ld_v + d;
                _mm_prefetch((const char *) (vj + 16 * ld_v), _MM_HINT_T0);
                _mm_prefetch((const char *) (vj + 16 * ld_v + 16), _MM_HINT_T0);
                const __m256 v0 = _mm256_loadu_ps(vj), v1 = _mm256_loadu_ps(vj + 8), v2 = _mm256_loadu_ps(vj + 16), v3 = _mm256_loadu_ps(vj + 24);
                for (int i = 0; i < c; ++i) {
                    if (j >= npos[i0 + i]) continue;
                    const __m256 pj = _mm256_set1_ps(p[(i0 + i) * maxp + j]);
                    acc[i][0] = _mm256_fmadd_ps(pj, v0, acc[i][0]);
                    acc[i][1] = _mm256_fmadd_ps(pj, v1, acc[i][1]);
                    acc[i][2] = _mm256_fmadd_ps(pj, v2, acc[i][2]);
                    acc[i][3] = _mm256_fmadd_ps(pj, v3, acc[i][3]);
                }
            }
            for (int i = 0; i < c; ++i)
                for (int u = 0; u < 4; ++u) _mm256_storeu_ps(sal[i0 + i] + d + u * 8, acc[i][u]);
        }
        for (; d < d_v; ++d)
            for (int i = 0; i < c; ++i) {
                float s = 0;
                for (int64_t j = 0; j < npos[i0 + i]; ++j) s += p[(i0 + i) * maxp + j] * V[j * ld_v + d];
                sal[i0 + i][d] = s;
            }
    }
}
#endif

// Q8_K como quantize_row_q8_K_ref de ggml (el que usa x86) pero con AVX2: mismos bytes (misma escala, redondeo al
// par más cercano y el mismo "max" con signo: el primero con el mayor valor absoluto).
void cuantizar_q8_K(const float * x, void * vy, int64_t k) {
    struct Bloque {
        float d;
        int8_t qs[256];
        int16_t bsums[16];
    };
    static_assert(sizeof(Bloque) == 292, "block_q8_K");
    Bloque * y = (Bloque *) vy;
    const int64_t nb = k / 256;
    const __m256 sin_signo = _mm256_castsi256_ps(_mm256_set1_epi32(0x7fffffff));
    const __m256i orden = _mm256_setr_epi32(0, 4, 1, 5, 2, 6, 3, 7);
    const __m256i tope = _mm256_set1_epi32(127);
    for (int64_t i = 0; i < nb; ++i, x += 256) {
        __m256 m = _mm256_setzero_ps();
        for (int j = 0; j < 256; j += 8) m = _mm256_max_ps(_mm256_and_ps(_mm256_loadu_ps(x + j), sin_signo), m);  // NaN: se ignora
        __m128 h = _mm_max_ps(_mm256_extractf128_ps(m, 1), _mm256_castps256_ps128(m));
        h = _mm_max_ps(h, _mm_movehl_ps(h, h));
        h = _mm_max_ss(h, _mm_movehdup_ps(h));
        const float amax = _mm_cvtss_f32(h);
        if (!(amax > 0.0f)) {
            y[i].d = 0;
            std::fill(y[i].qs, y[i].qs + 256, (int8_t) 0);
            std::fill(y[i].bsums, y[i].bsums + 16, (int16_t) 0);
            continue;
        }
        float maxv = 0;
        for (int j = 0; j < 256; ++j)
            if (std::fabs(x[j]) == amax) {
                maxv = x[j];
                break;
            }
        const float iscale = -127.f / maxv;
        const __m256 is = _mm256_set1_ps(iscale);
        for (int j = 0; j < 256; j += 32) {
            __m256i v[4];
            for (int u = 0; u < 4; ++u)
                v[u] = _mm256_min_epi32(_mm256_cvtps_epi32(_mm256_mul_ps(is, _mm256_loadu_ps(x + j + u * 8))), tope);
            for (int u = 0; u < 2; ++u) {  // bsums de 16 en 16
                __m256i s = _mm256_add_epi32(v[2 * u], v[2 * u + 1]);
                __m128i t = _mm_add_epi32(_mm256_extracti128_si256(s, 1), _mm256_castsi256_si128(s));
                t = _mm_add_epi32(t, _mm_shuffle_epi32(t, 0x4e));
                t = _mm_add_epi32(t, _mm_shuffle_epi32(t, 0xb1));
                y[i].bsums[j / 16 + u] = (int16_t) _mm_cvtsi128_si32(t);
            }
            const __m256i p = _mm256_packs_epi16(_mm256_packs_epi32(v[0], v[1]), _mm256_packs_epi32(v[2], v[3]));
            _mm256_storeu_si256((__m256i *) (y[i].qs + j), _mm256_permutevar8x32_epi32(p, orden));
        }
        y[i].d = 1 / iscale;
    }
}

}  // namespace cece::nucleo::CECE_NS_SIMD
