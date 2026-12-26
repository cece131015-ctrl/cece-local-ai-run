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

#if defined(__AVX512F__)
// ---- COPIA de ggml-cpu/vec.h (MIT): exp de 16 floats
inline static __m512 ggml_v_expf(__m512 x) {
  const __m512 r = _mm512_set1_ps(0x1.8p23f);
  const __m512 z = _mm512_fmadd_ps(x, _mm512_set1_ps(0x1.715476p+0f), r);
  const __m512 n = _mm512_sub_ps(z, r);
  const __m512 b =
      _mm512_fnmadd_ps(n, _mm512_set1_ps(0x1.7f7d1cp-20f),
                       _mm512_fnmadd_ps(n, _mm512_set1_ps(0x1.62e4p-1f), x));
  const __mmask16 d =
      _mm512_cmp_ps_mask(_mm512_abs_ps(n), _mm512_set1_ps(192), _CMP_GT_OQ);
  const __m512 u = _mm512_mul_ps(b, b);
  const __m512 j = _mm512_fmadd_ps(
      _mm512_fmadd_ps(_mm512_fmadd_ps(_mm512_set1_ps(0x1.0e4020p-7f), b,
                                      _mm512_set1_ps(0x1.573e2ep-5f)),
                      u,
                      _mm512_fmadd_ps(_mm512_set1_ps(0x1.555e66p-3f), b,
                                      _mm512_set1_ps(0x1.fffdb6p-2f))),
      u,
      _mm512_fmadd_ps(_mm512_set1_ps(0x1.ffffecp-1f), b, _mm512_set1_ps(1.0F)));
  const __m512 res = _mm512_scalef_ps(j, n);
  if (_mm512_kortestz(d, d))
    return res;
  const __m512 zero = _mm512_setzero_ps();
  const __m512 alt = _mm512_mask_blend_ps(
      _mm512_cmp_ps_mask(n, zero, _CMP_LE_OQ), _mm512_set1_ps(INFINITY), zero);
  return _mm512_mask_blend_ps(d, res, alt);
}

void softmax(float * x, int64_t n) {
    __m512 mm = _mm512_set1_ps(-INFINITY);
    int64_t i = 0;
    for (; i + 16 <= n; i += 16) mm = _mm512_max_ps(mm, _mm512_loadu_ps(x + i));
    const __mmask16 resto = (__mmask16) ((1u << (n & 15)) - 1u);
    if (resto) mm = _mm512_mask_max_ps(mm, resto, mm, _mm512_maskz_loadu_ps(resto, x + i));
    const __m512 vm = _mm512_set1_ps(_mm512_reduce_max_ps(mm));
    __m512d s0 = _mm512_setzero_pd(), s1 = s0;  // (la suma, en double, como ggml)
    const auto sumar = [&](__m512 v) {
        s0 = _mm512_add_pd(s0, _mm512_cvtps_pd(_mm512_castps512_ps256(v)));
        s1 = _mm512_add_pd(s1, _mm512_cvtps_pd(_mm256_castpd_ps(_mm512_extractf64x4_pd(_mm512_castps_pd(v), 1))));
    };
    for (i = 0; i + 16 <= n; i += 16) {
        const __m512 v = ggml_v_expf(_mm512_sub_ps(_mm512_loadu_ps(x + i), vm));
        _mm512_storeu_ps(x + i, v);
        sumar(v);
    }
    if (resto) {
        const __m512 v = _mm512_maskz_mov_ps(resto, ggml_v_expf(_mm512_sub_ps(_mm512_maskz_loadu_ps(resto, x + i), vm)));
        _mm512_mask_storeu_ps(x + i, resto, v);
        sumar(v);
    }
    const __m512 inv = _mm512_set1_ps((float) (1.0 / _mm512_reduce_add_pd(_mm512_add_pd(s0, s1))));
    for (i = 0; i + 16 <= n; i += 16) _mm512_storeu_ps(x + i, _mm512_mul_ps(_mm512_loadu_ps(x + i), inv));
    if (resto) _mm512_mask_storeu_ps(x + i, resto, _mm512_mul_ps(_mm512_maskz_loadu_ps(resto, x + i), inv));
}
#else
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
#endif

