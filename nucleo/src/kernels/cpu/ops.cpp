// nucleo/src/kernels/cpu/ops.cpp
#include "ops.hpp"
#include "vecdot.hpp"
#include "simd.hpp"

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

#include <cstdlib>

#include <algorithm>
#include <cstring>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <xmmintrin.h>
#endif

namespace cece::nucleo {

// ⚡ Pide a la caché, por adelantado, lo que se leerá enseguida: los bytes que vienen ~1,5 KB (o una fila) después de
// esta fila.  Con filas cortas (los expertos de un MoE: 400-600 bytes) el procesador no llega a adivinarlo solo y
// espera a la memoria en cada fila; así el cálculo de una fila tapa la espera de las siguientes (1,5-2x en el banco).
// Pedir de más no falla nunca: si la dirección no existe, el procesador lo ignora.
static inline void adelantar(const uint8_t * fila, size_t bytes) {
    const uint8_t * p = fila + std::max<size_t>(1536, bytes);
    for (size_t o = 0; o < bytes; o += 64) {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
        _mm_prefetch((const char *) (p + o), _MM_HINT_T0);
#elif defined(__GNUC__) || defined(__clang__)
        __builtin_prefetch(p + o, 0, 3);
#else
        (void) p;
#endif
    }
}

namespace {
bool usar_avx2() {
#if defined(CECE_HAY_SIMD_AVX2)
    static const bool si = cpu_con_avx2();
    return si;
#else
    return false;
#endif
}
bool usar_avx512() {
#if defined(CECE_HAY_SIMD_AVX512)
    static const bool si = cpu_con_avx512();
    return si;
#else
    return false;
#endif
}
}  // namespace

float producto(const float * a, const float * b, int64_t n) {
#if defined(CECE_HAY_SIMD_AVX2)
#if defined(CECE_HAY_SIMD_AVX512)
    if (usar_avx512()) return avx512::producto(a, b, n);
#endif
    if (usar_avx2()) return avx2::producto(a, b, n);
#endif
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
FnMatmulGpuVarios g_matmul_gpu_varios = nullptr;

void matmul_varios(Hilos & h, const Peso * const * w, float * const * y, int nw, const float * x) {
    if (nw > 1 && w[0]->gpu && g_matmul_gpu_varios && g_matmul_gpu_varios(w, y, nw, x, 1)) return;  // un solo envío
    // Solo si todas tienen kernel cuantizado en la CPU y las mismas columnas; si no, una a una.
    bool juntos = nw > 1 && kernels_activos();
    std::vector<const KernelTipo *> k((size_t) nw);
    for (int i = 0; i < nw && juntos; ++i) {
        k[i] = kernel_para(w[i]->tipo);
        juntos = k[i] && !w[i]->gpu && w[i]->ne[0] == w[0]->ne[0] && w[i]->ne[0] % info_tipo(k[i]->tipo_vec).bloque == 0;
    }
    if (!juntos) {
        for (int i = 0; i < nw; ++i) matmul(h, *w[i], x, w[i]->ne[0], y[i], w[i]->ne[1], 1);
        return;
    }
    const int64_t cols = w[0]->ne[0];
    bool filas = true;
    for (int i = 0; i < nw && filas; ++i) {
        const KernelFilas * kf = kernel_filas(w[i]->tipo);
        filas = kf && kf->tipo_vec == k[i]->tipo_vec && cols % kf->multiplo == 0;
    }
    if (filas) {
        // ⚡ Núcleo de filas: una entrada preparada por formato de peso y cada hilo recorre sus filas de cada matriz.
        std::vector<Entrada> en((size_t) nw);
        std::vector<int> de((size_t) nw);
        for (int i = 0; i < nw; ++i) {
            de[i] = i;
            for (int j = 0; j < i; ++j) if (w[j]->tipo == w[i]->tipo) { de[i] = j; break; }
            if (de[i] == i) en[i].preparar(h, w[i]->tipo, x, cols, 1, cols);
        }
        std::vector<int64_t> ini((size_t) nw + 1, 0);
        for (int i = 0; i < nw; ++i) ini[i + 1] = ini[i] + w[i]->ne[1];
        h.para(ini[nw], [&](int64_t a, int64_t b, int) {
            for (int i = 0; i < nw; ++i) {
                const int64_t ra = std::max(a, ini[i]), rb = std::min(b, ini[i + 1]);
                if (ra < rb) en[de[i]].filas(*w[i], w[i]->fila(ra - ini[i]), rb - ra, y[i] + (ra - ini[i]), 1);
            }
        }, 16);
        return;
    }
    // La entrada, cuantizada una vez por cada formato de entrada distinto (Q8_0, Q8_K...).
    std::vector<std::vector<uint8_t>> xq((size_t) nw);
    std::vector<const uint8_t *> xp((size_t) nw);
    for (int i = 0; i < nw; ++i) {
        int igual = -1;
        for (int j = 0; j < i; ++j) if (k[j]->tipo_vec == k[i]->tipo_vec) { igual = j; break; }
        if (igual >= 0) { xp[i] = xp[igual]; continue; }
        xq[i].resize(bytes_fila(k[i]->tipo_vec, cols));
        k[i]->cuantizar(x, xq[i].data(), cols);
        xp[i] = xq[i].data();
    }
    std::vector<int64_t> ini((size_t) nw + 1, 0);
    std::vector<size_t> bw((size_t) nw);
    for (int i = 0; i < nw; ++i) {
        ini[i + 1] = ini[i] + w[i]->ne[1];
        bw[i] = bytes_fila(w[i]->tipo, cols);
    }
    h.para(ini[nw], [&](int64_t a, int64_t b, int) {
        int i = (int) (std::upper_bound(ini.begin(), ini.end(), a) - ini.begin()) - 1;
        for (int64_t r = a; r < b; ++r) {
            while (r >= ini[i + 1]) ++i;
            const uint8_t * fr = w[i]->fila(r - ini[i]);
            adelantar(fr, bw[i]);
            float s;
            k[i]->dot((int) cols, &s, 0, fr, 0, xp[i], 0, 1);
            y[i][r - ini[i]] = s;
        }
    }, 16);
}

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
    const KernelFilas * kf = k ? kernel_filas(w.tipo) : nullptr;
    if (kf && (kf->tipo_vec != k->tipo_vec || cols % kf->multiplo != 0)) kf = nullptr;
    if (!kf && n_tok >= kTokBloques && ((k && kernel_bloque(w.tipo)) || tiny_sabe(w.tipo))) {
        // Leer el prompt: núcleo de 8 filas x 4 tokens (repack de ggml, pesos reordenados al vuelo) o tinyBLAS.
        static thread_local Entrada propia;  // la de este hilo (en el reparto, los otros usan esta, no la suya)
        Entrada & en = propia;
        en.preparar(h, w.tipo, x, ld_x, n_tok, cols, nullptr, true);
        h.para((filas + 7) / 8, [&](int64_t a, int64_t b, int) {
            const int64_t fa = a * 8, fb = std::min<int64_t>(filas, b * 8);
            en.bloque(w, matriz, r0 + fa, fb - fa, y + r0 + fa, ld_y);
        });
        return;
    }
    if (kf) {
        // ⚡ Núcleo de filas (AVX-512): cada fila se desempaqueta una vez para todos los tokens.
        static thread_local Entrada propia;
        Entrada & en = propia;
        en.preparar(h, w.tipo, x, ld_x, n_tok, cols);
        h.para(filas, [&](int64_t a, int64_t b, int) { en.filas(w, w.fila(r0 + a, matriz), b - a, y + r0 + a, ld_y); }, minimo);
        return;
    }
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
        const size_t bw = bytes_fila(w.tipo, cols);
        h.para(filas, [&](int64_t a, int64_t b, int) {
            for (int64_t r = a; r < b; ++r) {
                const uint8_t * fr = w.fila(r0 + r, matriz);
                adelantar(fr, bw);
                for (int t = 0; t < n_tok; ++t) {
                    float s;
                    k->dot((int) cols, &s, 0, fr, 0, xqp + t * qb, 0, 1);
                    y[t * ld_y + r0 + r] = s;
                }
            }
        }, minimo);
        return;
    }
    // Resto (F16, BF16...): cada hilo convierte una fila a float una vez y la usa con todos los tokens.  El búfer se
    // declara dentro del reparto: un thread_local de la función solo se construye (y se libera al acabar el hilo) en
    // el hilo que pasa por su declaración; los demás usaban uno sin construir que no se liberaba nunca.
    h.para(filas, [&](int64_t a, int64_t b, int) {
        static thread_local std::vector<float> buf;
        if ((int64_t) buf.size() < cols) buf.resize((size_t) cols);
        for (int64_t r = a; r < b; ++r) {
            descuantizar(w.tipo, w.fila(r0 + r, matriz), buf.data(), cols);
            for (int t = 0; t < n_tok; ++t) y[t * ld_y + r0 + r] = producto(buf.data(), x + t * ld_x, cols);
        }
    }, minimo);
}

