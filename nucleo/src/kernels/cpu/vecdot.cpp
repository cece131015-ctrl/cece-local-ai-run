// nucleo/src/kernels/cpu/vecdot.cpp - productos escalares con pesos cuantizados (kernels copiados de ggml-cpu).
//
// Igual que ggml: la entrada se cuantiza a 8 bits una vez (Q8_0, Q8_1 o Q8_K según el formato del peso) y cada
// fila del peso se multiplica sin pasar a float.  Hay dos copias de los kernels: la de AVX2 y la genérica; se
// elige al arrancar según el procesador.
#include "vecdot.hpp"
#include "filas.hpp"
#include "simd.hpp"

#include <atomic>
#include <cstdlib>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))  // (x86 only: MSVC on ARM64 has no immintrin.h)
#include <immintrin.h>
#include <intrin.h>
#endif

extern "C" {
typedef void (*FnDot)(int, float *, size_t, const void *, size_t, const void *, size_t, int);
typedef void (*FnCuant)(const float *, void *, int64_t);
void cece_ggml_iniciar_tablas(void);

#define DECL(n)                                                                                                   \
    void cece_gen_##n(int, float *, size_t, const void *, size_t, const void *, size_t, int);                      \
    void cece_avx2_##n(int, float *, size_t, const void *, size_t, const void *, size_t, int);                     \
    void cece_avx512_##n(int, float *, size_t, const void *, size_t, const void *, size_t, int);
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
void cece_avx512_quantize_row_q8_0(const float *, void *, int64_t);
void cece_avx512_quantize_row_q8_1(const float *, void *, int64_t);
void cece_avx512_quantize_row_q8_K(const float *, void *, int64_t);
}

#if !defined(CECE_SIN_AVX2) && (defined(__x86_64__) || defined(_M_X64))
#define CECE_HAY_REPACK 1
#include "../../quant/ggml/repack_cece.h"
extern "C" bool cece_llamafile_sgemm(const void * params, int64_t m, int64_t n, int64_t k, const void * A, int64_t lda,
                                     const void * B, int64_t ldb, void * C, int64_t ldc, int Atype, int Btype, int Ctype);
#if !defined(CECE_SIN_AVX512)
#define CECE_HAY_AVX512 1
// La copia AVX-512 (avx512/*.cpp): los mismos núcleos con el prefijo cece_avx512_.
extern "C" {
bool cece_avx512_llamafile_sgemm(const void * params, int64_t m, int64_t n, int64_t k, const void * A, int64_t lda,
                                 const void * B, int64_t ldb, void * C, int64_t ldc, int Atype, int Btype, int Ctype);
#define DECL_R(n) void cece_avx512_reordenar_##n(const void * filas, size_t bytes_fila, int bloques, void * dst);
#define DECL_G(n) void cece_avx512_ggml_##n(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc);
DECL_R(q4_K_8) DECL_R(q4_0_8) DECL_R(iq4_nl_8) DECL_R(mxfp4_8)
DECL_G(gemm_q4_K_8x8_q8_K) DECL_G(gemm_q4_0_8x8_q8_0) DECL_G(gemm_iq4_nl_8x8_q8_0) DECL_G(gemm_mxfp4_8x8_q8_0)
DECL_G(gemv_q4_K_8x8_q8_K) DECL_G(gemv_q4_0_8x8_q8_0) DECL_G(gemv_iq4_nl_8x8_q8_0) DECL_G(gemv_mxfp4_8x8_q8_0)
#undef DECL_R
#undef DECL_G
}
#endif
#endif

