// lector_llama.hpp - 🔀 motor mixto: llama.cpp b12931 lee el prompt y el motor propio escribe la respuesta.
//
// llama.cpp tiene núcleos muy afinados para leer muchos tokens a la vez; el motor propio, la cocina de expertos, el
// adivino y la escritura especulativa para escribir token a token.  Aquí se juntan: llama.cpp lee lo nuevo del prompt
// con su propio contexto (en la CPU, con la memoria K/V en F16) y su caché K/V se copia en la del motor propio
// (float32), que calcula el último token del prompt y escribe la respuesta.
//
// - Sin copias del modelo: los dos motores mapean el mismo archivo, así que el sistema comparte las páginas en la RAM.
// - Conversaciones: llama.cpp guarda lo que ya leyó; si le falta un trozo que el motor propio sí tiene (lo que escribió
//   la IA, o un chat recuperado del disco), se le pasa la memoria del motor propio en vez de volver a leerlo.
// - Solo arquitecturas con atención normal (qwen2, qwen3, qwen3moe, llama, mistral3): en las demás (MLA, recurrentes)
//   lee el motor propio.  Si algo no cuadra (tamaños, tipos, formato), devuelve false y también lee el motor propio.
#pragma once

#include "motor.hpp"

#include "../nucleo/src/modelos/modelo.hpp"

#include <chrono>
#include <cstring>

namespace cece {

inline bool lector_llama_sabe(const std::string & arch) {
    return arch == "qwen2" || arch == "qwen3" || arch == "qwen3moe" || arch == "llama" || arch == "mistral3";
}

// Quien lee el prompt para el motor propio (llama.cpp o ik_llama.cpp).
class Lector {
  public:
    virtual ~Lector() = default;
    virtual bool abierto() const = 0;
    virtual const char * nombre() const = 0;
    // Lee prompt[0, hasta) (lo que ya tenía no se relee) y deja en `st` la caché de las posiciones [desde, hasta).
    virtual bool leer(const std::vector<int32_t> & prompt, int desde, int hasta, nucleo::Estado & st) = 0;
    virtual void reiniciar() = 0;
    double tok_s() const { return tok_s_; }
    const std::string & motivo() const { return motivo_; }
    int leidos() const { return leidos_; }

  protected:
    double tok_s_ = 0;
    int leidos_ = 0;
    std::string motivo_;  // por qué no pudo leer la última vez (para --verbose)
    bool fallo(const char * m) { motivo_ = m; return false; }
};

class LectorLlama : public Lector {
  public:
    ~LectorLlama() override { cerrar(); }
    const char * nombre() const override { return "llama.cpp"; }

    bool abrir(const fs::path & archivo, int n_ctx, int hilos, bool reordenar, std::string & err) {
        cerrar();
        llama_model_params mp = llama_model_default_params();
        mp.n_gpu_layers = 0;            // en la CPU: la gráfica es del motor propio
        mp.devices = sin_gpu_.data();   // lista vacía de gráficas
        mp.load_mode = LLAMA_LOAD_MODE_MMAP; // comparte las páginas del archivo con el motor propio
        mp.use_extra_bufts = reordenar; // copia reordenada de los pesos (lee más rápido, pero ocupa RAM)
        g_silenciar_llama = true;
        modelo_ = llama_model_load_from_file(ruta_txt(archivo).c_str(), mp);
        if (!modelo_) { g_silenciar_llama = false; err = "llama.cpp no pudo abrir el modelo para leer el prompt"; return false; }
        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = (uint32_t) std::max(512, n_ctx);
        cp.n_batch = cp.n_ubatch = 512;
        cp.n_seq_max = 1;
        cp.type_k = cp.type_v = GGML_TYPE_F16;               // sin cuantizar: sin rotación de Hadamard y casi exacto
        cp.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;  // V sin trasponer
        cp.op_offload = false;
        cp.no_perf = true;
        cp.n_outputs_max = cp.n_outputs_max_per_seq = 1;     // solo lee: no hacen falta logits
        cp.n_threads = cp.n_threads_batch = hilos > 0 ? hilos : (int) std::max(1u, std::thread::hardware_concurrency());
        ctx_ = llama_init_from_model(modelo_, cp);
        g_silenciar_llama = false;
        if (!ctx_) { err = "llama.cpp no pudo crear su contexto para leer el prompt"; cerrar(); return false; }
        lote_ = std::make_unique<common_batch>(ctx_);
        llama_memory_clear(llama_get_memory(ctx_), true);
        return true;
    }