namespace {
// 4 tokens ya cuantizados (Q8_0 o Q8_K, seguidos) -> el formato intercalado de 8 en 8 bytes que leen los núcleos de
// bloques (block_q8_0x4 / block_q8_Kx4 de ggml-cpu/repack.h, mismo orden que ggml_quantize_mat_*_4x8).
void intercalar4(Tipo t, const uint8_t * src, size_t qb, int64_t cols, uint8_t * dst) {
    if (t == Tipo::Q8_K) {
        constexpr size_t B = 4 + 256 + 32;  // block_q8_K: d, qs[256], bsums[16]
        const int64_t nb = cols / 256;
        for (int64_t i = 0; i < nb; ++i) {
            uint8_t * o = dst + (size_t) i * 4 * B;  // block_q8_Kx4: d[4], qs[1024], bsums[64]
            for (int r = 0; r < 4; ++r) {
                const uint8_t * b = src + r * qb + (size_t) i * B;
                std::memcpy(o + r * 4, b, 4);
                for (int c = 0; c < 32; ++c) std::memcpy(o + 16 + (size_t) (c * 4 + r) * 8, b + 4 + c * 8, 8);
                const int16_t * bs = (const int16_t *) (b + 4 + 256);
                int16_t * obs = (int16_t *) (o + 16 + 1024);
                for (int g = 0; g < 16; ++g) obs[16 * (g / 4) + 4 * r + (g % 4)] = bs[g];
            }
        }
    } else {  // Q8_0
        constexpr size_t B = 2 + 32;  // block_q8_0: d (f16), qs[32]
        const int64_t nb = cols / 32;
        for (int64_t i = 0; i < nb; ++i) {
            uint8_t * o = dst + (size_t) i * 4 * B;  // block_q8_0x4: d[4] (f16), qs[128]
            for (int r = 0; r < 4; ++r) {
                const uint8_t * b = src + r * qb + (size_t) i * B;
                std::memcpy(o + r * 2, b, 2);
                for (int c = 0; c < 4; ++c) std::memcpy(o + 8 + (size_t) (c * 4 + r) * 8, b + 2 + c * 8, 8);
            }
        }
    }
}
}  // namespace