namespace cece::nucleo {

// Qué familias de núcleos se usan (todas; las pruebas las apagan para comparar).
static std::atomic<bool> g_filas{true}, g_bloques{true}, g_tiny{true};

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

// AVX-512 con lo que usan los núcleos copiados (F, BW, DQ, VL y VNNI) y el sistema guardando los registros ZMM.
// CECE_SIN_AVX512=1 lo apaga (para comparar).
bool hay_avx512() {
#if !defined(CECE_HAY_AVX512)
    return false;
#else
    const char * no = std::getenv("CECE_SIN_AVX512");
    if (no && *no && *no != '0') return false;
#if defined(_MSC_VER)
    int r[4];
    __cpuid(r, 0);
    if (r[0] < 7) return false;
    __cpuid(r, 1);
    if (!((r[2] >> 27) & 1)) return false;                 // OSXSAVE
    if ((_xgetbv(0) & 0xE6) != 0xE6) return false;          // YMM, opmask, ZMM_Hi256 y Hi16_ZMM
    __cpuidex(r, 7, 0);
    const bool f = (r[1] >> 16) & 1, dq = (r[1] >> 17) & 1, bw = (r[1] >> 30) & 1, vl = (r[1] >> 31) & 1;
    const bool vnni = (r[2] >> 11) & 1;
    return f && dq && bw && vl && vnni;
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx512f") && __builtin_cpu_supports("avx512bw") && __builtin_cpu_supports("avx512dq") &&
           __builtin_cpu_supports("avx512vl") && __builtin_cpu_supports("avx512vnni");
#endif
#endif
}

struct Tabla {
    KernelTipo k[64];
    KernelBloque b[64];
    bool avx2 = false, avx512 = false;
    const char * simd = "genérico";
    Tabla() {
        cece_ggml_iniciar_tablas();
        const bool avx2 = hay_avx2();
        const bool avx512 = avx2 && hay_avx512();
#if defined(CECE_SIN_AVX2) || !(defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86))
#define ELIGE(n) (FnDot) cece_gen_##n
#define ELIGE_Q(n) (FnCuant) cece_gen_##n
#elif defined(CECE_HAY_AVX512)
#define ELIGE(n) (avx512 ? (FnDot) cece_avx512_##n : avx2 ? (FnDot) cece_avx2_##n : (FnDot) cece_gen_##n)
#define ELIGE_Q(n) (avx512 ? (FnCuant) cece_avx512_##n : avx2 ? (FnCuant) cece_avx2_##n : (FnCuant) cece_gen_##n)
#else
#define ELIGE(n) (avx2 ? (FnDot) cece_avx2_##n : (FnDot) cece_gen_##n)
#define ELIGE_Q(n) (avx2 ? (FnCuant) cece_avx2_##n : (FnCuant) cece_gen_##n)
#endif
        if (avx2) simd = "AVX2";
        if (avx512) simd = "AVX-512";
        this->avx2 = avx2;
        this->avx512 = avx512;
        const FnCuant q80 = ELIGE_Q(quantize_row_q8_0), q81 = ELIGE_Q(quantize_row_q8_1);
        FnCuant q8k = ELIGE_Q(quantize_row_q8_K);  // en x86, ggml usa aquí la versión escalar de referencia
#if defined(CECE_HAY_SIMD_AVX2)
        if (avx2) q8k = avx2::cuantizar_q8_K;  // los mismos bytes, con AVX2
#endif
#if defined(CECE_HAY_SIMD_AVX512) && defined(CECE_HAY_AVX512)
        if (avx512) q8k = avx512::cuantizar_q8_K;
#endif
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
#if defined(CECE_HAY_REPACK)
        const char * no = std::getenv("CECE_NUCLEO_SIN_REPACK");
        if (avx2 && !(no && *no && *no != '0')) {
            auto bloque = [&](Tipo t, Tipo v, int elems, size_t bytes_bloque, auto reord, auto gemm, auto gemv) {
                KernelBloque & x = b[(int) t];
                x.tipo_vec = v;
                x.elems = elems;
                x.bytes_x8 = 8 * bytes_bloque;
                x.reordenar = reord;
                x.gemm = gemm;
                x.gemv = gemv;
            };
#if defined(CECE_HAY_AVX512)
            if (avx512) {  // el gemm de Q4_K y Q4_0 tiene camino AVX-512 (16 columnas a la vez)
                bloque(Tipo::Q4_K, Tipo::Q8_K, 256, 144, cece_avx512_reordenar_q4_K_8, cece_avx512_ggml_gemm_q4_K_8x8_q8_K, cece_avx512_ggml_gemv_q4_K_8x8_q8_K);
                bloque(Tipo::Q4_0, Tipo::Q8_0, 32, 18, cece_avx512_reordenar_q4_0_8, cece_avx512_ggml_gemm_q4_0_8x8_q8_0, cece_avx512_ggml_gemv_q4_0_8x8_q8_0);
                bloque(Tipo::IQ4_NL, Tipo::Q8_0, 32, 18, cece_avx512_reordenar_iq4_nl_8, cece_avx512_ggml_gemm_iq4_nl_8x8_q8_0, cece_avx512_ggml_gemv_iq4_nl_8x8_q8_0);
                bloque(Tipo::MXFP4, Tipo::Q8_0, 32, 17, cece_avx512_reordenar_mxfp4_8, cece_avx512_ggml_gemm_mxfp4_8x8_q8_0, cece_avx512_ggml_gemv_mxfp4_8x8_q8_0);
            } else
#endif
            {
            bloque(Tipo::Q4_K, Tipo::Q8_K, 256, 144, cece_reordenar_q4_K_8, cece_ggml_gemm_q4_K_8x8_q8_K, cece_ggml_gemv_q4_K_8x8_q8_K);
            bloque(Tipo::Q4_0, Tipo::Q8_0, 32, 18, cece_reordenar_q4_0_8, cece_ggml_gemm_q4_0_8x8_q8_0, cece_ggml_gemv_q4_0_8x8_q8_0);
            bloque(Tipo::IQ4_NL, Tipo::Q8_0, 32, 18, cece_reordenar_iq4_nl_8, cece_ggml_gemm_iq4_nl_8x8_q8_0, cece_ggml_gemv_iq4_nl_8x8_q8_0);
            bloque(Tipo::MXFP4, Tipo::Q8_0, 32, 17, cece_reordenar_mxfp4_8, cece_ggml_gemm_mxfp4_8x8_q8_0, cece_ggml_gemv_mxfp4_8x8_q8_0);
            }
        }
#endif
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

bool cpu_con_avx2() {
#if defined(CECE_HAY_REPACK)
    return tabla().avx2;
#else
    return false;
#endif
}

bool cpu_con_avx512() {
#if defined(CECE_HAY_AVX512)
    return tabla().avx512;
#else
    return false;
#endif
}

bool tiny_sabe(Tipo a) {
#if defined(CECE_HAY_REPACK)
    static const bool apagado = [] {
        const char * no = std::getenv("CECE_NUCLEO_SIN_TINY");
        return no && *no && *no != '0';
    }();
    if (apagado || !tabla().avx2 || !g_tiny.load(std::memory_order_relaxed)) return false;
    return a == Tipo::Q8_0 || a == Tipo::Q4_0 || a == Tipo::Q5_0 || a == Tipo::IQ4_NL || a == Tipo::F32 || a == Tipo::F16;
#else
    (void) a;
    return false;
#endif
}

bool producto_tiny(Tipo a, int64_t m, int64_t n, int64_t k, const void * A, int64_t lda, const void * B, int64_t ldb, float * C,
                   int64_t ldc) {
#if defined(CECE_HAY_REPACK)
    if (!tiny_sabe(a) || n < 2) return false;
    // ggml_compute_params de un solo hilo: cada hilo del motor pasa sus filas (mismo orden de campos que en ggml)
    struct {
        int ith, nth;
        size_t wsize;
        void * wdata;
        void * threadpool;
        bool use_ref;
    } p {0, 1, 0, nullptr, nullptr, false};
    const bool flo = a == Tipo::F32 || a == Tipo::F16;
    if (flo && (m % 4 != 0 || k % 8 != 0)) return false;
#if defined(CECE_HAY_AVX512)
    if (tabla().avx512)
        return cece_avx512_llamafile_sgemm(&p, m, n, k, A, lda, B, ldb, C, ldc, (int) a, flo ? (int) Tipo::F32 : (int) Tipo::Q8_0,
                                           (int) Tipo::F32);
#endif
    return cece_llamafile_sgemm(&p, m, n, k, A, lda, B, ldb, C, ldc, (int) a, flo ? (int) Tipo::F32 : (int) Tipo::Q8_0,
                                (int) Tipo::F32);
#else
    (void) a, (void) m, (void) n, (void) k, (void) A, (void) lda, (void) B, (void) ldb, (void) C, (void) ldc;
    return false;
#endif
}

void usar_kernels(bool filas, bool bloques, bool tiny) {
    g_filas.store(filas, std::memory_order_relaxed);
    g_bloques.store(bloques, std::memory_order_relaxed);
    g_tiny.store(tiny, std::memory_order_relaxed);
}

const KernelFilas * kernel_filas(Tipo t) {
#if defined(CECE_HAY_AVX512) && defined(CECE_HAY_SIMD_AVX512)
    if (tabla().avx512 && g_filas.load(std::memory_order_relaxed)) return avx512::filas_para(t);
#endif
#if defined(CECE_HAY_SIMD_AVX2)
    static const bool con_avx2 = [] {
        const char * no = std::getenv("CECE_SIN_FILAS_AVX2");
        return tabla().avx2 && !tabla().avx512 && !(no && *no && *no != '0');
    }();
    if (con_avx2 && g_filas.load(std::memory_order_relaxed)) return avx2::filas_para(t);
#endif
    (void) t;
    return nullptr;
}

const KernelBloque * kernel_bloque(Tipo t) {
    const uint32_t i = (uint32_t) t;
    if (i >= 64) return nullptr;
    const KernelBloque & b = tabla().b[i];
    return b.gemm && g_bloques.load(std::memory_order_relaxed) ? &b : nullptr;
}

}  // namespace cece::nucleo
