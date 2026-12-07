// nucleo/src/quant/tipos.hpp - los formatos de los pesos (los mismos números que usa GGUF/ggml).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace cece::nucleo {

enum class Tipo : uint32_t {
    F32 = 0, F16 = 1, Q4_0 = 2, Q4_1 = 3, Q5_0 = 6, Q5_1 = 7, Q8_0 = 8, Q8_1 = 9,
    Q2_K = 10, Q3_K = 11, Q4_K = 12, Q5_K = 13, Q6_K = 14, Q8_K = 15,
    IQ2_XXS = 16, IQ2_XS = 17, IQ3_XXS = 18, IQ1_S = 19, IQ4_NL = 20, IQ3_S = 21, IQ2_S = 22, IQ4_XS = 23,
    I8 = 24, I16 = 25, I32 = 26, I64 = 27, F64 = 28, IQ1_M = 29, BF16 = 30,
    TQ1_0 = 34, TQ2_0 = 35, MXFP4 = 39, NVFP4 = 40, Q1_0 = 41, Q2_0 = 42, F8_E4M3 = 43,
};

struct InfoTipo {
    const char * nombre = "?";
    uint32_t bloque = 0;   // valores por bloque
    uint32_t bytes = 0;    // bytes por bloque
    bool descuantiza = false;  // el motor sabe convertirlo a float
};

const InfoTipo & info_tipo(Tipo t);
inline size_t bytes_fila(Tipo t, int64_t n) {
    const InfoTipo & i = info_tipo(t);
    return i.bloque ? (size_t) (n / i.bloque) * i.bytes : 0;
}

// Convierte `n` valores de una fila (n múltiplo del bloque) a float.
void descuantizar(Tipo t, const void * src, float * dst, int64_t n);

inline float f16_a_f32(uint16_t h) {
    const uint32_t w = (uint32_t) h << 16;
    const uint32_t sign = w & 0x80000000u;
    const uint32_t two_w = w + w;
    const uint32_t exp_offset = 0xE0u << 23;
    float exp_scale;
    uint32_t es = 0x7800000u;
    std::memcpy(&exp_scale, &es, 4);
    uint32_t nb = (two_w >> 4) + exp_offset;
    float norm;
    std::memcpy(&norm, &nb, 4);
    norm *= exp_scale;
    uint32_t db = (two_w >> 17) | (126u << 23);
    float den;
    std::memcpy(&den, &db, 4);
    den -= 0.5f;
    uint32_t r;
    if (two_w < (1u << 27)) std::memcpy(&r, &den, 4);
    else std::memcpy(&r, &norm, 4);
    r |= sign;
    float out;
    std::memcpy(&out, &r, 4);
    return out;
}

inline uint16_t f32_a_f16(float f) {
    // Redondeo al par más cercano (igual que ggml_compute_fp32_to_fp16).
    const float scale_to_inf = 0x1.0p+112f, scale_to_zero = 0x1.0p-110f;
    float base = (f < 0 ? -f : f) * scale_to_inf * scale_to_zero;
    uint32_t w;
    std::memcpy(&w, &f, 4);
    const uint32_t shl1_w = w + w, sign = w & 0x80000000u;
    uint32_t bias = shl1_w & 0xFF000000u;
    if (bias < 0x71000000u) bias = 0x71000000u;
    uint32_t bb = (bias >> 1) + 0x07800000u;
    float fb;
    std::memcpy(&fb, &bb, 4);
    base = fb + base;
    uint32_t bits;
    std::memcpy(&bits, &base, 4);
    const uint32_t exp_bits = (bits >> 13) & 0x00007C00u, mantissa_bits = bits & 0x00000FFFu;
    const uint32_t nonsign = exp_bits + mantissa_bits;
    return (uint16_t) ((sign >> 16) | (shl1_w > 0xFF000000u ? 0x7E00u : nonsign));
}

inline float bf16_a_f32(uint16_t h) {
    const uint32_t w = (uint32_t) h << 16;
    float f;
    std::memcpy(&f, &w, 4);
    return f;
}

}  // namespace cece::nucleo
