// nucleo/src/kernels/cpu/vecdot.hpp
#pragma once

#include "../../quant/tipos.hpp"

#include <cstddef>
#include <cstdint>

namespace cece::nucleo {

struct KernelTipo {
    Tipo tipo_vec = Tipo::F32;  // formato al que se cuantiza la entrada (Q8_0, Q8_1 o Q8_K)
    void (*dot)(int n, float * s, size_t bs, const void * x, size_t bx, const void * y, size_t by, int nrc) = nullptr;
    void (*cuantizar)(const float * x, void * y, int64_t n) = nullptr;
};

// Kernel cuantizado para un formato de peso (nullptr: se usa el camino en float).
const KernelTipo * kernel_para(Tipo t);

// Núcleos "repack" (copiados de ggml-cpu, MIT): 8 filas de pesos x 4 tokens a la vez, para leer el prompt.
// Las filas se reordenan al vuelo (8 seguidas a un bloque intercalado), así no hace falta otra copia del modelo.
struct KernelBloque {
    Tipo tipo_vec = Tipo::F32;  // la entrada: Q8_0 o Q8_K
    int elems = 0;              // valores por bloque del formato (32 o 256)
    size_t bytes_x8 = 0;        // un bloque intercalado de 8 filas (= 8 bloques normales)
    void (*reordenar)(const void * filas, size_t bytes_fila, int bloques, void * dst) = nullptr;
    void (*gemm)(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc) = nullptr;
    void (*gemv)(int n, float * s, size_t bs, const void * vx, const void * vy, int nr, int nc) = nullptr;
};
// tinyBLAS (llamafile, copiado de ggml-cpu, MIT): C[j*ldc + i] = fila i de A · columna j de B, para m filas y n tokens.
// A en su formato (Q8_0, Q4_0, Q5_0, IQ4_NL con B en Q8_0; F32/F16 con B en float).  k, lda y ldb en bloques (o
// valores si es float).  false si no se puede (otro formato, sin AVX2, n < 2...) y entonces no ha escrito nada.
bool tiny_sabe(Tipo a);
bool producto_tiny(Tipo a, int64_t m, int64_t n, int64_t k, const void * A, int64_t lda, const void * B, int64_t ldb, float * C,
                   int64_t ldc);

// nullptr si el formato no tiene núcleo de bloques, la CPU no tiene AVX2 o CECE_NUCLEO_SIN_REPACK está puesto.
const KernelBloque * kernel_bloque(Tipo t);
const char * simd_activo();
bool cpu_con_avx2();    // AVX2 + FMA + F16C (y no apagado al compilar)
bool cpu_con_avx512();  // AVX-512 F/BW/DQ/VL + VNNI (y no apagado con CECE_SIN_AVX512)

}  // namespace cece::nucleo
