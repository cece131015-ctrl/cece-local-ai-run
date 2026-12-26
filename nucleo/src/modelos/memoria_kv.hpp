// memoria_kv.hpp - 🧠 la memoria K/V de una capa (un lado: K o V): crece por bloques de 256 tokens al usarse (los que ya hay
// no se copian) y se guarda comprimida (ver kernels/cpu/vista_kv.hpp).
#pragma once

#include "../kernels/cpu/vista_kv.hpp"
#include "../quant/tipos.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <new>
#include <utility>
#include <vector>

namespace cece::nucleo {

class LadoKV {
  public:
    LadoKV() = default;
    LadoKV(const LadoKV & o) : forma_(o.forma_), cabezas_(o.cabezas_) { copiar_bloques(o); }
    LadoKV(LadoKV && o) noexcept : forma_(o.forma_), cabezas_(o.cabezas_), bloques_(std::move(o.bloques_)) { o.bloques_.clear(); }
    LadoKV & operator=(LadoKV o) noexcept {
        std::swap(forma_, o.forma_);
        std::swap(cabezas_, o.cabezas_);
        bloques_.swap(o.bloques_);
        return *this;
    }
    ~LadoKV() { soltar(); }

    void preparar(TipoKV t, int cabezas, int64_t d) {
        soltar();
        forma_.tipo = t;
        forma_.d = d;
        cabezas_ = cabezas;
    }
    TipoKV tipo() const { return forma_.tipo; }
    int cabezas() const { return cabezas_; }
    int64_t ancho() const { return cabezas_ * forma_.d; }  // números por token
    bool vacio() const { return ancho() == 0; }
    uint64_t bytes() const { return (uint64_t) bloques_.size() * bytes_bloque(); }
    size_t bytes_bloque() const { return forma_.bytes_cabeza() * (size_t) cabezas_; }

    void reservar(int64_t filas) {
        if (vacio()) return;
        while ((int64_t) bloques_.size() * kFilasKV < filas) bloques_.push_back(nuevo_bloque());
    }
    VistaKV cabeza(int c) const {
        return {forma_.tipo, forma_.d, forma_.grupos(), forma_.bytes_cabeza() * (size_t) c, forma_.ini_escalas(), bloques_.data()};
    }

    // Fila del token `pos`: `ancho()` números, una cabeza detrás de otra.
    void poner(int64_t pos, const float * fila) {
        for (int c = 0; c < cabezas_; ++c) poner_cabeza(pos, c, fila + c * forma_.d);
    }
    void poner_cabeza(int64_t pos, int c, const float * x) {
        uint8_t * b = sitio(pos, c);
        const int64_t r = pos % kFilasKV, d = forma_.d;
        if (forma_.tipo == TipoKV::F32) { std::memcpy(b + (size_t) (r * d) * 4, x, (size_t) d * 4); return; }
        if (forma_.tipo == TipoKV::F16) {
            uint16_t * y = (uint16_t *) b + r * d;
            for (int64_t i = 0; i < d; ++i) y[i] = f32_a_f16(x[i]);
            return;
        }
        int8_t * y = (int8_t *) b + r * d;
        float * e = escalas(b, r);
        for (int64_t g = 0; g * kGrupoKV < d; ++g) {
            const int64_t n = std::min(kGrupoKV, d - g * kGrupoKV);
            const float * v = x + g * kGrupoKV;
            float m = 0;
            for (int64_t i = 0; i < n; ++i) m = std::max(m, std::fabs(v[i]));
            const float paso = m / 127.0f, inv = paso > 0 ? 1.0f / paso : 0.0f;
            e[g] = f16_a_f32(f32_a_f16(paso));  // (como ggml: así pasa a ik_llama.cpp y vuelve sin cambiar ni un bit)
            for (int64_t i = 0; i < n; ++i) y[g * kGrupoKV + i] = redondo(v[i] * inv);
        }
    }
    void leer(int64_t pos, float * fila) const {
        const int64_t r = pos % kFilasKV, d = forma_.d;
        for (int c = 0; c < cabezas_; ++c, fila += d) {
            const uint8_t * b = sitio(pos, c);
            if (forma_.tipo == TipoKV::F32) std::memcpy(fila, b + (size_t) (r * d) * 4, (size_t) d * 4);
            else if (forma_.tipo == TipoKV::F16) for (int64_t i = 0; i < d; ++i) fila[i] = f16_a_f32(((const uint16_t *) b)[r * d + i]);
            else {
                const int8_t * y = (const int8_t *) b + r * d;
                const float * e = escalas(b, r);
                for (int64_t i = 0; i < d; ++i) fila[i] = e[i / kGrupoKV] * (float) y[i];
            }
        }
    }

