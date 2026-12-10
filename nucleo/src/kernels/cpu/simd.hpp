// nucleo/src/kernels/cpu/simd.hpp - operaciones en float con dos versiones: AVX2+FMA (simd_avx2.cpp) y genérica.
#pragma once
#include <cstdint>

// En x86-64 se compila también la versión AVX2 (simd_avx2.cpp) y la AVX-512 (simd_avx512.cpp, el mismo código) y se
// elige al arrancar.
#if !defined(CECE_SIN_AVX2) && (defined(__x86_64__) || defined(_M_X64))
#define CECE_HAY_SIMD_AVX2 1
#if !defined(CECE_SIN_AVX512)
#define CECE_HAY_SIMD_AVX512 1
#endif
#endif

namespace cece::nucleo {
namespace avx2 {
float producto(const float * a, const float * b, int64_t n);
void softmax(float * x, int64_t n);
void atencion_grupo(const float * const * qs, const int64_t * npos, int nq, const float * K, int64_t ld_k, const float * V,
                    int64_t ld_v, int64_t d_k, int64_t d_v, float escala, float * const * sal, float * p);
void cuantizar_q8_K(const float * x, void * y, int64_t k);  // mismos bytes que quantize_row_q8_K_ref
void silu_por(const float * g, const float * u, float * d, int64_t n);
}  // namespace avx2
namespace avx512 {
float producto(const float * a, const float * b, int64_t n);
void softmax(float * x, int64_t n);
void atencion_grupo(const float * const * qs, const int64_t * npos, int nq, const float * K, int64_t ld_k, const float * V,
                    int64_t ld_v, int64_t d_k, int64_t d_v, float escala, float * const * sal, float * p);
void cuantizar_q8_K(const float * x, void * y, int64_t k);
void silu_por(const float * g, const float * u, float * d, int64_t n);
}  // namespace avx512
}  // namespace cece::nucleo