// ---- la atención sobre la memoria K/V comprimida (vista_kv.hpp)
//
// Varias consultas que comparten la misma K/V (cabezas de un grupo GQA y varios tokens): cada fila de K y de V se trae de la
// RAM una vez para todas.  Va de 16 en 16 filas: se pasan a float en un trocito que cabe en la caché L1 y con eso se hacen
// las cuentas de todas las consultas.
namespace {
// Las filas [j0, j0 + cnt) en float (cnt <= 16; j0 múltiplo de 16), a `d` números una de otra.
inline const float * filas_kv(const VistaKV & x, int64_t j0, int64_t cnt, float * buf) {
    const uint8_t * b = x.bloques[j0 / kFilasKV] + x.ini;
    const int64_t r = j0 % kFilasKV, d = x.d;
    if (x.tipo == TipoKV::F32) return (const float *) b + r * d;
    if (x.tipo == TipoKV::F16) {
        const uint16_t * s = (const uint16_t *) b + r * d;
        const int64_t n = cnt * d;
        int64_t i = 0;
#if defined(__AVX512F__)
        for (; i + 16 <= n; i += 16) _mm512_storeu_ps(buf + i, _mm512_cvtph_ps(_mm256_loadu_si256((const __m256i *) (s + i))));
#endif
        for (; i + 8 <= n; i += 8) _mm256_storeu_ps(buf + i, _mm256_cvtph_ps(_mm_loadu_si128((const __m128i *) (s + i))));
        if (i < n) {
            uint16_t resto[8] = {0};
            float f[8];
            for (int64_t k = i; k < n; ++k) resto[k - i] = s[k];
            _mm256_storeu_ps(f, _mm256_cvtph_ps(_mm_loadu_si128((const __m128i *) resto)));
            for (int64_t k = i; k < n; ++k) buf[k] = f[k - i];
        }
        return buf;
    }
    const int8_t * s = (const int8_t *) b + r * d;
    const float * e = (const float *) (b + x.escalas) + r * x.grupos;
    if (d % kGrupoKV == 0) {  // lo normal: grupos enteros de 32, seguidos
        float * o = buf;
        for (int64_t g = 0, n = cnt * x.grupos; g < n; ++g, s += kGrupoKV, o += kGrupoKV) {
#if defined(__AVX512F__)
            const __m512 v = _mm512_set1_ps(e[g]);
            _mm512_storeu_ps(o, _mm512_mul_ps(v, _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(_mm_loadu_si128((const __m128i *) s)))));
            _mm512_storeu_ps(o + 16, _mm512_mul_ps(v, _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(_mm_loadu_si128((const __m128i *) (s + 16))))));
#else
            const __m256 v = _mm256_set1_ps(e[g]);
            const auto ocho = [&](int i) {
                _mm256_storeu_ps(o + i, _mm256_mul_ps(v, _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64((const __m128i *) (s + i))))));
            };
            ocho(0); ocho(8); ocho(16); ocho(24);
#endif
        }
        return buf;
    }
    for (int64_t f = 0; f < cnt; ++f, s += d, e += x.grupos) {
        float * o = buf + f * d;
        for (int64_t g = 0; g < x.grupos; ++g) {
            const int64_t ini = g * kGrupoKV, fin = std::min(d, ini + kGrupoKV);
            int64_t i = ini;
#if defined(__AVX512F__)
            const __m512 e16 = _mm512_set1_ps(e[g]);
            for (; i + 16 <= fin; i += 16)
                _mm512_storeu_ps(o + i, _mm512_mul_ps(e16, _mm512_cvtepi32_ps(_mm512_cvtepi8_epi32(_mm_loadu_si128((const __m128i *) (s + i))))));
#endif
            const __m256 e8 = _mm256_set1_ps(e[g]);
            for (; i + 8 <= fin; i += 8)
                _mm256_storeu_ps(o + i, _mm256_mul_ps(e8, _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(_mm_loadl_epi64((const __m128i *) (s + i))))));
            for (; i < fin; ++i) o[i] = e[g] * (float) s[i];
        }
    }
    return buf;
}
// Pide ya a la memoria las 16 filas siguientes (al cambiar de bloque, el procesador no las ve venir).
inline void pedir_kv(const VistaKV & x, int64_t j0, int64_t maxp) {
    if (j0 >= maxp || j0 % kFilasKV != 0) return;
    const char * b = (const char *) (x.bloques[j0 / kFilasKV] + x.ini);
    const size_t n = (size_t) (16 * x.d) * (x.tipo == TipoKV::F32 ? 4 : x.tipo == TipoKV::F16 ? 2 : 1);
    for (size_t i = 0; i < n; i += 64) _mm_prefetch(b + i, _MM_HINT_T0);
    if (x.tipo == TipoKV::Q8) _mm_prefetch(b + x.escalas, _MM_HINT_T0);
}