void Entrada::preparar(Hilos & h, Tipo tipo_peso, const float * x, int64_t ld, int n, int64_t cols, const int * idx,
                       bool bloques) {
    tipo_ = tipo_peso;
    x_ = x;
    idx_ = idx;
    ld_ = ld;
    cols_ = cols;
    bw_ = bytes_fila(tipo_peso, cols);
    n_ = n;
    k_ = nullptr;
    kb_ = nullptr;
    kf_ = nullptr;
    if (tipo_peso == Tipo::F32 || !kernels_activos()) return;
    const KernelTipo * k = kernel_para(tipo_peso);
    if (!k || cols % info_tipo(k->tipo_vec).bloque != 0) return;
    k_ = k;
    kf_ = nullptr;
    kb_ = nullptr;
    qb_ = bytes_fila(k->tipo_vec, cols);
    {
        // ⚡ Con AVX-512, el núcleo de filas va mejor que el de bloques (repack) y que tinyBLAS con cualquier número de
        // tokens (medido: leer el prompt, ~8 % más rápido; comprobar 2-8 tokens, 1,5-2,5x).
        const KernelFilas * kf = kernel_filas(tipo_peso);
        if (kf && kf->tipo_vec == k->tipo_vec && cols % kf->multiplo == 0) {
            // Núcleo de filas: cada token, cuantizado como ggml y pasado al formato que lee el núcleo.
            // Cada token, cuantizado como ggml, pasado al formato del núcleo y colocado en su tanda.
            kf_ = kf;
            const size_t q0 = qb_;
            qb_ = kf->bytes(cols);
            if (q_.size() < qb_ * (size_t) n) q_.resize(qb_ * (size_t) n);
            auto hacer = [&](int64_t a, int64_t b) {
                static thread_local std::vector<uint8_t> tmp, tmp2;
                if (tmp.size() < q0) tmp.resize(q0);
                if (tmp2.size() < qb_) tmp2.resize(qb_);
                for (int64_t t = a; t < b; ++t) {
                    k->cuantizar(fila_x((int) t), tmp.data(), cols);
                    if (kf->preparar) kf->preparar(tmp.data(), tmp2.data(), cols);
                    colocar((int) t, kf->preparar ? tmp2.data() : tmp.data());
                }
            };
            if (n > 1 && (int64_t) n * cols >= 8192) h.para(n, [&](int64_t a, int64_t b, int) { hacer(a, b); });
            else hacer(0, n);
            return;
        }
    }
    const KernelBloque * kb = bloques && n >= kTokBloques ? kernel_bloque(tipo_peso) : nullptr;
    if (kb && (cols % kb->elems != 0 || kb->tipo_vec != k->tipo_vec)) kb = nullptr;
    kb_ = kb;
    if (q_.size() < qb_ * (size_t) n) q_.resize(qb_ * (size_t) n);
    uint8_t * q = q_.data();
    const int n4 = kb ? n - n % 4 : 0;  // los grupos de 4 tokens van intercalados; el resto, normales
    auto hacer = [&](int64_t a, int64_t b) {
        static thread_local std::vector<uint8_t> cuatro;
        for (int64_t g = a; g < b; ++g) {
            if (g < n4 / 4) {
                // cada token se cuantiza igual que token a token y luego se intercala: mismos números que dot()
                if (cuatro.size() < 4 * qb_) cuatro.resize(4 * qb_);
                for (int i = 0; i < 4; ++i) k->cuantizar(fila_x((int) (g * 4 + i)), cuatro.data() + i * qb_, cols);
                intercalar4(k->tipo_vec, cuatro.data(), qb_, cols, q + (size_t) g * 4 * qb_);
            } else {
                const int t = n4 + (int) (g - n4 / 4);
                k->cuantizar(fila_x(t), q + (size_t) t * qb_, cols);
            }
        }
    };
    const int64_t unidades = n4 / 4 + (n - n4);
    if (unidades > 1) h.para(unidades, [&](int64_t a, int64_t b, int) { hacer(a, b); });
    else hacer(0, unidades);
}

