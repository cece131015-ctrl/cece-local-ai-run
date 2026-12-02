// motor.hpp - carga el modelo con el plan y conversa: plantilla de chat del propio modelo (Jinja de llama.cpp),
// reutiliza el KV entre turnos, separa el razonamiento (<think>…) de la respuesta y se puede parar con Ctrl+C.
#pragma once

#include "chats.hpp"
#include "gguf_info.hpp"
#include "plan.hpp"
#include "util.hpp"

#include "chat.h"
#include "llama.h"

namespace cece {

struct Muestreo {
    float temp = 0.7f, top_p = 0.95f, min_p = 0.05f, repeticion = 1.0f;
    int top_k = 40;
};

struct Respuesta {
    std::string texto, razonamiento, error;
    int tokens = 0, olvidados = 0;
    double tok_s = 0, lectura_tok_s = 0;
    bool parada = false;
};

// Separa en streaming el razonamiento de la respuesta aunque las etiquetas lleguen partidas en varios tokens.
class Separador {
  public:
    Separador(std::string ini, std::vector<std::string> fines, bool pensando)
        : ini_(std::move(ini)), fines_(std::move(fines)), pensando_(pensando && !ini_.empty()) {}

    template <typename F> void meter(const std::string & trozo, F && emitir) {
        pend_ += trozo;
        for (;;) {
            if (ini_.empty()) { emitir(pend_, false); pend_.clear(); return; }
            if (pensando_) {
                size_t mejor = std::string::npos, largo = 0;
                for (const auto & f : fines_) {
                    const size_t p = pend_.find(f);
                    if (p != std::string::npos && p < mejor) { mejor = p; largo = f.size(); }
                }
                if (mejor != std::string::npos) {
                    emitir(pend_.substr(0, mejor), true);
                    pend_ = pend_.substr(mejor + largo);
                    pensando_ = false;
                    quitar_saltos_ = true;
                    continue;
                }
            } else {
                const size_t p = pend_.find(ini_);
                if (p != std::string::npos) {
                    emitir(pend_.substr(0, p), false);
                    pend_ = pend_.substr(p + ini_.size());
                    pensando_ = true;
                    continue;
                }
            }
            // Sin etiqueta completa: se guarda solo lo que podría ser el principio de una.
            size_t guardar = 0;
            auto probar = [&](const std::string & tag) {
                for (size_t k = std::min(tag.size() - 1, pend_.size()); k > guardar; --k)
                    if (pend_.compare(pend_.size() - k, k, tag, 0, k) == 0) { guardar = k; break; }
            };
            if (pensando_) for (const auto & f : fines_) { if (!f.empty()) probar(f); }
            else probar(ini_);
            std::string sale = pend_.substr(0, pend_.size() - guardar);
            pend_ = pend_.substr(pend_.size() - guardar);
            if (!pensando_ && quitar_saltos_) {
                size_t i = 0;
                while (i < sale.size() && (sale[i] == '\n' || sale[i] == '\r' || sale[i] == ' ')) ++i;
                sale = sale.substr(i);
                if (!sale.empty()) quitar_saltos_ = false;
            }
            if (!sale.empty()) emitir(sale, pensando_);
            return;
        }
    }
    template <typename F> void terminar(F && emitir) {
        if (!pend_.empty()) emitir(pend_, pensando_);
        pend_.clear();
    }

  private:
    std::string ini_;
    std::vector<std::string> fines_;
    bool pensando_ = false, quitar_saltos_ = false;
    std::string pend_;
};

class Motor {
  public:
    Muestreo muestreo;

    ~Motor() {
        if (batch_) llama_batch_ext_free(batch_);
        if (smpl_) llama_sampler_free(smpl_);
        tmpls_.reset();
        if (ctx_) llama_free(ctx_);
        if (model_) llama_model_free(model_);
    }

    uint32_t contexto() const { return ctx_ ? llama_n_ctx(ctx_) : 0; }