#if defined(__AVX512F__)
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

// Las puntuaciones de 16 filas de K (16 acumuladores de 16 floats por consulta y una suma en árbol al final).
inline void puntos_16(const float * q, const float * filas, int64_t ld, int64_t cnt, int64_t d_k, float escala, float * p) {
    const int64_t dk16 = d_k & ~(int64_t) 15;
    const __mmask16 resto = (__mmask16) ((1u << (d_k - dk16)) - 1u);
    if (cnt == 16 && !resto) {
        __m512 a[16];
        const __m512 q0 = _mm512_loadu_ps(q);
        for (int r = 0; r < 16; ++r) a[r] = _mm512_mul_ps(q0, _mm512_loadu_ps(filas + r * ld));
        for (int64_t d = 16; d < dk16; d += 16) {
            const __m512 qv = _mm512_loadu_ps(q + d);
            for (int r = 0; r < 16; ++r) a[r] = _mm512_fmadd_ps(qv, _mm512_loadu_ps(filas + r * ld + d), a[r]);
        }
        _mm512_storeu_ps(p, _mm512_mul_ps(sumar16(a), _mm512_set1_ps(escala)));
        return;
    }
    const float * f[16];
    for (int r = 0; r < 16; ++r) f[r] = filas + std::min<int64_t>(r, cnt - 1) * ld;  // (las de más repiten la última)
    __m512 acc[16];
    for (int r = 0; r < 16; ++r) acc[r] = _mm512_setzero_ps();
    int64_t d = 0;
    for (; d < dk16; d += 16) {
        const __m512 qv = _mm512_loadu_ps(q + d);
        for (int r = 0; r < 16; ++r) acc[r] = _mm512_fmadd_ps(qv, _mm512_loadu_ps(f[r] + d), acc[r]);
    }
    if (resto) {
        const __m512 qv = _mm512_maskz_loadu_ps(resto, q + d);
        for (int r = 0; r < 16; ++r) acc[r] = _mm512_fmadd_ps(qv, _mm512_maskz_loadu_ps(resto, f[r] + d), acc[r]);
    }
    _mm512_mask_storeu_ps(p, (__mmask16) ((1u << cnt) - 1u), _mm512_mul_ps(sumar16(acc), _mm512_set1_ps(escala)));
}
// sal[i] += suma de p[i][r] * fila r de V, para c consultas (hasta 4), en trozos de 64 números.
inline void sumar_v(const float * filas, int64_t ld, const int64_t * cnt, int c, const float * const * p, int64_t d_v, float * const * sal) {
    int64_t lim = 0;
    for (int i = 0; i < c; ++i) lim = std::max(lim, cnt[i]);
    // Lo normal (4 consultas que ven las 16 filas): sin máscaras ni preguntas.
    int64_t hecho = 0;
    if (c == 4 && cnt[0] == 16 && cnt[1] == 16 && cnt[2] == 16 && cnt[3] == 16)
        for (; hecho + 64 <= d_v; hecho += 64) {
            __m512 a[4][4];
            for (int i = 0; i < 4; ++i)
                for (int u = 0; u < 4; ++u) a[i][u] = _mm512_loadu_ps(sal[i] + hecho + 16 * u);
            const float * f = filas + hecho;
            for (int r = 0; r < 16; ++r, f += ld) {
                const __m512 v0 = _mm512_loadu_ps(f), v1 = _mm512_loadu_ps(f + 16), v2 = _mm512_loadu_ps(f + 32), v3 = _mm512_loadu_ps(f + 48);
                for (int i = 0; i < 4; ++i) {
                    const __m512 pj = _mm512_set1_ps(p[i][r]);
                    a[i][0] = _mm512_fmadd_ps(pj, v0, a[i][0]);
                    a[i][1] = _mm512_fmadd_ps(pj, v1, a[i][1]);
                    a[i][2] = _mm512_fmadd_ps(pj, v2, a[i][2]);
                    a[i][3] = _mm512_fmadd_ps(pj, v3, a[i][3]);
                }
            }
            for (int i = 0; i < 4; ++i)
                for (int u = 0; u < 4; ++u) _mm512_storeu_ps(sal[i] + hecho + 16 * u, a[i][u]);
        }
    for (int64_t d = hecho; d < d_v; d += 64) {
        const int64_t w = std::min<int64_t>(64, d_v - d);
        __mmask16 m[4];
        for (int u = 0; u < 4; ++u) {
            const int64_t x = std::max<int64_t>(0, std::min<int64_t>(16, w - 16 * u));
            m[u] = (__mmask16) (x >= 16 ? 0xffffu : ((1u << x) - 1u));
        }
        __m512 acc[4][4];
        for (int i = 0; i < c; ++i)
            for (int u = 0; u < 4; ++u) acc[i][u] = _mm512_maskz_loadu_ps(m[u], sal[i] + d + 16 * u);
        for (int64_t r = 0; r < lim; ++r) {
            __m512 v[4];
            for (int u = 0; u < 4; ++u) v[u] = _mm512_maskz_loadu_ps(m[u], filas + r * ld + d + 16 * u);
            for (int i = 0; i < c; ++i) {
                if (r >= cnt[i]) continue;
                const __m512 pj = _mm512_set1_ps(p[i][r]);
                for (int u = 0; u < 4; ++u) acc[i][u] = _mm512_fmadd_ps(pj, v[u], acc[i][u]);
            }
        }
        for (int i = 0; i < c; ++i)
            for (int u = 0; u < 4; ++u) _mm512_mask_storeu_ps(sal[i] + d + 16 * u, m[u], acc[i][u]);
    }
}
#else
inline void puntos_16(const float * q, const float * filas, int64_t ld, int64_t cnt, int64_t d_k, float escala, float * p) {
    int64_t r = 0;
    for (; r + 4 <= cnt; r += 4) {
        const float * f0 = filas + r * ld, * f1 = f0 + ld, * f2 = f1 + ld, * f3 = f2 + ld;
        __m256 a0 = _mm256_setzero_ps(), a1 = a0, a2 = a0, a3 = a0;
        int64_t d = 0;
        for (; d + 8 <= d_k; d += 8) {
            const __m256 qv = _mm256_loadu_ps(q + d);
            a0 = _mm256_fmadd_ps(qv, _mm256_loadu_ps(f0 + d), a0);
            a1 = _mm256_fmadd_ps(qv, _mm256_loadu_ps(f1 + d), a1);
            a2 = _mm256_fmadd_ps(qv, _mm256_loadu_ps(f2 + d), a2);
            a3 = _mm256_fmadd_ps(qv, _mm256_loadu_ps(f3 + d), a3);
        }
        float s[4] = {suma8(a0), suma8(a1), suma8(a2), suma8(a3)};
        for (; d < d_k; ++d) { s[0] += q[d] * f0[d]; s[1] += q[d] * f1[d]; s[2] += q[d] * f2[d]; s[3] += q[d] * f3[d]; }
        for (int k = 0; k < 4; ++k) p[r + k] = s[k] * escala;
    }
    for (; r < cnt; ++r) {
        const float * f = filas + r * ld;
        __m256 a = _mm256_setzero_ps();
        int64_t d = 0;
        for (; d + 8 <= d_k; d += 8) a = _mm256_fmadd_ps(_mm256_loadu_ps(q + d), _mm256_loadu_ps(f + d), a);
        float s = suma8(a);
        for (; d < d_k; ++d) s += q[d] * f[d];
        p[r] = s * escala;
    }
}
inline void sumar_v(const float * filas, int64_t ld, const int64_t * cnt, int c, const float * const * p, int64_t d_v, float * const * sal) {
    int64_t lim = 0;
    for (int i = 0; i < c; ++i) lim = std::max(lim, cnt[i]);
    int64_t d = 0;
    for (; d + 16 <= d_v; d += 16) {  // 4 consultas × 2 registros, y 2 para la fila de V
        __m256 acc[4][2];
        for (int i = 0; i < c; ++i) { acc[i][0] = _mm256_loadu_ps(sal[i] + d); acc[i][1] = _mm256_loadu_ps(sal[i] + d + 8); }
        for (int64_t r = 0; r < lim; ++r) {
            const __m256 v0 = _mm256_loadu_ps(filas + r * ld + d), v1 = _mm256_loadu_ps(filas + r * ld + d + 8);
            for (int i = 0; i < c; ++i) {
                if (r >= cnt[i]) continue;
                const __m256 pj = _mm256_set1_ps(p[i][r]);
                acc[i][0] = _mm256_fmadd_ps(pj, v0, acc[i][0]);
                acc[i][1] = _mm256_fmadd_ps(pj, v1, acc[i][1]);
            }
        }
        for (int i = 0; i < c; ++i) { _mm256_storeu_ps(sal[i] + d, acc[i][0]); _mm256_storeu_ps(sal[i] + d + 8, acc[i][1]); }
    }
    for (; d < d_v; ++d)
        for (int i = 0; i < c; ++i)
            for (int64_t r = 0; r < cnt[i]; ++r) sal[i][d] += p[i][r] * filas[r * ld + d];
}
#endif
}  // namespace

