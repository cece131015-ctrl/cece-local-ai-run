// nucleo/src/quant/tipos.cpp - tabla de formatos y conversión a float (con los descuantizadores copiados de ggml).
#include "tipos.hpp"

#include <stdexcept>

extern "C" {
// Copiados de ggml (decuant_ggml.c).  Los bloques se pasan como void: aquí solo importa el puntero.
void cece_dequantize_row_q4_0(const void *, float *, int64_t);
void cece_dequantize_row_q4_1(const void *, float *, int64_t);
void cece_dequantize_row_q5_0(const void *, float *, int64_t);
void cece_dequantize_row_q5_1(const void *, float *, int64_t);
void cece_dequantize_row_q8_0(const void *, float *, int64_t);
void cece_dequantize_row_mxfp4(const void *, float *, int64_t);
void cece_dequantize_row_q2_K(const void *, float *, int64_t);
void cece_dequantize_row_q3_K(const void *, float *, int64_t);
void cece_dequantize_row_q4_K(const void *, float *, int64_t);
void cece_dequantize_row_q5_K(const void *, float *, int64_t);
void cece_dequantize_row_q6_K(const void *, float *, int64_t);
void cece_dequantize_row_tq1_0(const void *, float *, int64_t);
void cece_dequantize_row_tq2_0(const void *, float *, int64_t);
void cece_dequantize_row_iq2_xxs(const void *, float *, int64_t);
void cece_dequantize_row_iq2_xs(const void *, float *, int64_t);
void cece_dequantize_row_iq2_s(const void *, float *, int64_t);
void cece_dequantize_row_iq3_xxs(const void *, float *, int64_t);
void cece_dequantize_row_iq3_s(const void *, float *, int64_t);
void cece_dequantize_row_iq1_s(const void *, float *, int64_t);
void cece_dequantize_row_iq1_m(const void *, float *, int64_t);
void cece_dequantize_row_iq4_nl(const void *, float *, int64_t);
void cece_dequantize_row_iq4_xs(const void *, float *, int64_t);
}