    bool cargar(const InfoModelo & m, Plan & p, std::string & err) {
        fijar(p);
        static int ultimo = -1;
        ultimo = -1;
        p.mp.progress_callback = [](float f, void *) {
            const int pct = (int) (f * 100);
            if (pct != ultimo && g_color) {  // solo en una terminal de verdad, y solo cuando cambia
                ultimo = pct;
                std::fprintf(stderr, "\r  %sCargando%s %s %3d%%", TENUE, RESET, barra(f).c_str(), pct);
            }
            return !g_parar.load();
        };
        model_ = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p.mp);
        if (g_color) std::fprintf(stderr, "\r%60s\r", "");
        if (!model_) { err = "llama.cpp no pudo cargar el modelo (¿memoria insuficiente o archivo incompleto?)"; return false; }
        ctx_ = llama_init_from_model(model_, p.cp);
        if (!ctx_ && p.cp.type_k != GGML_TYPE_F16) {  // algunos backends no admiten KV cuantizado
            p.cp.type_k = p.cp.type_v = GGML_TYPE_F16;
            ctx_ = llama_init_from_model(model_, p.cp);
        }
        if (!ctx_ && p.cp.moe_cache_size > 0) {
            p.cp.moe_cache_size = 0;
            p.gpu_cache = 0;
            ctx_ = llama_init_from_model(model_, p.cp);
        }
        if (!ctx_) { err = "no se pudo crear el contexto (prueba con --contexto 4096)"; return false; }
        vocab_ = llama_model_get_vocab(model_);
        try {
            tmpls_ = common_chat_templates_init(model_, "");
        } catch (const std::exception & e) {
            err = std::string("la plantilla de chat del modelo no es válida: ") + e.what();
            return false;
        }
        batch_ = llama_batch_ext_init(ctx_);
        leer_muestreo_recomendado();
        return true;
    }

    // Responde al historial (el último mensaje es del usuario).  `mostrar` imprime en directo.
    Respuesta responder(std::vector<Mensaje> historial, const std::string & sistema, bool pensar, int max_tokens) {
        Respuesta r;
        common_chat_params params;
        std::vector<llama_token> prompt;
        const uint32_t n_ctx = contexto();
        const uint32_t reserva = (uint32_t) std::min<int>(max_tokens > 0 ? max_tokens : 2048, (int) n_ctx / 4);
        for (;;) {
            if (!renderizar(historial, sistema, pensar, params, r.error)) return r;
            prompt = tokenizar(params.prompt);
            if (prompt.size() + reserva <= n_ctx) break;
            // El contexto no da para todo: se olvidan los mensajes más antiguos (nunca el último).
            if (historial.size() <= 1) {
                r.error = fmt("el mensaje no cabe en el contexto (%zu tokens de %u); usa --contexto mayor", prompt.size(), n_ctx);
                return r;
            }
            historial.erase(historial.begin());
            ++r.olvidados;
            // Muchas plantillas exigen que la conversación empiece por el usuario.
            while (historial.size() > 1 && historial.front().rol != "user") {
                historial.erase(historial.begin());
                ++r.olvidados;
            }
        }

        // Reutiliza lo que ya está en el KV (el prefijo común con el turno anterior).
        llama_memory_t mem = llama_get_memory(ctx_);
        size_t comun = 0;
        while (comun < en_cache_.size() && comun < prompt.size() && en_cache_[comun] == prompt[comun]) ++comun;
        if (comun == prompt.size() && comun > 0) --comun;  // hace falta al menos un token para tener logits
        if (comun < en_cache_.size()) {
            if (!llama_memory_seq_rm(mem, 0, (llama_pos) comun, -1)) {  // modelos recurrentes: no se puede recortar
                llama_memory_clear(mem, true);
                comun = 0;
            }
            en_cache_.resize(comun);
        }

        g_parar = false;
        g_generando = true;
        const auto t0 = std::chrono::steady_clock::now();
        if (!decodificar(prompt, comun, r.error)) {
            g_generando = false;
            llama_memory_clear(mem, true);
            en_cache_.clear();
            return r;
        }
        const double t_lectura = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        r.lectura_tok_s = t_lectura > 0 ? (double) (prompt.size() - comun) / t_lectura : 0;
        en_cache_ = prompt;

        // Estado inicial: ¿la plantilla ya abrió el bloque de razonamiento?
        const std::string texto_prompt = params.prompt.str();
        bool pensando = false;
        if (params.supports_thinking && !params.thinking_start_tag.empty()) {
            const size_t ps = texto_prompt.rfind(params.thinking_start_tag);
            size_t pe = std::string::npos;
            for (const auto & f : params.thinking_end_tags) {
                const size_t x = texto_prompt.rfind(f);
                if (x != std::string::npos && (pe == std::string::npos || x > pe)) pe = x;
            }
            pensando = ps != std::string::npos && (pe == std::string::npos || pe < ps);
        }
        std::vector<std::string> fines = params.thinking_end_tags;
        std::string ini = params.thinking_start_tag;
        if (ini.empty()) { ini = "<think>"; fines = {"</think>"}; }  // la convención más común
        Separador sep(ini, fines, pensando);
        bool en_razon_mostrado = false;
        auto emitir = [&](const std::string & s, bool razon) {
            if (s.empty()) return;
            if (razon) {
                if (!en_razon_mostrado) { std::printf("%s💭 ", TENUE); en_razon_mostrado = true; }
                std::printf("%s%s", TENUE, s.c_str());
                r.razonamiento += s;
            } else {
                if (en_razon_mostrado) { std::printf("%s\n\n", RESET); en_razon_mostrado = false; }
                std::printf("%s", s.c_str());
                r.texto += s;
            }
            std::fflush(stdout);
        };

        llama_sampler_reset(smpl_);
        std::string crudo;
        const auto t1 = std::chrono::steady_clock::now();
        const int limite = max_tokens > 0 ? max_tokens : (int) n_ctx;
        bool roto = false;
        while (r.tokens < limite) {
            if (g_parar.load()) { r.parada = true; break; }
            if (en_cache_.size() + 1 >= n_ctx) { r.parada = true; r.error = "se llenó el contexto"; break; }
            const llama_token t = llama_sampler_sample(smpl_, ctx_, -1);
            if (llama_vocab_is_eog(vocab_, t)) break;
            char buf[512];
            const int n = llama_token_to_piece(vocab_, t, buf, sizeof buf, 0, true);
            std::string trozo = n > 0 ? std::string(buf, (size_t) n) : std::string();
            crudo += trozo;
            bool fin = false;
            for (const auto & stop : params.additional_stops) {
                if (stop.empty()) continue;
                const size_t p = crudo.find(stop, crudo.size() > trozo.size() + stop.size() ? crudo.size() - trozo.size() - stop.size() : 0);
                if (p != std::string::npos) {
                    const size_t corte = crudo.size() - trozo.size();
                    trozo = p > corte ? trozo.substr(0, p - corte) : std::string();
                    fin = true;
                    break;
                }
            }
            sep.meter(trozo, emitir);
            ++r.tokens;
            if (fin) break;
            if (!decodificar({t}, 0, r.error)) {
                roto = true;
                break;
            }
            en_cache_.push_back(t);
        }
        if (roto) {  // el KV puede haber quedado a medias: el próximo turno se lee entero
            llama_memory_clear(llama_get_memory(ctx_), true);
            en_cache_.clear();
        }
        sep.terminar(emitir);
        if (en_razon_mostrado) std::printf("%s", RESET);
        g_generando = false;
        const double t_gen = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
        r.tok_s = t_gen > 0 ? r.tokens / t_gen : 0;
        r.texto = recortar(r.texto);
        r.razonamiento = recortar(r.razonamiento);
        return r;
    }

