// nucleo/src/kernels/cpu/vecdot.cpp - productos escalares con pesos cuantizados (kernels copiados de ggml-cpu).
//
// Igual que ggml: la entrada se cuantiza a 8 bits una vez (Q8_0, Q8_1 o Q8_K según el formato del peso) y cada
// fila del peso se multiplica sin pasar a float.  Hay dos copias de los kernels: la de AVX2 y la genérica; se
// elige al arrancar según el procesador.
#include "vecdot.hpp"

#if defined(_MSC_VER)
#include <immintrin.h>
#include <intrin.h>
#endif

extern "C" {
typedef void (*FnDot)(int, float *, size_t, const void *, size_t, const void *, size_t, int);
typedef void (*FnCuant)(const float *, void *, int64_t);
void cece_ggml_iniciar_tablas(void);

#define DECL(n)                                                                                                   \
    void cece_gen_##n(int, float *, size_t, const void *, size_t, const void *, size_t, int);                      \
    void cece_avx2_##n(int, float *, size_t, const void *, size_t, const void *, size_t, int);
DECL(ggml_vec_dot_q4_0_q8_0)
DECL(ggml_vec_dot_q4_1_q8_1)
DECL(ggml_vec_dot_q5_0_q8_0)
DECL(ggml_vec_dot_q5_1_q8_1)
DECL(ggml_vec_dot_q8_0_q8_0)
DECL(ggml_vec_dot_mxfp4_q8_0)
DECL(ggml_vec_dot_q2_K_q8_K)
DECL(ggml_vec_dot_q3_K_q8_K)
DECL(ggml_vec_dot_q4_K_q8_K)
DECL(ggml_vec_dot_q5_K_q8_K)
DECL(ggml_vec_dot_q6_K_q8_K)
DECL(ggml_vec_dot_tq1_0_q8_K)
DECL(ggml_vec_dot_tq2_0_q8_K)
DECL(ggml_vec_dot_iq2_xxs_q8_K)
DECL(ggml_vec_dot_iq2_xs_q8_K)
DECL(ggml_vec_dot_iq2_s_q8_K)
DECL(ggml_vec_dot_iq3_xxs_q8_K)
DECL(ggml_vec_dot_iq3_s_q8_K)
DECL(ggml_vec_dot_iq1_s_q8_K)
DECL(ggml_vec_dot_iq1_m_q8_K)
DECL(ggml_vec_dot_iq4_nl_q8_0)
DECL(ggml_vec_dot_iq4_xs_q8_K)
#undef DECL
void cece_gen_quantize_row_q8_0(const float *, void *, int64_t);
void cece_gen_quantize_row_q8_1(const float *, void *, int64_t);
void cece_gen_quantize_row_q8_K(const float *, void *, int64_t);
void cece_avx2_quantize_row_q8_0(const float *, void *, int64_t);
void cece_avx2_quantize_row_q8_1(const float *, void *, int64_t);
void cece_avx2_quantize_row_q8_K(const float *, void *, int64_t);
}