void Entrada::colocar(int t, const uint8_t * src) {
    const size_t B = kf_->bloque, nb = qb_ / B;
    const int ta = t / kTanda, u = t % kTanda, k = std::min(kTanda, n_ - ta * kTanda);
    uint8_t * base = q_.data() + (size_t) ta * kTanda * qb_;
    if (k == 1) {
        std::memcpy(base, src, qb_);
        return;
    }
    for (size_t i = 0; i < nb; ++i) std::memcpy(base + (i * (size_t) k + (size_t) u) * B, src + i * B, B);
}

size_t Entrada::preparar_tokens(Hilos & h, Tipo tipo_peso, const float * x, int64_t ld, int n, int64_t cols,
                                std::vector<uint8_t> & dst) {
    const KernelTipo * k = kernels_activos() ? kernel_para(tipo_peso) : nullptr;
    const KernelFilas * kf = k ? kernel_filas(tipo_peso) : nullptr;
    if (!kf || kf->tipo_vec != k->tipo_vec || cols % kf->multiplo != 0) return 0;
    const size_t q0 = bytes_fila(k->tipo_vec, cols), qb = kf->bytes(cols);
    if (dst.size() < qb * (size_t) n) dst.resize(qb * (size_t) n);
    h.para(n, [&](int64_t a, int64_t b, int) {
        static thread_local std::vector<uint8_t> tmp;
        if (tmp.size() < q0) tmp.resize(q0);
        for (int64_t t = a; t < b; ++t) {
            uint8_t * o = dst.data() + (size_t) t * qb;
            k->cuantizar(x + t * ld, kf->preparar ? tmp.data() : o, cols);
            if (kf->preparar) kf->preparar(tmp.data(), o, cols);
        }
    });
    return qb;
}