    void cerrar() {
        lote_.reset();
        if (ctx_) llama_free(ctx_);
        if (modelo_) llama_model_free(modelo_);
        ctx_ = nullptr;
        modelo_ = nullptr;
        en_cache_.clear();
    }
    bool abierto() const override { return ctx_ != nullptr; }

    // Lee prompt[0, hasta) (lo que ya tenía no se relee) y deja en `st` la caché de las posiciones [desde, hasta).
    bool leer(const std::vector<int32_t> & prompt, int desde, int hasta, nucleo::Estado & st) override {
        if (!ctx_ || desde < 0 || hasta <= desde || hasta > (int) prompt.size() || hasta >= st.n_ctx) return fallo("rango");
        const auto t0 = std::chrono::steady_clock::now();
        llama_memory_t mem = llama_get_memory(ctx_);
        size_t comun = 0;
        while (comun < en_cache_.size() && comun < (size_t) hasta && en_cache_[comun] == prompt[comun]) ++comun;
        if (!llama_memory_seq_rm(mem, 0, (llama_pos) comun, -1)) {
            llama_memory_clear(mem, true);
            comun = 0;
        }
        en_cache_.resize(comun);
        // Si le falta un trozo grande que el motor propio ya tiene, se lo pasa en vez de leerlo otra vez.
        if ((int) comun < desde && desde - (int) comun >= 256 && pasar_al_lector(prompt, desde, st)) comun = (size_t) desde;
        const size_t n_lote = std::max<uint32_t>(1, llama_n_batch(ctx_));
        for (size_t i = comun; i < (size_t) hasta;) {
            if (hay_que_parar()) return olvidar();
            const size_t fin = std::min((size_t) hasta, i + n_lote);
            lote_->clear();
            for (size_t k = i; k < fin; ++k) lote_->add(prompt[k], (llama_pos) k, 0, false);
            if (llama_process(ctx_, LLAMA_PROCESS_TYPE_DECODE, lote_->get()) != 0) { olvidar(); return fallo("decode"); }
            en_cache_.insert(en_cache_.end(), prompt.begin() + (long) i, prompt.begin() + (long) fin);
            i = fin;
        }
        const size_t n = llama_state_seq_get_size(ctx_, 0);
        buf_.resize(n);
        if (llama_state_seq_get_data(ctx_, buf_.data(), n, 0) != n) { olvidar(); return fallo("estado"); }
        if (!copiar_al_motor(desde, hasta, st)) { const std::string m = motivo_; olvidar(); return fallo(m.c_str()); }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        leidos_ = hasta - (int) comun;
        tok_s_ = s > 0 ? (hasta - desde) / s : 0;
        return true;
    }
    void reiniciar() override { if (ctx_) olvidar(); }

  private:
    llama_model * modelo_ = nullptr;
    llama_context * ctx_ = nullptr;
    std::unique_ptr<common_batch> lote_;
    std::vector<llama_token> en_cache_;
    std::vector<uint8_t> buf_;
    std::vector<ggml_backend_dev_t> sin_gpu_ = {nullptr};
    // Formato de su caché, sabido tras la primera lectura (para pasarle la del motor propio).
    bool formato_ = false;
    uint32_t v_trans_ = 0;
    std::vector<int32_t> tipo_k_, tipo_v_;
    static constexpr uint32_t kMagia = 0xaf143cd8;  // cabecera de llama_state_seq_get_data (io_magic de llama-context.cpp)

    bool olvidar() {
        llama_memory_clear(llama_get_memory(ctx_), true);
        en_cache_.clear();
        return false;
    }

