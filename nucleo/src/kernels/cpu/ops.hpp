// nucleo/src/kernels/cpu/ops.hpp - kernels de CPU del motor propio.
//
// La matemática sigue a ggml (llama.cpp) para que los resultados coincidan: sumas de normas y softmax en double,
// RoPE/YaRN con las mismas fórmulas, atención con la misma escala y el mismo reparto de cabezas.
#pragma once

#include "../../platform/hilos.hpp"
#include "../../quant/tipos.hpp"
#include "vecdot.hpp"
#include "filas.hpp"

#include <cmath>
#include <cstdint>
#include <vector>

namespace cece::nucleo {

struct BuferGpu;

// Un peso del modelo tal como está en el GGUF: filas de `ne[0]` valores, `ne[1]` filas, `ne[2]` matrices (expertos).
// Una copia de la RAM a la VRAM (un trozo de un experto que se sube a la gráfica).
struct SubidaGpu {
    BuferGpu * b;
    uint64_t off;
    const void * datos;
    uint64_t bytes;
};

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

// ⚡ Varias matrices por el mismo vector (q, k y v de la atención al escribir) en un solo reparto entre los hilos: menos
// esperas y cada hilo lee seguido.  Mismo resultado que llamar a matmul con cada una.  Un solo token.
void matmul_varios(Hilos & h, const Peso * const * w, float * const * y, int nw, const float * x);

// Entrada preparada para multiplicarla por filas de pesos de un formato: se cuantiza una sola vez (como ggml).
// Con `bloques`, si el formato tiene núcleo de 8 filas x 4 tokens (repack de ggml), la entrada se guarda intercalada
// de 4 en 4 tokens para bloque(); entonces dot() no se puede usar.
class Entrada {
  public:
    // x: filas de `cols` floats separadas `ld`.  Con `idx`, el token i es la fila idx[i] de x.
    void preparar(Hilos & h, Tipo tipo_peso, const float * x, int64_t ld, int n, int64_t cols, const int * idx = nullptr,
                  bool bloques = false);
    // ⚡ Con núcleo de filas: los n tokens de x, cuantizados y preparados una sola vez, seguidos en `dst` (devuelve los
    // bytes de cada uno; 0 si para ese peso no hay núcleo de filas).  Luego cada experto copia los suyos con
    // preparar_copia() en vez de cuantizarlos otra vez (un token va a varios expertos).
    static size_t preparar_tokens(Hilos & h, Tipo tipo_peso, const float * x, int64_t ld, int n, int64_t cols,
                                  std::vector<uint8_t> & dst);
    void preparar_copia(Tipo tipo_peso, const uint8_t * base, size_t qb, const int * idx, int n, int64_t cols);
    float dot(const Peso & w, const uint8_t * fila, int t) const;
    // ⚡ y[t * ld_y + r] = fila r (desde `fila0`, a w.nb1 bytes) por el token t, para r < nf y todos los tokens: cada
    // fila se lee y desempaqueta una vez (núcleo de filas AVX-512 si lo hay; si no, dot() fila a fila).
    void filas(const Peso & w, const uint8_t * fila0, int64_t nf, float * y, int64_t ld_y) const;
    // y[t * ld_y + r] = fila (f0 + r) del peso (matriz `matriz`) por el token t, para r < nf y todos los tokens.
    // Lo llama cada hilo con sus filas.
    void bloque(const Peso & w, int64_t matriz, int64_t f0, int64_t nf, float * y, int64_t ld_y) const;
    bool lista() const { return x_ != nullptr || kf_ != nullptr; }
    bool en_bloques() const { return kb_ != nullptr; }
    int tokens() const { return n_; }
    Tipo tipo_peso() const { return tipo_; }

  private:
    Tipo tipo_ = Tipo::F32;
    const KernelTipo * k_ = nullptr;
    const KernelBloque * kb_ = nullptr;
    const KernelFilas * kf_ = nullptr;  // con él, q_ va en su formato (qb_ bytes por token), por tandas intercaladas
    // Pone el token t (qb_ bytes en `src`) en su sitio de la tanda intercalada.
    void colocar(int t, const uint8_t * src);
    const float * x_ = nullptr;
    const int * idx_ = nullptr;
    int64_t ld_ = 0, cols_ = 0;
    int n_ = 0;
    std::vector<uint8_t> q_;
    size_t qb_ = 0;
    size_t bw_ = 0;  // bytes de una fila del peso (para pedir por adelantado las siguientes)
    const float * fila_x(int t) const { return x_ + (idx_ ? idx_[t] : t) * ld_; }
};

// Sin núcleo de filas (sin AVX-512): desde cuántos tokens compensa reordenar los pesos para el núcleo de bloques (leer
// el prompt).  Con menos (los 2-9 que comprueba la escritura especulativa, o un experto con pocos tokens) reordenar
// cuesta más de lo que ahorra y va mejor fila a fila (medido: comprobar 4-6 tokens, ~20 % menos).
constexpr int kTokBloques = 16;

// Gancho del cocinero (GPU): si está puesto y el peso está en la gráfica, matmul lo calcula allí.
using FnMatmulGpu = bool (*)(const Peso & w, const float * x, int64_t ld_x, float * y, int64_t ld_y, int n_tok,
                             int64_t matriz, int64_t r0, int64_t filas);
extern FnMatmulGpu g_matmul_gpu;
// Varias matrices por la misma entrada (n_tok filas seguidas) en un solo envío a la gráfica; cada salida, con tantas
// columnas como filas tiene su matriz.  false si no están todas en la misma gráfica.
using FnMatmulGpuVarios = bool (*)(const Peso * const * w, float * const * y, int nw, const float * x, int n_tok);
extern FnMatmulGpuVarios g_matmul_gpu_varios;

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
    // ⚡ El coseno y el seno de cada par para una posición (n_dims floats), para girar varias cabezas con una sola
    // tabla: mismos números que aplicar().
    void tabla(int64_t pos, float * cs) const;
    void aplicar_con(float * x, const float * cs, int desplaza = 0) const;
};

inline float silu(float x) { return x / (1.0f + std::exp(-x)); }
// d[i] = silu(g[i]) * u[i] (vectorial si la CPU puede).  Para que dos caminos den lo mismo, llamarla con las mismas filas.
void silu_por(const float * g, const float * u, float * d, int64_t n);
inline float sigmoide(float x) { return 1.0f / (1.0f + std::exp(-x)); }
inline float softplus(float x) { return x > 20.0f ? x : std::log1p(std::exp(x)); }
void softmax(float * x, int64_t n);

// Varias consultas que comparten K/V (cabezas de un grupo y varios tokens): cada fila de K/V se lee una vez para
// todas.  npos[i] = posiciones que ve la consulta i; p: nq * max(npos) floats de trabajo.
void atencion_grupo(const float * const * qs, const int64_t * npos, int nq, const float * K, int64_t ld_k, const float * V,
                    int64_t ld_v, int64_t d_k, int64_t d_v, float escala, float * const * sal, float * p);

// Atención causal de una cabeza de consulta contra la caché: q[d_k], K[pos][d_k], V[pos][d_v] (filas con paso ld).
void atencion(const float * q, const float * K, int64_t ld_k, const float * V, int64_t ld_v, int64_t n_pos, int64_t d_k,
              int64_t d_v, float escala, float * salida, float * tmp_puntuaciones);

}  // namespace cece::nucleo