void Entrada::preparar_copia(Tipo tipo_peso, const uint8_t * base, size_t qb, const int * idx, int n, int64_t cols) {
    tipo_ = tipo_peso;
    k_ = kernel_para(tipo_peso);
    kf_ = kernel_filas(tipo_peso);
    kb_ = nullptr;
    x_ = nullptr;
    idx_ = nullptr;
    n_ = n;
    cols_ = cols;
    ld_ = cols;
    bw_ = bytes_fila(tipo_peso, cols);
    qb_ = qb;
    if (q_.size() < qb_ * (size_t) n) q_.resize(qb_ * (size_t) n);
    for (int t = 0; t < n; ++t) colocar(t, base + (size_t) (idx ? idx[t] : t) * qb);
}

float Entrada::dot(const Peso & w, const uint8_t * fila, int t) const {
    if (kf_) {  // el token t, sacado de su tanda
        const int ta = t / kTanda, u = t % kTanda, k = std::min(kTanda, n_ - ta * kTanda);
        const uint8_t * base = q_.data() + (size_t) ta * kTanda * qb_;
        static thread_local std::vector<uint8_t> tmp;
        const uint8_t * x = base;
        if (k > 1) {
            const size_t B = kf_->bloque, nb = qb_ / B;
            if (tmp.size() < qb_) tmp.resize(qb_);
            for (size_t i = 0; i < nb; ++i) std::memcpy(tmp.data() + i * B, base + (i * (size_t) k + (size_t) u) * B, B);
            x = tmp.data();
        }
        float s;
        kf_->tanda(cols_, fila, 0, 1, x, 1, &s, 1);
        return s;
    }
    if (k_) {
        if (t == 0) adelantar(fila, bw_);
        float s;
        k_->dot((int) cols_, &s, 0, fila, 0, q_.data() + (size_t) t * qb_, 0, 1);
        return s;
    }
    if (w.tipo == Tipo::F32) return producto((const float *) fila, fila_x(t), cols_);
    static thread_local std::vector<float> buf;
    if ((int64_t) buf.size() < cols_) buf.resize((size_t) cols_);
    descuantizar(w.tipo, fila, buf.data(), cols_);
    return producto(buf.data(), fila_x(t), cols_);
}