    struct Cursor {
        const uint8_t * p;
        const uint8_t * fin;
        template <class T> bool leer(T & v) {
            if ((size_t) (fin - p) < sizeof(T)) return false;
            std::memcpy(&v, p, sizeof(T));
            p += sizeof(T);
            return true;
        }
        const uint8_t * tomar(size_t n) {
            if ((size_t) (fin - p) < n) return nullptr;
            const uint8_t * r = p;
            p += n;
            return r;
        }
    };

    static bool a_float(int32_t tipo, const uint8_t * src, float * dst, int64_t n) {
        if (tipo == GGML_TYPE_F32) { std::memcpy(dst, src, (size_t) n * 4); return true; }
        if (tipo == GGML_TYPE_F16) { ggml_fp16_to_fp32_row((const ggml_fp16_t *) src, dst, n); return true; }
        const auto * tr = ggml_get_type_traits((ggml_type) tipo);
        if (!tr || !tr->to_float) return false;
        tr->to_float(src, dst, n);
        return true;
    }

    // Copia de la caché de llama.cpp (serializada por llama_state_seq_get_data) a la del motor propio.
    bool copiar_al_motor(int desde, int hasta, nucleo::Estado & st) {
        Cursor c{buf_.data(), buf_.data() + buf_.size()};
        uint32_t magia = 0, n_stream = 0;
        int32_t secuencia = -1;
        if (!c.leer(magia) || magia != kMagia || !c.leer(secuencia)) return fallo("cabecera");
        if (!c.leer(n_stream) || n_stream != 1) return fallo("copia 1");
        uint32_t celdas = 0;
        if (!c.leer(celdas) || celdas == 0) return fallo("copia 2");
        std::vector<int32_t> pos(celdas);
        for (uint32_t i = 0; i < celdas; ++i) {
            uint32_t n_seq = 0;
            if (!c.leer(pos[i]) || !c.leer(n_seq) || !c.tomar((size_t) n_seq * 4)) return fallo("copia 3");
        }
        uint32_t v_trans = 0, n_capas = 0, rot_k = 0, rot_v = 0;
        if (!c.leer(v_trans) || !c.leer(n_capas) || !c.leer(rot_k) || !c.leer(rot_v)) return fallo("copia 4");
        if (rot_k || rot_v || n_capas != st.k.size() || st.n_ctx <= 0) return fallo("copia 5");
        std::vector<int32_t> tk(n_capas), tv(n_capas);
        for (uint32_t il = 0; il < n_capas; ++il) {
            uint64_t fila = 0;
            if (!c.leer(tk[il]) || !c.leer(fila)) return fallo("copia 6");
            const int64_t dk = (int64_t) (st.k[il].size() / (size_t) st.n_ctx);
            if (dk <= 0 || fila != ggml_row_size((ggml_type) tk[il], dk)) return fallo("copia 7");
            const uint8_t * d = c.tomar((size_t) celdas * fila);
            if (!d) return fallo("copia 8");
            for (uint32_t i = 0; i < celdas; ++i)
                if (pos[i] >= desde && pos[i] < hasta && !a_float(tk[il], d + (size_t) i * fila, st.k[il].data() + (size_t) pos[i] * dk, dk))
                    return fallo("copia 9");
        }
        for (uint32_t il = 0; il < n_capas; ++il) {
            const int64_t dv = (int64_t) (st.v[il].size() / (size_t) st.n_ctx);
            if (!v_trans) {
                uint64_t fila = 0;
                if (!c.leer(tv[il]) || !c.leer(fila) || dv <= 0 || fila != ggml_row_size((ggml_type) tv[il], dv)) return fallo("copia 10");
                const uint8_t * d = c.tomar((size_t) celdas * fila);
                if (!d) return fallo("copia 11");
                for (uint32_t i = 0; i < celdas; ++i)
                    if (pos[i] >= desde && pos[i] < hasta && !a_float(tv[il], d + (size_t) i * fila, st.v[il].data() + (size_t) pos[i] * dv, dv))
                        return fallo("copia 12");
            } else {
                uint32_t el = 0, n_embd = 0;
                if (!c.leer(tv[il]) || !c.leer(el) || !c.leer(n_embd) || (int64_t) n_embd != dv) return fallo("copia 13");
                if (tv[il] != GGML_TYPE_F16 && tv[il] != GGML_TYPE_F32) return fallo("copia 14");
                const uint8_t * d = c.tomar((size_t) n_embd * celdas * el);
                if (!d) return fallo("copia 15");
                for (uint32_t j = 0; j < n_embd; ++j)
                    for (uint32_t i = 0; i < celdas; ++i) {
                        if (pos[i] < desde || pos[i] >= hasta) continue;
                        const uint8_t * e = d + ((size_t) j * celdas + i) * el;
                        float & dst = st.v[il][(size_t) pos[i] * dv + j];
                        if (tv[il] == GGML_TYPE_F16) dst = ggml_fp16_to_fp32(*(const ggml_fp16_t *) e);
                        else std::memcpy(&dst, e, 4);
                    }
            }
        }
        if (c.p != c.fin) return fallo("copia 16");  // sobra algo: no es el formato esperado (p. ej. celdas con datos extra)
        formato_ = true;
        v_trans_ = v_trans;
        tipo_k_ = tk;
        tipo_v_ = tv;
        return true;
    }