namespace cece::nucleo {

const InfoTipo & info_tipo(Tipo t) {
    static InfoTipo tabla[64];
    static bool hecho = false;
    if (!hecho) {
        auto pon = [&](Tipo x, const char * n, uint32_t b, uint32_t by, bool d) { tabla[(int) x] = {n, b, by, d}; };
        pon(Tipo::F32, "F32", 1, 4, true);
        pon(Tipo::F16, "F16", 1, 2, true);
        pon(Tipo::BF16, "BF16", 1, 2, true);
        pon(Tipo::F64, "F64", 1, 8, false);
        pon(Tipo::I8, "I8", 1, 1, false);
        pon(Tipo::I16, "I16", 1, 2, false);
        pon(Tipo::I32, "I32", 1, 4, false);
        pon(Tipo::I64, "I64", 1, 8, false);
        pon(Tipo::Q4_0, "Q4_0", 32, 18, true);
        pon(Tipo::Q4_1, "Q4_1", 32, 20, true);
        pon(Tipo::Q5_0, "Q5_0", 32, 22, true);
        pon(Tipo::Q5_1, "Q5_1", 32, 24, true);
        pon(Tipo::Q8_0, "Q8_0", 32, 34, true);
        pon(Tipo::Q8_1, "Q8_1", 32, 36, false);
        pon(Tipo::Q2_K, "Q2_K", 256, 84, true);
        pon(Tipo::Q3_K, "Q3_K", 256, 110, true);
        pon(Tipo::Q4_K, "Q4_K", 256, 144, true);
        pon(Tipo::Q5_K, "Q5_K", 256, 176, true);
        pon(Tipo::Q6_K, "Q6_K", 256, 210, true);
        pon(Tipo::Q8_K, "Q8_K", 256, 292, false);
        pon(Tipo::IQ2_XXS, "IQ2_XXS", 256, 66, true);
        pon(Tipo::IQ2_XS, "IQ2_XS", 256, 74, true);
        pon(Tipo::IQ3_XXS, "IQ3_XXS", 256, 98, true);
        pon(Tipo::IQ1_S, "IQ1_S", 256, 50, true);
        pon(Tipo::IQ4_NL, "IQ4_NL", 32, 18, true);
        pon(Tipo::IQ3_S, "IQ3_S", 256, 110, true);
        pon(Tipo::IQ2_S, "IQ2_S", 256, 82, true);
        pon(Tipo::IQ4_XS, "IQ4_XS", 256, 136, true);
        pon(Tipo::IQ1_M, "IQ1_M", 256, 56, true);
        pon(Tipo::TQ1_0, "TQ1_0", 256, 54, true);
        pon(Tipo::TQ2_0, "TQ2_0", 256, 66, true);
        pon(Tipo::MXFP4, "MXFP4", 32, 17, true);
        pon(Tipo::NVFP4, "NVFP4", 64, 36, false);
        pon(Tipo::Q1_0, "Q1_0", 128, 18, false);
        pon(Tipo::Q2_0, "Q2_0", 64, 18, false);
        pon(Tipo::F8_E4M3, "F8_E4M3", 1, 1, false);
        hecho = true;
    }
    const uint32_t i = (uint32_t) t;
    static const InfoTipo nada;
    return i < 64 ? tabla[i] : nada;
}

void descuantizar(Tipo t, const void * src, float * dst, int64_t n) {
    switch (t) {
        case Tipo::F32: std::memcpy(dst, src, (size_t) n * 4); return;
        case Tipo::F16: {
            const uint16_t * s = (const uint16_t *) src;
            for (int64_t i = 0; i < n; ++i) dst[i] = f16_a_f32(s[i]);
            return;
        }
        case Tipo::BF16: {
            const uint16_t * s = (const uint16_t *) src;
            for (int64_t i = 0; i < n; ++i) dst[i] = bf16_a_f32(s[i]);
            return;
        }
        case Tipo::Q4_0: cece_dequantize_row_q4_0(src, dst, n); return;
        case Tipo::Q4_1: cece_dequantize_row_q4_1(src, dst, n); return;
        case Tipo::Q5_0: cece_dequantize_row_q5_0(src, dst, n); return;
        case Tipo::Q5_1: cece_dequantize_row_q5_1(src, dst, n); return;
        case Tipo::Q8_0: cece_dequantize_row_q8_0(src, dst, n); return;
        case Tipo::MXFP4: cece_dequantize_row_mxfp4(src, dst, n); return;
        case Tipo::Q2_K: cece_dequantize_row_q2_K(src, dst, n); return;
        case Tipo::Q3_K: cece_dequantize_row_q3_K(src, dst, n); return;
        case Tipo::Q4_K: cece_dequantize_row_q4_K(src, dst, n); return;
        case Tipo::Q5_K: cece_dequantize_row_q5_K(src, dst, n); return;
        case Tipo::Q6_K: cece_dequantize_row_q6_K(src, dst, n); return;
        case Tipo::TQ1_0: cece_dequantize_row_tq1_0(src, dst, n); return;
        case Tipo::TQ2_0: cece_dequantize_row_tq2_0(src, dst, n); return;
        case Tipo::IQ2_XXS: cece_dequantize_row_iq2_xxs(src, dst, n); return;
        case Tipo::IQ2_XS: cece_dequantize_row_iq2_xs(src, dst, n); return;
        case Tipo::IQ2_S: cece_dequantize_row_iq2_s(src, dst, n); return;
        case Tipo::IQ3_XXS: cece_dequantize_row_iq3_xxs(src, dst, n); return;
        case Tipo::IQ3_S: cece_dequantize_row_iq3_s(src, dst, n); return;
        case Tipo::IQ1_S: cece_dequantize_row_iq1_s(src, dst, n); return;
        case Tipo::IQ1_M: cece_dequantize_row_iq1_m(src, dst, n); return;
        case Tipo::IQ4_NL: cece_dequantize_row_iq4_nl(src, dst, n); return;
        case Tipo::IQ4_XS: cece_dequantize_row_iq4_xs(src, dst, n); return;
        default: throw std::runtime_error(std::string("formato de pesos no soportado: ") + info_tipo(t).nombre);
    }
}

}  // namespace cece::nucleo