  private:
    llama_model * model_ = nullptr;
    llama_context * ctx_ = nullptr;
    const llama_vocab * vocab_ = nullptr;
    common_chat_templates_ptr tmpls_;
    llama_sampler * smpl_ = nullptr;
    llama_batch_ext * batch_ = nullptr;
    std::vector<llama_token> en_cache_;

    static std::string barra(float f) {
        std::string s;
        for (int i = 0; i < 20; ++i) s += i < (int) (f * 20) ? "█" : "░";
        return s;
    }

    float meta_f(const char * clave, float def) {
        char b[64];
        if (llama_model_meta_val_str(model_, clave, b, sizeof b) < 0) return def;
        return (float) std::atof(b);
    }

    void leer_muestreo_recomendado() {
        // El GGUF puede traer los valores que recomienda su autor (general.sampling.*).
        muestreo.temp = meta_f("general.sampling.temp", muestreo.temp);
        muestreo.top_p = meta_f("general.sampling.top_p", muestreo.top_p);
        muestreo.min_p = meta_f("general.sampling.min_p", muestreo.min_p);
        muestreo.top_k = (int) meta_f("general.sampling.top_k", (float) muestreo.top_k);
        rehacer_muestreo();
    }

  public:
    void rehacer_muestreo() {
        if (smpl_) llama_sampler_free(smpl_);
        smpl_ = llama_sampler_chain_init(llama_sampler_chain_default_params());
        if (muestreo.repeticion != 1.0f)
            llama_sampler_chain_add(smpl_, llama_sampler_init_penalties(llama_vocab_n_tokens(vocab_), 256, muestreo.repeticion, 0.0f, 0.0f));
        if (muestreo.temp <= 0.0f) {
            llama_sampler_chain_add(smpl_, llama_sampler_init_greedy());
            return;
        }
        if (muestreo.top_k > 0) llama_sampler_chain_add(smpl_, llama_sampler_init_top_k(muestreo.top_k));
        llama_sampler_chain_add(smpl_, llama_sampler_init_top_p(muestreo.top_p, 1));
        llama_sampler_chain_add(smpl_, llama_sampler_init_min_p(muestreo.min_p, 1));
        llama_sampler_chain_add(smpl_, llama_sampler_init_temp(muestreo.temp));
        llama_sampler_chain_add(smpl_, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    }

  private:
    bool renderizar(const std::vector<Mensaje> & historial, const std::string & sistema, bool pensar,
                    common_chat_params & out, std::string & err) {
        common_chat_templates_inputs in;
        if (!sistema.empty()) {
            common_chat_msg s;
            s.role = "system";
            s.content = sistema;
            in.messages.push_back(s);
        }
        for (const auto & m : historial) {
            common_chat_msg x;
            x.role = m.rol;
            x.content = m.texto;
            if (m.rol == "assistant") x.reasoning_content = m.razonamiento;
            in.messages.push_back(x);
        }
        in.add_generation_prompt = true;
        in.enable_thinking = pensar;
        in.reasoning_format = COMMON_REASONING_FORMAT_AUTO;
        try {
            in.use_jinja = true;
            out = common_chat_templates_apply(tmpls_.get(), in);
            return true;
        } catch (const std::exception & e1) {
            try {  // plantilla Jinja rara: se prueba la detección clásica de llama.cpp
                in.use_jinja = false;
                out = common_chat_templates_apply(tmpls_.get(), in);
                return true;
            } catch (const std::exception & e2) {
                err = std::string("no se pudo aplicar la plantilla de chat: ") + e1.what();
                return false;
            }
        }
    }

    std::vector<llama_token> tokenizar(const common_chat_prompt & prompt) {
        std::vector<llama_token> r;
        const std::string todo = prompt.str();
        if (llama_vocab_get_add_bos(vocab_)) {
            const llama_token bos = llama_vocab_bos(vocab_);
            char b[128];
            const int n = llama_token_to_piece(vocab_, bos, b, sizeof b, 0, true);
            if (bos != LLAMA_TOKEN_NULL && !(n > 0 && empieza(todo, std::string(b, (size_t) n)))) r.push_back(bos);
        }
        for (const auto & parte : prompt.parts) {
            if (parte.text.empty()) continue;
            // Lo que escribe el usuario nunca se interpreta como tokens especiales.
            const bool especiales = !parte.is_input;
            int n = -llama_tokenize(vocab_, parte.text.c_str(), (int32_t) parte.text.size(), nullptr, 0, false, especiales);
            std::vector<llama_token> t((size_t) std::max(0, n));
            if (n > 0) llama_tokenize(vocab_, parte.text.c_str(), (int32_t) parte.text.size(), t.data(), n, false, especiales);
            r.insert(r.end(), t.begin(), t.end());
        }
        return r;
    }

    bool decodificar(const std::vector<llama_token> & toks, size_t desde, std::string & err) {
        const size_t n_batch = std::max<uint32_t>(1, llama_n_batch(ctx_));
        for (size_t i = desde; i < toks.size(); i += n_batch) {
            if (g_parar.load() && toks.size() > 1) { err = "lectura interrumpida"; return false; }
            const size_t fin = std::min(toks.size(), i + n_batch);
            llama_batch_ext_clear(batch_);
            for (size_t k = i; k < fin; ++k) {
                const int32_t idx = llama_batch_ext_add_token(batch_, 0, toks[k]);
                if (idx < 0) { err = "lote lleno"; return false; }
                const llama_pos pos = (llama_pos) (en_cache_.size() + (k - desde));
                llama_batch_ext_set_pos(batch_, idx, &pos);
                if (k + 1 == toks.size()) llama_batch_ext_set_output_logits(batch_, idx, true);
            }
            const int rc = llama_process(ctx_, LLAMA_PROCESS_TYPE_DECODE, batch_);
            if (rc != 0) {
                err = rc == 1 ? "no queda sitio en el contexto" : fmt("error al decodificar (%d)", rc);
                return false;
            }
        }
        return true;
    }
};

}  // namespace cece
