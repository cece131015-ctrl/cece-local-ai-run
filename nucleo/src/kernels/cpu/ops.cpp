// nucleo/src/kernels/cpu/ops.cpp
#include "ops.hpp"
#include "vecdot.hpp"

#include <cstdlib>

#include <algorithm>
#include <cstring>

namespace cece::nucleo {

float producto(const float * a, const float * b, int64_t n) {
    // Cuatro acumuladores: el compilador lo convierte en SIMD y no espera a cada suma.
    float s0 = 0, s1 = 0, s2 = 0, s3 = 0;
    int64_t i = 0;
    for (; i + 16 <= n; i += 16) {
        for (int k = 0; k < 4; ++k) {
            s0 += a[i + k] * b[i + k];
            s1 += a[i + 4 + k] * b[i + 4 + k];
            s2 += a[i + 8 + k] * b[i + 8 + k];
            s3 += a[i + 12 + k] * b[i + 12 + k];
        }
    }
    for (; i < n; ++i) s0 += a[i] * b[i];
    return (s0 + s1) + (s2 + s3);
}

void fila_f32(const Peso & w, int64_t r, float * dst, int64_t matriz) {
    descuantizar(w.tipo, w.fila(r, matriz), dst, w.ne[0]);
}

std::vector<float> peso_f32(const Peso & w) {
    std::vector<float> v((size_t) (w.ne[0] * w.ne[1]));
    for (int64_t r = 0; r < w.ne[1]; ++r) fila_f32(w, r, v.data() + r * w.ne[0]);
    return v;
}

namespace {
bool kernels_activos() {
    static const bool si = [] {
        const char * e = std::getenv("CECE_NUCLEO_FLOAT");
        return !(e && *e && *e != '0');
    }();
    return si;
}
}  // namespace

FnMatmulGpu g_matmul_gpu = nullptr;

void matmul(Hilos & h, const Peso & w, const float * x, int64_t ld_x, float * y, int64_t ld_y, int n_tok,
            int64_t matriz, int64_t r0, int64_t filas) {
    if (filas < 0) filas = w.ne[1] - r0;
    if (w.gpu && g_matmul_gpu && g_matmul_gpu(w, x, ld_x, y, ld_y, n_tok, matriz, r0, filas)) return;
    const int64_t cols = w.ne[0];
    const int64_t minimo = n_tok > 8 ? 1 : 16;
    if (w.tipo == Tipo::F32) {  // sin conversión
        h.para(filas, [&](int64_t a, int64_t b, int) {
            for (int64_t r = a; r < b; ++r) {
                const float * fr = (const float *) w.fila(r0 + r, matriz);
                for (int t = 0; t < n_tok; ++t) y[t * ld_y + r0 + r] = producto(fr, x + t * ld_x, cols);
            }
        }, minimo);
        return;
    }
    const KernelTipo * k = kernels_activos() ? kernel_para(w.tipo) : nullptr;
    if (k && cols % info_tipo(k->tipo_vec).bloque == 0) {
        // Entrada cuantizada una vez (como ggml) y producto directo con las filas cuantizadas.
        const size_t qb = bytes_fila(k->tipo_vec, cols);
        static thread_local std::vector<uint8_t> xq;
        if (xq.size() < qb * (size_t) n_tok) xq.resize(qb * (size_t) n_tok);
        uint8_t * xqp = xq.data();
        if (n_tok > 1) {
            h.para(n_tok, [&](int64_t a, int64_t b, int) {
                for (int64_t t = a; t < b; ++t) k->cuantizar(x + t * ld_x, xqp + t * qb, cols);
            });
        } else {
            k->cuantizar(x, xqp, cols);
        }
        h.para(filas, [&](int64_t a, int64_t b, int) {
            for (int64_t r = a; r < b; ++r) {
                const uint8_t * fr = w.fila(r0 + r, matriz);
                for (int t = 0; t < n_tok; ++t) {
                    float s;
                    k->dot((int) cols, &s, 0, fr, 0, xqp + t * qb, 0, 1);
                    y[t * ld_y + r0 + r] = s;
                }
            }
        }, minimo);
        return;
    }
    // Resto (F16, BF16...): cada hilo convierte una fila a float una vez y la usa con todos los tokens.
    static thread_local std::vector<float> buf;
    h.para(filas, [&](int64_t a, int64_t b, int) {
        if ((int64_t) buf.size() < cols) buf.resize((size_t) cols);
        for (int64_t r = a; r < b; ++r) {
            descuantizar(w.tipo, w.fila(r0 + r, matriz), buf.data(), cols);
            for (int t = 0; t < n_tok; ++t) y[t * ld_y + r0 + r] = producto(buf.data(), x + t * ld_x, cols);
        }
    }, minimo);
}

void Entrada::preparar(Hilos & h, Tipo tipo_peso, const float * x, int64_t ld, int n, int64_t cols) {
    tipo_ = tipo_peso;
    x_ = x;
    ld_ = ld;
    cols_ = cols;
    k_ = nullptr;
    if (tipo_peso == Tipo::F32 || !kernels_activos()) return;
    const KernelTipo * k = kernel_para(tipo_peso);
    if (!k || cols % info_tipo(k->tipo_vec).bloque != 0) return;
    k_ = k;
    qb_ = bytes_fila(k->tipo_vec, cols);
    if (q_.size() < qb_ * (size_t) n) q_.resize(qb_ * (size_t) n);
    uint8_t * q = q_.data();
    if (n > 1) h.para(n, [&](int64_t a, int64_t b, int) { for (int64_t t = a; t < b; ++t) k->cuantizar(x + t * ld, q + t * qb_, cols); });
    else k->cuantizar(x, q, cols);
}

float Entrada::dot(const Peso & w, const uint8_t * fila, int t) const {
    if (k_) {
        float s;
        k_->dot((int) cols_, &s, 0, fila, 0, q_.data() + (size_t) t * qb_, 0, 1);
        return s;
    }
    if (w.tipo == Tipo::F32) return producto((const float *) fila, x_ + t * ld_, cols_);
    static thread_local std::vector<float> buf;
    if ((int64_t) buf.size() < cols_) buf.resize((size_t) cols_);
    descuantizar(w.tipo, fila, buf.data(), cols_);
    return producto(buf.data(), x_ + t * ld_, cols_);
}

void rms_norm(const float * x, const float * w, float * y, int64_t n, float eps) {
    double s = 0;
    for (int64_t i = 0; i < n; ++i) s += (double) x[i] * x[i];
    const float escala = 1.0f / std::sqrt((float) (s / (double) n) + eps);
    if (w) for (int64_t i = 0; i < n; ++i) y[i] = x[i] * escala * w[i];
    else for (int64_t i = 0; i < n; ++i) y[i] = x[i] * escala;
}

void softmax(float * x, int64_t n) {
    float m = -INFINITY;
    for (int64_t i = 0; i < n; ++i) m = std::max(m, x[i]);
    double s = 0;
    for (int64_t i = 0; i < n; ++i) {
        const float e = x[i] == -INFINITY ? 0.0f : std::exp(x[i] - m);
        x[i] = e;
        s += e;
    }
    const float inv = (float) (1.0 / s);
    for (int64_t i = 0; i < n; ++i) x[i] *= inv;
}

// --- RoPE / YaRN (las mismas fórmulas que ggml/src/ggml-cpu/ops.cpp y ggml.c, MIT, The ggml authors) ---
namespace {
float yarn_corr_dim(int n_dims, int n_ctx_orig, float n_rot, float base) {
    const float pi = 3.14159265358979323846f;
    return n_dims * std::log(n_ctx_orig / (n_rot * 2 * pi)) / (2 * std::log(base));
}
float yarn_ramp(float low, float high, int i0) {
    const float y = (i0 / 2 - low) / std::max(0.001f, high - low);
    return 1 - std::min(1.0f, std::max(0.0f, y));
}
}  // namespace

void Rope::aplicar(float * x, int64_t pos, int desplaza) const {
    float corr[2];
    {
        float ini = yarn_corr_dim(n_dims, ctx_original, beta_rapido, base);
        float fin = yarn_corr_dim(n_dims, ctx_original, beta_lento, base);
        ini = std::floor(ini);
        fin = std::ceil(fin);
        corr[0] = std::max(0.0f, ini);
        corr[1] = std::min((float) n_dims - 1, fin);
    }
    const float theta_escala = std::pow(base, -2.0f / n_dims);
    float theta = (float) pos;
    float * v = x + desplaza;
    const int sect = secciones[0] + secciones[1] + secciones[2] + secciones[3];
    for (int i0 = 0; i0 < n_dims; i0 += 2) {
        const float ff = factores ? factores[i0 / 2] : 1.0f;
        float th_base = theta;
        if (imrope && sect > 0) {
            // ggml_mrope_cache_init: t/h/w llevan la posición; la sección "e" vale 0 en el texto.
            const int s = (i0 / 2) % sect;
            const bool usa_pos = (s % 3 == 1 && s < 3 * secciones[1]) || (s % 3 == 2 && s < 3 * secciones[2]) ||
                                 (s % 3 == 0 && s < 3 * secciones[0]);
            if (!usa_pos) th_base = 0.0f;
        }
        const float theta_extrap = th_base / ff;
        const float theta_interp = escala_frec * theta_extrap;
        float th = theta_interp, mscale = atencion;
        if (ext != 0.0f) {
            const float mezcla = yarn_ramp(corr[0], corr[1], i0) * ext;
            th = theta_interp * (1 - mezcla) + theta_extrap * mezcla;
            mscale *= 1.0f + 0.1f * std::log(1.0f / escala_frec);
        }
        const float c = std::cos(th) * mscale, s = std::sin(th) * mscale;
        // normal: pares (i0, i0+1); neox: (i0/2, i0/2 + n_dims/2)
        const bool mitades = neox || imrope;
        const int a = mitades ? i0 / 2 : i0, b = mitades ? i0 / 2 + n_dims / 2 : i0 + 1;
        const float x0 = v[a], x1 = v[b];
        v[a] = x0 * c - x1 * s;
        v[b] = x0 * s + x1 * c;
        theta *= theta_escala;
    }
}

void atencion(const float * q, const float * K, int64_t ld_k, const float * V, int64_t ld_v, int64_t n_pos, int64_t d_k,
              int64_t d_v, float escala, float * salida, float * p) {
    for (int64_t j = 0; j < n_pos; ++j) p[j] = producto(q, K + j * ld_k, d_k) * escala;
    softmax(p, n_pos);
    std::fill(salida, salida + d_v, 0.0f);
    for (int64_t j = 0; j < n_pos; ++j) {
        const float pj = p[j];
        if (pj == 0.0f) continue;
        const float * vj = V + j * ld_v;
        for (int64_t i = 0; i < d_v; ++i) salida[i] += pj * vj[i];
    }
}

}  // namespace cece::nucleo