void Entrada::filas(const Peso & w, const uint8_t * fila0, int64_t nf, float * y, int64_t ld_y) const {
    if (nf <= 0) return;
    if (kf_) {
        // Con más de una tanda el núcleo pasa varias veces por las filas: de ~128 KB en ~128 KB, siguen en la caché L2.
        const int64_t paso = n_ <= kTanda ? nf : std::max<int64_t>(8, (int64_t) (131072 / std::max<size_t>(1, w.nb1)));
        for (int64_t r = 0; r < nf; r += paso) {
            const int nr = (int) std::min(paso, nf - r);
            for (int t0 = 0; t0 < n_; t0 += kTanda)
                kf_->tanda(cols_, fila0 + (size_t) r * w.nb1, w.nb1, nr, q_.data() + (size_t) t0 * qb_, std::min(kTanda, n_ - t0),
                           y + t0 * ld_y + r, ld_y);
        }
        return;
    }
    for (int64_t r = 0; r < nf; ++r) {
        const uint8_t * fila = fila0 + (size_t) r * w.nb1;
        for (int t = 0; t < n_; ++t) y[t * ld_y + r] = dot(w, fila, t);
    }
}

void Entrada::bloque(const Peso & w, int64_t matriz, int64_t f0, int64_t nf, float * y, int64_t ld_y) const {
    if (kf_) {  // núcleo de filas: cada fila una vez por tanda de tokens
        filas(w, w.fila(f0, matriz), nf, y, ld_y);
        return;
    }
    if (!kb_ && n_ >= 2 && nf > 0 && tiny_sabe(w.tipo)) {  // tinyBLAS: bloques de filas x tokens en registros
        const uint8_t * A = w.fila(f0, matriz);
        if (k_ && k_->tipo_vec == Tipo::Q8_0) {
            const size_t bb = bytes_fila(w.tipo, info_tipo(w.tipo).bloque);  // bytes de un bloque del peso
            if (w.nb1 % bb == 0 && producto_tiny(w.tipo, nf, n_, cols_ / 32, A, (int64_t) (w.nb1 / bb), q_.data(), (int64_t) (qb_ / 34), y, ld_y))
                return;
        } else if (!k_ && !idx_ && (w.tipo == Tipo::F32 || w.tipo == Tipo::F16)) {
            const size_t eb = w.tipo == Tipo::F32 ? 4 : 2;
            if (w.nb1 % eb == 0 && producto_tiny(w.tipo, nf, n_, cols_, A, (int64_t) (w.nb1 / eb), x_, ld_, y, ld_y)) return;
        }
    }
    if (!kb_) {  // fila a fila
        if (!k_ && w.tipo != Tipo::F32) {  // la fila a float una vez para todos los tokens
            static thread_local std::vector<float> buf;
            if ((int64_t) buf.size() < cols_) buf.resize((size_t) cols_);
            for (int64_t r = 0; r < nf; ++r) {
                descuantizar(w.tipo, w.fila(f0 + r, matriz), buf.data(), cols_);
                for (int t = 0; t < n_; ++t) y[t * ld_y + r] = producto(buf.data(), fila_x(t), cols_);
            }
            return;
        }
        for (int64_t r = 0; r < nf; ++r) {
            const uint8_t * fila = w.fila(f0 + r, matriz);
            for (int t = 0; t < n_; ++t) y[t * ld_y + r] = dot(w, fila, t);
        }
        return;
    }
    // 8 filas x 4 tokens (ggml): se reordenan G grupos de 8 filas y se multiplican por todos los tokens.
    constexpr int G = 4;
    const int nb = (int) (cols_ / kb_->elems);
    const size_t bx8 = kb_->bytes_x8 * (size_t) nb;
    static thread_local std::vector<uint8_t> buf, ocho;
    static thread_local std::vector<float> tmp;
    if (buf.size() < bx8 * G) buf.resize(bx8 * G);
    const int n4 = n_ - n_ % 4;
    for (int64_t r = 0; r < nf; r += 8 * G) {
        const int64_t cuantas = std::min<int64_t>(8 * G, nf - r);
        const int grupos = (int) ((cuantas + 7) / 8);
        for (int g = 0; g < grupos; ++g) {
            const int64_t fr = r + g * 8;
            const int64_t validas = std::min<int64_t>(8, nf - fr);
            if (validas == 8) {
                kb_->reordenar(w.fila(f0 + fr, matriz), w.nb1, nb, buf.data() + g * bx8);
            } else {  // último grupo incompleto: se repite la última fila
                if (ocho.size() < 8 * w.nb1) ocho.resize(8 * w.nb1);
                for (int i = 0; i < 8; ++i) std::memcpy(ocho.data() + i * w.nb1, w.fila(f0 + fr + std::min<int64_t>(i, validas - 1), matriz), w.nb1);
                kb_->reordenar(ocho.data(), w.nb1, nb, buf.data() + g * bx8);
            }
        }
        const int nc = grupos * 8;
        const bool justo = cuantas == nc;
        float * dst = y + r;
        int64_t ld = ld_y;
        if (!justo) {
            if ((int64_t) tmp.size() < (int64_t) n_ * nc) tmp.resize((size_t) n_ * nc);
            dst = tmp.data();
            ld = nc;
        }
        if (n4 > 0) kb_->gemm((int) cols_, dst, (size_t) ld, buf.data(), q_.data(), n4, nc);
        for (int t = n4; t < n_; ++t) kb_->gemv((int) cols_, dst + t * ld, (size_t) ld, buf.data(), q_.data() + (size_t) t * qb_, 1, nc);
        if (!justo)
            for (int t = 0; t < n_; ++t) std::memcpy(y + t * ld_y + r, dst + t * ld, (size_t) cuantas * 4);
    }
}

