// filas.hpp - productos de filas de pesos cuantizados por varios tokens (tandas de hasta 8): al escribir, al comprobar
// la escritura especulativa y al leer el prompt.  Cada fila se desempaqueta una vez por tanda.  Solo AVX-512
// (filas_avx512.cpp); sin él, los núcleos de ggml.
#pragma once

#include "../../quant/tipos.hpp"

#include <cstddef>
#include <cstdint>

namespace cece::nucleo {

struct KernelFilas {
    Tipo tipo_vec = Tipo::F32;  // la entrada se cuantiza primero a este formato, con el cuantizador de ggml (Q8_0 o Q8_K)
    int64_t multiplo = 0;       // las columnas tienen que ser múltiplo de esto
    size_t (*bytes)(int64_t cols) = nullptr;  // bytes de un token preparado
    // de los bytes en tipo_vec a lo que lee filas() (nullptr: se usan tal cual)
    void (*preparar)(const uint8_t * q, uint8_t * dst, int64_t cols) = nullptr;
    // y[t * ldy + r] = fila r (a `bw` bytes una de otra) · token t, para r < nr y t < nt (tokens a `qb` bytes)
    void (*filas)(int64_t cols, const uint8_t * w, size_t bw, int nr, const uint8_t * xq, size_t qb, int nt, float * y,
                  int64_t ldy) = nullptr;
};

// nullptr si el formato no tiene núcleo de filas o la CPU no tiene AVX-512 (o está apagado con CECE_SIN_AVX512).
const KernelFilas * kernel_filas(Tipo t);
// Para comparar en las pruebas (nucleo-prueba --ggml): núcleo de filas, de bloques (repack de ggml) y tinyBLAS.
void usar_kernels(bool filas, bool bloques, bool tiny);

namespace avx512 {
const KernelFilas * filas_para(Tipo t);
}

}  // namespace cece::nucleo
