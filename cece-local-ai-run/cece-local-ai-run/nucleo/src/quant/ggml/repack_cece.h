// repack_cece.h - estructuras intercaladas de ggml-cpu/repack.h (llama.cpp, MIT) y la interfaz de los núcleos
// copiados en repack_x86.cpp.  Los nombres de ggml se cambian por cece_* para no chocar con llama.cpp.
#pragma once
#include <stddef.h>
#include <stdint.h>

#define ggml_quantize_mat_q8_0_4x8 cece_ggml_quantize_mat_q8_0_4x8
#define ggml_quantize_mat_q8_K_4x8 cece_ggml_quantize_mat_q8_K_4x8
#define ggml_gemv_q4_0_8x8_q8_0 cece_ggml_gemv_q4_0_8x8_q8_0
#define ggml_gemv_q4_K_8x8_q8_K cece_ggml_gemv_q4_K_8x8_q8_K
#define ggml_gemv_iq4_nl_8x8_q8_0 cece_ggml_gemv_iq4_nl_8x8_q8_0
#define ggml_gemv_mxfp4_8x8_q8_0 cece_ggml_gemv_mxfp4_8x8_q8_0
#define ggml_gemm_q4_0_8x8_q8_0 cece_ggml_gemm_q4_0_8x8_q8_0
#define ggml_gemm_q4_K_8x8_q8_K cece_ggml_gemm_q4_K_8x8_q8_K
#define ggml_gemm_iq4_nl_8x8_q8_0 cece_ggml_gemm_iq4_nl_8x8_q8_0
#define ggml_gemm_mxfp4_8x8_q8_0 cece_ggml_gemm_mxfp4_8x8_q8_0

#if defined(__cplusplus) && defined(CECE_REPACK_ESTRUCTURAS)  // necesitan ggml-common.h

template <int K> constexpr int QK_0() {
    if constexpr (K == 1) {
        return QK1_0;
    }
    if constexpr (K == 4) {
        return QK4_0;
    }
    if constexpr (K == 8) {
        return QK8_0;
    }
    return -1;
}

template <int K, int N> struct block {
    ggml_half d[N];                         // deltas for N qK_0 blocks
    int8_t    qs[(QK_0<K>() * N * K) / 8];  // quants for N qK_0 blocks
};


struct block_q4_Kx8 {
    ggml_half d[8];      // super-block scale for quantized scales
    ggml_half dmin[8];   // super-block scale for quantized mins
    uint8_t scales[96];  // scales and mins, quantized with 6 bits
    uint8_t qs[1024];    // 4--bit quants
};
struct block_q8_Kx4 {
    float d[4];              // delta
    int8_t qs[QK_K * 4];     // quants
    int16_t bsums[QK_K / 4]; // sum of quants in groups of 16
};
struct block_iq4_nlx8 {
    ggml_half d[8];            // deltas for 8 iq4_nl blocks
    uint8_t   qs[QK4_NL * 4];  // nibbles / quants for 8 iq4_nl blocks
};
struct block_mxfp4x8 {
    uint8_t e[8];
    uint8_t qs[QK_MXFP4 * 4];
};
using block_q4_0x8 = block<4, 8>;
using block_q8_0x4 = block<8, 4>;
#endif

#ifdef __cplusplus
extern "C" {
#endif
void ggml_quantize_mat_q8_0_4x8(const float * x, void * vy, int64_t k);
void ggml_quantize_mat_q8_K_4x8(const float * x, void * vy, int64_t k);
void ggml_gemv_q4_0_8x8_q8_0(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemv_q4_K_8x8_q8_K(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemv_iq4_nl_8x8_q8_0(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemv_mxfp4_8x8_q8_0(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemm_q4_0_8x8_q8_0(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemm_q4_K_8x8_q8_K(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemm_iq4_nl_8x8_q8_0(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void ggml_gemm_mxfp4_8x8_q8_0(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
void cece_reordenar_q4_K_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
void cece_reordenar_q4_0_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
void cece_reordenar_iq4_nl_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
void cece_reordenar_mxfp4_8(const void * filas, size_t bytes_fila, int bloques, void * dst);
#ifdef __cplusplus
}
#endif