void rms_norm(const float * x, const float * w, float * y, int64_t n, float eps) {
    double s = 0;
    for (int64_t i = 0; i < n; ++i) s += (double) x[i] * x[i];
    const float escala = 1.0f / std::sqrt((float) (s / (double) n) + eps);
    if (w) for (int64_t i = 0; i < n; ++i) y[i] = x[i] * escala * w[i];
    else for (int64_t i = 0; i < n; ++i) y[i] = x[i] * escala;
}

void silu_por(const float * g, const float * u, float * d, int64_t n) {
#if defined(CECE_HAY_SIMD_AVX2)
#if defined(CECE_HAY_SIMD_AVX512)
    if (usar_avx512()) return avx512::silu_por(g, u, d, n);
#endif
    if (usar_avx2()) return avx2::silu_por(g, u, d, n);
#endif
    for (int64_t i = 0; i < n; ++i) d[i] = silu(g[i]) * u[i];
}

void softmax(float * x, int64_t n) {
#if defined(CECE_HAY_SIMD_AVX2)
#if defined(CECE_HAY_SIMD_AVX512)
    if (usar_avx512()) return avx512::softmax(x, n);
#endif
    if (usar_avx2()) return avx2::softmax(x, n);
#endif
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

void Rope::tabla(int64_t pos, float * cs) const {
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
        cs[i0] = std::cos(th) * mscale;
        cs[i0 + 1] = std::sin(th) * mscale;
        theta *= theta_escala;
    }
}

void Rope::aplicar_con(float * x, const float * cs, int desplaza) const {
    float * v = x + desplaza;
    // normal: pares (i0, i0+1); neox: (i0/2, i0/2 + n_dims/2)
    const bool mitades = neox || imrope;
    for (int i0 = 0; i0 < n_dims; i0 += 2) {
        const float c = cs[i0], s = cs[i0 + 1];
        const int a = mitades ? i0 / 2 : i0, b = mitades ? i0 / 2 + n_dims / 2 : i0 + 1;
        const float x0 = v[a], x1 = v[b];
        v[a] = x0 * c - x1 * s;
        v[b] = x0 * s + x1 * c;
    }
}