namespace cece::nucleo {

namespace {

bool hay_avx2() {
#if defined(CECE_SIN_AVX2) || !(defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86))
    return false;
#elif defined(_MSC_VER)
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    const bool fma = (r[2] >> 12) & 1, f16c = (r[2] >> 29) & 1, osxsave = (r[2] >> 27) & 1;
    if (!fma || !f16c || !osxsave) return false;
    if ((_xgetbv(0) & 6) != 6) return false;  // el sistema guarda los registros YMM
    __cpuidex(r, 7, 0);
    return (r[1] >> 5) & 1;
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") && __builtin_cpu_supports("f16c");
#endif
}

struct Tabla {
    KernelTipo k[64];
    const char * simd = "genérico";
    Tabla() {
        cece_ggml_iniciar_tablas();
        const bool avx2 = hay_avx2();
#if defined(CECE_SIN_AVX2) || !(defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86))
#define ELIGE(n) (FnDot) cece_gen_##n
#define ELIGE_Q(n) (FnCuant) cece_gen_##n
#else
#define ELIGE(n) (avx2 ? (FnDot) cece_avx2_##n : (FnDot) cece_gen_##n)
#define ELIGE_Q(n) (avx2 ? (FnCuant) cece_avx2_##n : (FnCuant) cece_gen_##n)
#endif
        if (avx2) simd = "AVX2";
        const FnCuant q80 = ELIGE_Q(quantize_row_q8_0), q81 = ELIGE_Q(quantize_row_q8_1), q8k = ELIGE_Q(quantize_row_q8_K);
        auto pon = [&](Tipo t, Tipo v, FnDot d) {
            KernelTipo & x = k[(int) t];
            x.tipo_vec = v;
            x.dot = d;
            x.cuantizar = v == Tipo::Q8_0 ? q80 : v == Tipo::Q8_1 ? q81 : q8k;
        };
        pon(Tipo::Q4_0, Tipo::Q8_0, ELIGE(ggml_vec_dot_q4_0_q8_0));
        pon(Tipo::Q4_1, Tipo::Q8_1, ELIGE(ggml_vec_dot_q4_1_q8_1));
        pon(Tipo::Q5_0, Tipo::Q8_0, ELIGE(ggml_vec_dot_q5_0_q8_0));
        pon(Tipo::Q5_1, Tipo::Q8_1, ELIGE(ggml_vec_dot_q5_1_q8_1));
        pon(Tipo::Q8_0, Tipo::Q8_0, ELIGE(ggml_vec_dot_q8_0_q8_0));
        pon(Tipo::MXFP4, Tipo::Q8_0, ELIGE(ggml_vec_dot_mxfp4_q8_0));
        pon(Tipo::Q2_K, Tipo::Q8_K, ELIGE(ggml_vec_dot_q2_K_q8_K));
        pon(Tipo::Q3_K, Tipo::Q8_K, ELIGE(ggml_vec_dot_q3_K_q8_K));
        pon(Tipo::Q4_K, Tipo::Q8_K, ELIGE(ggml_vec_dot_q4_K_q8_K));
        pon(Tipo::Q5_K, Tipo::Q8_K, ELIGE(ggml_vec_dot_q5_K_q8_K));
        pon(Tipo::Q6_K, Tipo::Q8_K, ELIGE(ggml_vec_dot_q6_K_q8_K));
        pon(Tipo::TQ1_0, Tipo::Q8_K, ELIGE(ggml_vec_dot_tq1_0_q8_K));
        pon(Tipo::TQ2_0, Tipo::Q8_K, ELIGE(ggml_vec_dot_tq2_0_q8_K));
        pon(Tipo::IQ2_XXS, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq2_xxs_q8_K));
        pon(Tipo::IQ2_XS, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq2_xs_q8_K));
        pon(Tipo::IQ2_S, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq2_s_q8_K));
        pon(Tipo::IQ3_XXS, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq3_xxs_q8_K));
        pon(Tipo::IQ3_S, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq3_s_q8_K));
        pon(Tipo::IQ1_S, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq1_s_q8_K));
        pon(Tipo::IQ1_M, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq1_m_q8_K));
        pon(Tipo::IQ4_NL, Tipo::Q8_0, ELIGE(ggml_vec_dot_iq4_nl_q8_0));
        pon(Tipo::IQ4_XS, Tipo::Q8_K, ELIGE(ggml_vec_dot_iq4_xs_q8_K));
#undef ELIGE
#undef ELIGE_Q
    }
};

const Tabla & tabla() {
    static const Tabla t;
    return t;
}

}  // namespace

const KernelTipo * kernel_para(Tipo t) {
    const uint32_t i = (uint32_t) t;
    if (i >= 64) return nullptr;
    const KernelTipo & k = tabla().k[i];
    return k.dot ? &k : nullptr;
}

const char * simd_activo() { return tabla().simd; }

}  // namespace cece::nucleo