    // --- la fila tal como la guarda ggml.  `tipo_ggml`: 0 = F32, 1 = F16, 8 = Q8_0 (grupos de [escala f16, 32 números])
    static size_t bytes_fila_ggml(int tipo_ggml, int64_t n) { return tipo_ggml == 0 ? (size_t) n * 4 : tipo_ggml == 1 ? (size_t) n * 2 : (size_t) (n / 32) * 34; }
    bool cabe_en_q8_0() const { return forma_.d % kGrupoKV == 0; }
    void poner_ggml(int64_t pos, int tipo_ggml, const uint8_t * fila, std::vector<float> & tmp) {
        const int64_t n = ancho(), r = pos % kFilasKV, d = forma_.d;
        if (tipo_ggml == 8 && forma_.tipo == TipoKV::Q8 && cabe_en_q8_0()) {  // los mismos números: solo cambian de sitio
            for (int c = 0; c < cabezas_; ++c) {
                uint8_t * b = sitio(pos, c);
                float * e = escalas(b, r);
                for (int64_t g = 0; g < d / kGrupoKV; ++g, fila += 34) {
                    uint16_t h;
                    std::memcpy(&h, fila, 2);
                    e[g] = f16_a_f32(h);
                    std::memcpy(b + r * d + g * kGrupoKV, fila + 2, (size_t) kGrupoKV);
                }
            }
            return;
        }
        tmp.resize((size_t) n);
        if (tipo_ggml == 0) std::memcpy(tmp.data(), fila, (size_t) n * 4);
        else if (tipo_ggml == 1) for (int64_t i = 0; i < n; ++i) { uint16_t h; std::memcpy(&h, fila + i * 2, 2); tmp[(size_t) i] = f16_a_f32(h); }
        else
            for (int64_t g = 0; g < n / 32; ++g, fila += 34) {
                uint16_t h;
                std::memcpy(&h, fila, 2);
                const float e = f16_a_f32(h);
                for (int i = 0; i < 32; ++i) tmp[(size_t) (g * 32 + i)] = e * (float) (int8_t) fila[2 + i];
            }
        poner(pos, tmp.data());
    }
    void sacar_ggml(int64_t pos, int tipo_ggml, uint8_t * fila, std::vector<float> & tmp) const {
        const int64_t n = ancho(), r = pos % kFilasKV, d = forma_.d;
        if (tipo_ggml == 8 && forma_.tipo == TipoKV::Q8 && cabe_en_q8_0()) {
            for (int c = 0; c < cabezas_; ++c) {
                const uint8_t * b = sitio(pos, c);
                const float * e = escalas(b, r);
                for (int64_t g = 0; g < d / kGrupoKV; ++g, fila += 34) {
                    const uint16_t h = f32_a_f16(e[g]);
                    std::memcpy(fila, &h, 2);
                    std::memcpy(fila + 2, b + r * d + g * kGrupoKV, (size_t) kGrupoKV);
                }
            }
            return;
        }
        tmp.resize((size_t) n);
        leer(pos, tmp.data());
        if (tipo_ggml == 0) std::memcpy(fila, tmp.data(), (size_t) n * 4);
        else if (tipo_ggml == 1) for (int64_t i = 0; i < n; ++i) { const uint16_t h = f32_a_f16(tmp[(size_t) i]); std::memcpy(fila + i * 2, &h, 2); }
        else
            for (int64_t g = 0; g < n / 32; ++g, fila += 34) {
                float m = 0;
                for (int i = 0; i < 32; ++i) m = std::max(m, std::fabs(tmp[(size_t) (g * 32 + i)]));
                const float paso = m / 127.0f, inv = paso > 0 ? 1.0f / paso : 0.0f;
                const uint16_t h = f32_a_f16(paso);
                std::memcpy(fila, &h, 2);
                for (int i = 0; i < 32; ++i) fila[2 + i] = (uint8_t) redondo(tmp[(size_t) (g * 32 + i)] * inv);
            }
    }