void atencion_kv(const float * const * qs, const int64_t * npos, int nq, const VistaKV & K, const VistaKV & V, int64_t d_k,
                 int64_t d_v, float escala, float * const * sal, float * p) {
    int64_t maxp = 0;
    for (int i = 0; i < nq; ++i) maxp = std::max(maxp, npos[i]);
    alignas(64) float en_pila[16 * 256];
    const int64_t d_max = std::max(K.d, V.d);
    float * buf = en_pila, * mio = nullptr;
    if (d_max > 256) buf = mio = (float *) _mm_malloc((size_t) (16 * d_max) * 4, 64);
    for (int64_t j0 = 0; j0 < maxp; j0 += 16) {
        pedir_kv(K, j0 + 16, maxp);
        const float * filas = filas_kv(K, j0, std::min<int64_t>(16, maxp - j0), buf);
        for (int i = 0; i < nq; ++i)
            if (j0 < npos[i]) puntos_16(qs[i], filas, K.d, std::min<int64_t>(16, npos[i] - j0), d_k, escala, p + i * maxp + j0);
    }
    for (int i = 0; i < nq; ++i) {
        softmax(p + i * maxp, npos[i]);
        for (int64_t d = 0; d < d_v; ++d) sal[i][d] = 0.0f;
    }
    for (int64_t j0 = 0; j0 < maxp; j0 += 16) {
        pedir_kv(V, j0 + 16, maxp);
        const float * filas = filas_kv(V, j0, std::min<int64_t>(16, maxp - j0), buf);
        for (int i0 = 0; i0 < nq; i0 += 4) {
            const int c = std::min(4, nq - i0);
            int64_t cnt[4];
            const float * pp[4];
            bool alguna = false;
            for (int i = 0; i < c; ++i) {
                cnt[i] = std::max<int64_t>(0, std::min<int64_t>(16, npos[i0 + i] - j0));
                pp[i] = p + (i0 + i) * maxp + j0;
                alguna |= cnt[i] > 0;
            }
            if (alguna) sumar_v(filas, V.d, cnt, c, pp, d_v, sal + i0);
        }
    }
    if (mio) _mm_free(mio);
}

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
