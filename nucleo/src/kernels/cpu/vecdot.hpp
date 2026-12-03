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
const char * simd_activo();

}  // namespace cece::nucleo
