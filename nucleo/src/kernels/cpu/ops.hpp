// nucleo/src/kernels/cpu/ops.hpp - kernels de CPU del motor propio.
//
// La matemática sigue a ggml (llama.cpp) para que los resultados coincidan: sumas de normas y softmax en double,
// RoPE/YaRN con las mismas fórmulas, atención con la misma escala y el mismo reparto de cabezas.
#pragma once

#include "../../platform/hilos.hpp"
#include "../../quant/tipos.hpp"
#include "vecdot.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

namespace cece::nucleo {

struct BuferGpu;

// Un peso del modelo tal como está en el GGUF: filas de `ne[0]` valores, `ne[1]` filas, `ne[2]` matrices (expertos).
struct Peso {
    Tipo tipo = Tipo::F32;
    int64_t ne[4] = {1, 1, 1, 1};
    size_t nb1 = 0;          // bytes de una fila
    size_t nb2 = 0;          // bytes de una matriz (un experto)
    const uint8_t * datos = nullptr;
    BuferGpu * gpu = nullptr;  // si también está en la gráfica (el cocinero lo calcula allí)
    uint64_t gpu_base = 0;     // byte de la matriz 0 dentro de ese búfer
    bool vacio() const { return datos == nullptr; }
    const uint8_t * fila(int64_t r, int64_t matriz = 0) const { return datos + (size_t) matriz * nb2 + (size_t) r * nb1; }
};

// Producto matriz por vectores: y[t][r] = sum_c W[r][c] * x[t][c], para t < n_tok y r en [r0, r0+filas).
// `matriz` elige el experto en pesos 3D.  ld_x/ld_y = distancia entre filas de x/y (en floats).
void matmul(Hilos & h, const Peso & w, const float * x, int64_t ld_x, float * y, int64_t ld_y, int n_tok,
            int64_t matriz = 0, int64_t r0 = 0, int64_t filas = -1);

// Entrada preparada para multiplicarla por filas de pesos de un formato: se cuantiza una sola vez (como ggml).
class Entrada {
  public:
    void preparar(Hilos & h, Tipo tipo_peso, const float * x, int64_t ld, int n, int64_t cols);
    float dot(const Peso & w, const uint8_t * fila, int t) const;
    bool lista() const { return x_ != nullptr; }
    Tipo tipo_peso() const { return tipo_; }

  private:
    Tipo tipo_ = Tipo::F32;
    const KernelTipo * k_ = nullptr;
    const float * x_ = nullptr;
    int64_t ld_ = 0, cols_ = 0;
    std::vector<uint8_t> q_;
    size_t qb_ = 0;
};

// Gancho del cocinero (GPU): si está puesto y el peso está en la gráfica, matmul lo calcula allí.
using FnMatmulGpu = bool (*)(const Peso & w, const float * x, int64_t ld_x, float * y, int64_t ld_y, int n_tok,
                             int64_t matriz, int64_t r0, int64_t filas);
extern FnMatmulGpu g_matmul_gpu;

// Una fila de un peso convertida a float (embeddings, normas, sesgos).
void fila_f32(const Peso & w, int64_t r, float * dst, int64_t matriz = 0);
std::vector<float> peso_f32(const Peso & w);  // un vector entero (normas, sesgos)

float producto(const float * a, const float * b, int64_t n);

// Normas.  rms: x / sqrt(media(x²) + eps) [* w].
void rms_norm(const float * x, const float * w, float * y, int64_t n, float eps);

// RoPE (ggml): modo normal (pares contiguos) o neox (mitades).  Gira `n_dims` valores desde `desplaza`.
struct Rope {
    int n_dims = 0;
    bool neox = true;
    float base = 10000.0f, escala_frec = 1.0f, ext = 0.0f, atencion = 1.0f, beta_rapido = 32.0f, beta_lento = 1.0f;
    int ctx_original = 4096;
    const float * factores = nullptr;  // factores por frecuencia (opcional)
    bool imrope = false;                // Qwen3.5: secciones intercaladas (texto: posiciones [p, p, p, 0])
    int secciones[4] = {0, 0, 0, 0};
    void aplicar(float * x, int64_t pos, int desplaza = 0) const;
};

inline float silu(float x) { return x / (1.0f + std::exp(-x)); }
inline float sigmoide(float x) { return 1.0f / (1.0f + std::exp(-x)); }
inline float softplus(float x) { return x > 20.0f ? x : std::log1p(std::exp(x)); }
void softmax(float * x, int64_t n);

// Atención causal de una cabeza de consulta contra la caché: q[d_k], K[pos][d_k], V[pos][d_v] (filas con paso ld).
void atencion(const float * q, const float * K, int64_t ld_k, const float * V, int64_t ld_v, int64_t n_pos, int64_t d_k,
              int64_t d_v, float escala, float * salida, float * tmp_puntuaciones);

}  // namespace cece::nucleo