    // Lo contrario: le pasa a llama.cpp la caché del motor propio de [0, hasta) (en el mismo formato que él escribe).
    bool pasar_al_lector(const std::vector<int32_t> & prompt, int hasta, const nucleo::Estado & st) {
        if (!formato_ || v_trans_ || tipo_k_.size() != st.k.size()) return false;
        for (size_t il = 0; il < tipo_k_.size(); ++il)
            if ((tipo_k_[il] != GGML_TYPE_F16 && tipo_k_[il] != GGML_TYPE_F32) || (tipo_v_[il] != GGML_TYPE_F16 && tipo_v_[il] != GGML_TYPE_F32))
                return false;
        std::vector<uint8_t> b;
        auto poner = [&b](const void * p, size_t n) { b.insert(b.end(), (const uint8_t *) p, (const uint8_t *) p + n); };
        const uint32_t uno = 1, celdas = (uint32_t) hasta, cero = 0, n_capas = (uint32_t) st.k.size();
        const int32_t seq = 0;
        poner(&kMagia, 4);
        poner(&seq, 4);
        poner(&uno, 4);
        poner(&celdas, 4);
        for (int32_t p = 0; p < hasta; ++p) { poner(&p, 4); poner(&uno, 4); poner(&seq, 4); }
        poner(&cero, 4);  // v_trans
        poner(&n_capas, 4);
        poner(&cero, 4);  // sin rotación
        poner(&cero, 4);
        for (int lado = 0; lado < 2; ++lado)
            for (uint32_t il = 0; il < n_capas; ++il) {
                const std::vector<float> & src = lado == 0 ? st.k[il] : st.v[il];
                const int32_t tipo = lado == 0 ? tipo_k_[il] : tipo_v_[il];
                const int64_t d = (int64_t) (src.size() / (size_t) st.n_ctx);
                const uint64_t fila = ggml_row_size((ggml_type) tipo, d);
                poner(&tipo, 4);
                poner(&fila, 8);
                const size_t ini = b.size();
                b.resize(ini + (size_t) celdas * fila);
                for (int32_t p = 0; p < hasta; ++p) {
                    uint8_t * dst = b.data() + ini + (size_t) p * fila;
                    if (tipo == GGML_TYPE_F16) ggml_fp32_to_fp16_row(src.data() + (size_t) p * d, (ggml_fp16_t *) dst, d);
                    else std::memcpy(dst, src.data() + (size_t) p * d, (size_t) d * 4);
                }
            }
        if (llama_state_seq_set_data(ctx_, b.data(), b.size(), 0) != b.size()) {
            olvidar();
            return false;
        }
        en_cache_.assign(prompt.begin(), prompt.begin() + hasta);
        return true;
    }
};

}  // namespace cece