void Rope::aplicar(float * x, int64_t pos, int desplaza) const {
    std::vector<float> cs((size_t) std::max(2, n_dims));
    tabla(pos, cs.data());
    aplicar_con(x, cs.data(), desplaza);
}

namespace {
// 16 filas de la memoria K/V en float (para las CPU sin AVX2: ARM y x86 antiguos).
const float * filas_kv(const VistaKV & x, int64_t j0, int64_t cnt, float * buf) {
    const uint8_t * b = x.bloques[j0 / kFilasKV] + x.ini;
    const int64_t r = j0 % kFilasKV, d = x.d;
    if (x.tipo == TipoKV::F32) return (const float *) b + r * d;
    if (x.tipo == TipoKV::F16) {
        const uint16_t * s = (const uint16_t *) b + r * d;
        int64_t i = 0;
#if defined(__aarch64__) && defined(__ARM_NEON)
        for (; i + 4 <= cnt * d; i += 4) vst1q_f32(buf + i, vcvt_f32_f16(vreinterpret_f16_u16(vld1_u16(s + i))));
#endif
        for (; i < cnt * d; ++i) buf[i] = f16_a_f32(s[i]);
        return buf;
    }
    const int8_t * s = (const int8_t *) b + r * d;
    const float * e = (const float *) (b + x.escalas) + r * x.grupos;
    for (int64_t f = 0; f < cnt; ++f, s += d, e += x.grupos)
        for (int64_t g = 0; g < x.grupos; ++g) {
            const float ee = e[g];
            float * o = buf + f * d;
            for (int64_t i = g * kGrupoKV, fin = std::min(d, i + kGrupoKV); i < fin; ++i) o[i] = ee * (float) s[i];
        }
    return buf;
}
}  // namespace

void atencion_kv(const float * const * qs, const int64_t * npos, int nq, const VistaKV & K, const VistaKV & V, int64_t d_k,
                 int64_t d_v, float escala, float * const * sal, float * p) {
#if defined(CECE_HAY_SIMD_AVX2)
#if defined(CECE_HAY_SIMD_AVX512)
    if (usar_avx512()) return avx512::atencion_kv(qs, npos, nq, K, V, d_k, d_v, escala, sal, p);
#endif
    if (usar_avx2()) return avx2::atencion_kv(qs, npos, nq, K, V, d_k, d_v, escala, sal, p);
#endif
    int64_t maxp = 0;
    for (int i = 0; i < nq; ++i) maxp = std::max(maxp, npos[i]);
    std::vector<float> buf((size_t) (16 * std::max(K.d, V.d)));
    for (int64_t j0 = 0; j0 < maxp; j0 += 16) {
        const float * f = filas_kv(K, j0, std::min<int64_t>(16, maxp - j0), buf.data());
        for (int i = 0; i < nq; ++i)
            for (int64_t j = j0; j < std::min(npos[i], j0 + 16); ++j) p[i * maxp + j] = producto(qs[i], f + (j - j0) * K.d, d_k) * escala;
    }
    for (int i = 0; i < nq; ++i) {
        softmax(p + i * maxp, npos[i]);
        std::fill(sal[i], sal[i] + d_v, 0.0f);
    }
    for (int64_t j0 = 0; j0 < maxp; j0 += 16) {
        const float * f = filas_kv(V, j0, std::min<int64_t>(16, maxp - j0), buf.data());
        for (int i = 0; i < nq; ++i) {
            float * o = sal[i];
            for (int64_t j = j0; j < std::min(npos[i], j0 + 16); ++j) {
                const float pj = p[i * maxp + j];
                if (pj == 0.0f) continue;
                const float * v = f + (j - j0) * V.d;
                for (int64_t d = 0; d < d_v; ++d) o[d] += pj * v[d];
            }
        }
    }
}

}  // namespace cece::nucleo