    // Los tokens [desde, hasta) de otra memoria igual.
    void copiar(const LadoKV & de, int64_t desde, int64_t hasta) {
        if (vacio()) return;
        reservar(hasta);
        const size_t bf = (size_t) forma_.d * forma_.bytes_numeros(), be = (size_t) forma_.grupos() * 4;
        for (int64_t p = desde; p < hasta;) {
            const int64_t r = p % kFilasKV, n = std::min(hasta - p, kFilasKV - r);
            for (int c = 0; c < cabezas_; ++c) {
                uint8_t * a = sitio(p, c);
                const uint8_t * b = de.sitio(p, c);
                std::memcpy(a + (size_t) r * bf, b + (size_t) r * bf, (size_t) n * bf);
                if (forma_.tipo == TipoKV::Q8) std::memcpy(a + forma_.ini_escalas() + (size_t) r * be, b + forma_.ini_escalas() + (size_t) r * be, (size_t) n * be);
            }
            p += n;
        }
    }
    // Recorre lo usado por los tokens [0, n), a trozos seguidos: f(puntero, bytes).  (Para guardar y cargar el estado.)
    template <class F> void trozos(int64_t n, F && f) const {
        const size_t bf = (size_t) forma_.d * forma_.bytes_numeros(), be = (size_t) forma_.grupos() * 4;
        for (int64_t p = 0; p < n; p += kFilasKV)
            for (int c = 0; c < cabezas_; ++c) {
                const int64_t k = std::min(n - p, kFilasKV);
                f(sitio(p, c), (size_t) k * bf);
                if (forma_.tipo == TipoKV::Q8) f(sitio(p, c) + forma_.ini_escalas(), (size_t) k * be);
            }
    }

  private:
    FormaKV forma_;
    int cabezas_ = 0;
    std::vector<uint8_t *> bloques_;

    static int8_t redondo(float x) { return (int8_t) (int) (x + (x < 0 ? -0.5f : 0.5f)); }
    uint8_t * sitio(int64_t pos, int c) const { return bloques_[(size_t) (pos / kFilasKV)] + forma_.bytes_cabeza() * (size_t) c; }
    float * escalas(const uint8_t * b, int64_t r) const { return (float *) (b + forma_.ini_escalas()) + r * forma_.grupos(); }
    uint8_t * nuevo_bloque() const {
        uint8_t * p = (uint8_t *) ::operator new(bytes_bloque(), std::align_val_t(64));
        std::memset(p, 0, bytes_bloque());
        return p;
    }
    void copiar_bloques(const LadoKV & o) {
        for (const uint8_t * b : o.bloques_) {
            bloques_.push_back(nuevo_bloque());
            std::memcpy(bloques_.back(), b, bytes_bloque());
        }
    }
    void soltar() {
        for (uint8_t * b : bloques_) ::operator delete(b, std::align_val_t(64));
        bloques_.clear();
    }
};

}  // namespace cece::nucleo
