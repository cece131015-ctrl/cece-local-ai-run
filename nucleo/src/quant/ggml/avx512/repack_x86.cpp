// avx512/repack_x86.cpp - los núcleos de 8 filas x 4 tokens (repack de ggml) compilados con AVX-512: el gemm de
// Q4_K y Q4_0 tiene un camino AVX-512 (16 columnas a la vez) que lee el prompt bastante más rápido.  Nombres propios
// (cece_avx512_*) para convivir con la copia AVX2.
#define cece_repack_abortar cece_avx512_repack_abortar
#define cece_reordenar_q4_K_8 cece_avx512_reordenar_q4_K_8
#define cece_reordenar_q4_0_8 cece_avx512_reordenar_q4_0_8
#define cece_reordenar_iq4_nl_8 cece_avx512_reordenar_iq4_nl_8
#define cece_reordenar_mxfp4_8 cece_avx512_reordenar_mxfp4_8
#define cece_ggml_quantize_mat_q8_0_4x8 cece_avx512_ggml_quantize_mat_q8_0_4x8
#define cece_ggml_quantize_mat_q8_K_4x8 cece_avx512_ggml_quantize_mat_q8_K_4x8
#define cece_ggml_gemv_q4_0_8x8_q8_0 cece_avx512_ggml_gemv_q4_0_8x8_q8_0
#define cece_ggml_gemv_q4_K_8x8_q8_K cece_avx512_ggml_gemv_q4_K_8x8_q8_K
#define cece_ggml_gemv_iq4_nl_8x8_q8_0 cece_avx512_ggml_gemv_iq4_nl_8x8_q8_0
#define cece_ggml_gemv_mxfp4_8x8_q8_0 cece_avx512_ggml_gemv_mxfp4_8x8_q8_0
#define cece_ggml_gemm_q4_0_8x8_q8_0 cece_avx512_ggml_gemm_q4_0_8x8_q8_0
#define cece_ggml_gemm_q4_K_8x8_q8_K cece_avx512_ggml_gemm_q4_K_8x8_q8_K
#define cece_ggml_gemm_iq4_nl_8x8_q8_0 cece_avx512_ggml_gemm_iq4_nl_8x8_q8_0
#define cece_ggml_gemm_mxfp4_8x8_q8_0 cece_avx512_ggml_gemm_mxfp4_8x8_q8_0
#include "../repack_x86.cpp"
