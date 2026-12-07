// nucleo/src/quant/ggml_shim.h - lo mínimo para compilar el código copiado de ggml sin el resto de ggml.
// Las funciones de conversión f16/e8m0 están copiadas de ggml/src/ggml-impl.h (MIT, The ggml authors).
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>

#define GGML_COMMON_DECL_C
#define GGML_COMMON_IMPL_C
#include "ggml-common.h"

#ifndef GGML_RESTRICT
#  if defined(_MSC_VER)
#    define GGML_RESTRICT __restrict
#  else
#    define GGML_RESTRICT restrict
#  endif
#endif

typedef uint16_t ggml_fp16_t;

static inline float cn_fp32_from_bits(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static inline uint32_t cn_fp32_to_bits(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }

static inline float cn_fp16_to_fp32(ggml_fp16_t h) {
    const uint32_t w = (uint32_t) h << 16;
    const uint32_t sign = w & UINT32_C(0x80000000);
    const uint32_t two_w = w + w;
    const uint32_t exp_offset = UINT32_C(0xE0) << 23;
    const float exp_scale = cn_fp32_from_bits(UINT32_C(0x7800000));
    const float normalized_value = cn_fp32_from_bits((two_w >> 4) + exp_offset) * exp_scale;
    const uint32_t magic_mask = UINT32_C(126) << 23;
    const float magic_bias = 0.5f;
    const float denormalized_value = cn_fp32_from_bits((two_w >> 17) | magic_mask) - magic_bias;
    const uint32_t denormalized_cutoff = UINT32_C(1) << 27;
    const uint32_t result = sign |
        (two_w < denormalized_cutoff ? cn_fp32_to_bits(denormalized_value) : cn_fp32_to_bits(normalized_value));
    return cn_fp32_from_bits(result);
}

static inline float cn_e8m0_to_fp32_half(uint8_t x) {
    uint32_t bits = x < 2 ? (0x00200000u << x) : ((uint32_t) (x - 1) << 23);
    float r;
    memcpy(&r, &bits, 4);
    return r;
}

#define GGML_FP16_TO_FP32(x) cn_fp16_to_fp32(x)
#define GGML_E8M0_TO_FP32_HALF(x) cn_e8m0_to_fp32_half(x)
