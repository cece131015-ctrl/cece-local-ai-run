// nucleo/src/modelos/modelo.cpp - cálculo de cada arquitectura.
//
// Las fórmulas siguen a llama.cpp (src/models/*.cpp, src/llama-graph.cpp; MIT, The ggml authors) para dar los
// mismos números: mismo orden de normas, misma escala de atención, mismo enrutado de expertos.
#include "modelo.hpp"

#include "../kernels/vulkan/cocinero.hpp"
#include "../cocina/adivino/router_lookahead_v2.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <numeric>
#include <stdexcept>
#include <condition_variable>
#include <thread>

namespace cece::nucleo {

namespace {

using Reloj = std::chrono::steady_clock;
double ms_desde(Reloj::time_point t) { return std::chrono::duration<double, std::milli>(Reloj::now() - t).count(); }

// Fuente por defecto: los expertos se leen tal cual del archivo mapeado.
class FuenteDirecta : public FuenteExpertos {
  public:
    explicit FuenteDirecta(const std::vector<Capa> & capas) : capas_(capas) {}
    VistaExperto pedir(int il, int e) override {
        const Capa & c = capas_[il];
        VistaExperto v;
        auto recorta = [e](const Peso & p) {
            Peso r = p;
            if (!p.vacio()) {
                r.datos = p.datos + (size_t) e * p.nb2;
                r.ne[2] = 1;
            }
            return r;
        };
        v.gate = recorta(c.gate_exps);
        v.up = recorta(c.up_exps);
        v.down = recorta(c.down_exps);
        v.gate_up = recorta(c.gate_up_exps);
        return v;
    }

  private:
    const std::vector<Capa> & capas_;
};

}  // namespace

// 👨‍🍳 Hilo fijo para la gráfica: hace un encargo cada vez; esperar() lo espera (y pasa su error, si lo hubo).
class Modelo::Trabajador {
  public:
    Trabajador() : h_([this] { bucle(); }) {}
    ~Trabajador() {
        {
            std::lock_guard<std::mutex> l(mu_);
            fin_ = true;
        }
        cv_.notify_all();
        h_.join();
    }
    void encargar(std::function<void()> f) {
        {
            std::lock_guard<std::mutex> l(mu_);
            tarea_ = std::move(f);
            hay_ = true;
        }
        cv_.notify_all();
    }
    void esperar() {
        std::unique_lock<std::mutex> l(mu_);
        cv_.wait(l, [&] { return !hay_; });
        if (error_) {
            std::exception_ptr e = error_;
            error_ = nullptr;
            std::rethrow_exception(e);
        }
    }

  private:
    void bucle() {
        std::unique_lock<std::mutex> l(mu_);
        for (;;) {
            cv_.wait(l, [&] { return hay_ || fin_; });
            if (!hay_) return;
            std::function<void()> f = std::move(tarea_);
            l.unlock();
            try {
                f();
            } catch (...) {
                l.lock();
                error_ = std::current_exception();
                l.unlock();
            }
            l.lock();
            hay_ = false;
            cv_.notify_all();
        }
    }
    std::mutex mu_;
    std::condition_variable cv_;
    std::function<void()> tarea_;
    bool hay_ = false, fin_ = false;
    std::exception_ptr error_;
    std::thread h_;  // el último: arranca cuando lo demás ya existe
};

struct Modelo::HiloAdivino {
    cece::adivino::LatestLookaheadMailbox<TrabajoAdivino> buzon;
    std::mutex mu;
    std::condition_variable cv;
    bool salir = false;
    Hilos uno{1};  // el adivino no usa los hilos del cálculo
    std::thread t;
};

const char * nombre_arq(Arq a) {
    switch (a) {
        case Arq::Qwen2: return "qwen2";
        case Arq::Qwen3: return "qwen3";
        case Arq::Qwen3Moe: return "qwen3moe";
        case Arq::Qwen35: return "qwen35";
        case Arq::Qwen35Moe: return "qwen35moe";
        case Arq::DeepSeek2: return "deepseek2";
        case Arq::Llama: return "llama";
        case Arq::Mistral3: return "mistral3";
        case Arq::Qwen3Next: return "qwen3next";
    }
    return "?";
}

bool arq_soportada(const std::string & arch, Arq * a) {
    static const std::pair<const char *, Arq> t[] = {
        {"qwen2", Arq::Qwen2}, {"qwen3", Arq::Qwen3}, {"qwen3moe", Arq::Qwen3Moe},
        {"qwen35", Arq::Qwen35}, {"qwen35moe", Arq::Qwen35Moe}, {"deepseek2", Arq::DeepSeek2},
        {"llama", Arq::Llama}, {"mistral3", Arq::Mistral3}, {"qwen3next", Arq::Qwen3Next},
    };
    for (auto & [n, x] : t) {
        if (arch == n) {
            if (a) *a = x;
            return true;
        }
    }
    return false;
}

Modelo::Modelo(const fs::path & ruta, int hilos) : g_(std::make_unique<Gguf>(ruta)), hilos_(hilos) {
    leer_hparams();
    leer_pesos();
    directa_ = std::make_unique<FuenteDirecta>(capas_);
    fuente_ = directa_.get();
}

Modelo::~Modelo() {
    if (hilo_adivino_) {
        {
            std::lock_guard<std::mutex> l(hilo_adivino_->mu);
            hilo_adivino_->salir = true;
        }
        hilo_adivino_->cv.notify_all();
        hilo_adivino_->t.join();
    }
}

void Modelo::leer_hparams() {
    const std::string a = g_->arquitectura();
    if (!arq_soportada(a, &hp_.arq)) throw std::runtime_error("the own engine can't run '" + a + "'");
    auto k = [&](const char * s) { return a + "." + s; };
    Hparams & h = hp_;
    h.n_embd = (int) g_->entero(k("embedding_length"));
    h.n_capas = (int) g_->entero(k("block_count"));
    h.n_ctx_entreno = (int) g_->entero(k("context_length"), 4096);
    h.n_vocab = (int) g_->entero(k("vocab_size"), 0);
    if (h.n_vocab == 0) {
        if (const Valor * v = g_->clave("tokenizer.ggml.tokens")) h.n_vocab = (int) v->lista.size();
    }
    const size_t L = (size_t) h.n_capas;
    for (auto x : g_->enteros(k("attention.head_count"), L)) h.n_cabezas.push_back((int) x);
    h.n_cabezas_kv = h.n_cabezas;
    if (g_->clave(k("attention.head_count_kv"))) {
        h.n_cabezas_kv.clear();
        for (auto x : g_->enteros(k("attention.head_count_kv"), L)) h.n_cabezas_kv.push_back((int) x);
    }
    for (auto x : g_->enteros(k("feed_forward_length"), L)) h.n_ff.push_back((int) x);
    const int nh = h.n_cabezas.empty() ? 1 : std::max(1, h.n_cabezas[0]);
    h.hd_k = (int) g_->entero(k("attention.key_length"), h.n_embd / nh);
    h.hd_v = (int) g_->entero(k("attention.value_length"), h.n_embd / nh);
    h.n_rot = (int) g_->entero(k("rope.dimension_count"), h.hd_k);
    h.eps = (float) g_->real(k("attention.layer_norm_rms_epsilon"), 1e-6);

    // RoPE (llama-model.cpp + llama-context.cpp)
    h.rope_base = (float) g_->real(k("rope.freq_base"), 10000.0);
    const std::string tipo_escala = g_->texto(k("rope.scaling.type"), "linear");
    float factor = (float) g_->real(k("rope.scaling.factor"), 0.0);
    if (factor == 0.0f) factor = (float) g_->real(k("rope.scale_linear"), 0.0);
    h.rope_escala = factor == 0.0f ? 1.0f : 1.0f / factor;
    if (tipo_escala == "none") h.rope_escala = 1.0f;
    h.ctx_original = (int) g_->entero(k("rope.scaling.original_context_length"), 0);
    if (h.ctx_original == 0) h.ctx_original = h.n_ctx_entreno;
    float ext = (float) g_->real(k("rope.scaling.yarn_ext_factor"), -1.0);
    if (ext < 0.0f) ext = tipo_escala == "yarn" ? 1.0f : 0.0f;
    h.yarn_ext = ext;
    h.yarn_rapido = (float) g_->real(k("rope.scaling.yarn_beta_fast"), 32.0);
    h.yarn_lento = (float) g_->real(k("rope.scaling.yarn_beta_slow"), 1.0);
    const float yarn_attn_hp = (float) g_->real(k("rope.scaling.yarn_attn_factor"), 1.0);
    const float rope_attn = (float) g_->real(k("rope.scaling.attn_factor"), 1.0);
    if (h.arq == Arq::DeepSeek2 && g_->clave(k("rope.scaling.yarn_log_multiplier")))
        h.yarn_log_mul = (float) g_->real(k("rope.scaling.yarn_log_multiplier"), 0.0) / 0.1f;
    if (h.arq == Arq::Mistral3) {
        h.yarn_log_mul = (float) g_->real(k("rope.scaling.yarn_log_multiplier"), 0.0);
        h.temp_atencion = (float) g_->real(k("attention.temperature_scale"), 0.0);
        h.temp_suelo = h.ctx_original;
    }
    {
        // llama_model::get_yarn_attn_factor (+ la excepción de deepseek2) y el ajuste de llama-context.
        auto mscale = [](float s, float m) { return s <= 1.0f ? 1.0f : 0.1f * m * std::log(s) + 1.0f; };
        float f = yarn_attn_hp;
        if (h.yarn_ext != 0.0f) {
            const float fac = 1.0f / h.rope_escala;
            if (h.arq == Arq::DeepSeek2 && h.yarn_log_mul != 0.0f && h.yarn_log_mul != 1.0f) f = 1.0f;
            else if (h.yarn_log_mul != 0.0f) f = mscale(fac, 1.0f) / mscale(fac, h.yarn_log_mul);
            else f = mscale(fac, 1.0f);
            f *= 1.0f / (1.0f + 0.1f * std::log(fac));
        }
        h.yarn_atencion = f * rope_attn;
    }
    if (h.arq == Arq::Qwen35 || h.arq == Arq::Qwen35Moe) {
        auto s = g_->enteros(k("rope.dimension_sections"), 4);
        for (int i = 0; i < 4; ++i) h.secciones[i] = (int) s[i];
    }
    if (h.arq == Arq::Qwen35 || h.arq == Arq::Qwen35Moe || h.arq == Arq::Qwen3Next || h.arq == Arq::Llama || h.arq == Arq::Mistral3)
        h.escala_atencion = (float) g_->real(k("attention.scale"), 0.0);
    h.gdn_intercalado = h.arq == Arq::Qwen3Next;

    // MoE
    h.n_expertos = (int) g_->entero(k("expert_count"), 0);
    for (auto x : g_->enteros(k("expert_used_count"), L)) h.n_exp_usados.push_back((int) x);
    if (h.n_exp_usados.empty()) h.n_exp_usados.assign(L, 0);
    h.n_grupos = (int) g_->entero(k("expert_group_count"), 0);
    h.n_grupos_usados = (int) g_->entero(k("expert_group_used_count"), 0);
    h.n_ff_exp = (int) g_->entero(k("expert_feed_forward_length"), 0);
    h.n_ff_compartido = (int) g_->entero(k("expert_shared_feed_forward_length"), 0);
    h.n_compartidos = (int) g_->entero(k("expert_shared_count"), 0);
    if (h.arq == Arq::DeepSeek2) {
        h.capas_densas_inicio = (int) g_->entero(k("leading_dense_block_count"), 0);
        h.escala_pesos = (float) g_->real(k("expert_weights_scale"), 0.0);
        h.normalizar_pesos = g_->entero(k("expert_weights_norm"), 0) != 0;
        int gf = (int) g_->entero(k("expert_gating_func"), 0);
        if (gf == 0) gf = ((h.n_capas == 47 || h.n_capas == 48) && h.n_vocab == 154880) ? 2 : 1;
        h.puerta = (Puerta) gf;
        h.q_lora = (int) g_->entero(k("attention.q_lora_rank"), 0);
        h.kv_lora = (int) g_->entero(k("attention.kv_lora_rank"), 0);
        h.hd_k_mla = (int) g_->entero(k("attention.key_length_mla"), 0);
        h.hd_v_mla = (int) g_->entero(k("attention.value_length_mla"), 0);
    } else {
        h.puerta = Puerta::Softmax;
        h.normalizar_pesos = true;  // qwen3moe / qwen35moe: siempre normalizan
        h.escala_pesos = (float) g_->real(k("expert_weights_scale"), 0.0);
    }

    // Gated DeltaNet
    h.recurrente.assign(L, false);
    if (h.arq == Arq::Qwen35 || h.arq == Arq::Qwen35Moe || h.arq == Arq::Qwen3Next) {
        h.ssm_conv = (int) g_->entero(k("ssm.conv_kernel"));
        h.ssm_interno = (int) g_->entero(k("ssm.inner_size"));
        h.ssm_estado = (int) g_->entero(k("ssm.state_size"));
        h.ssm_dt_rango = (int) g_->entero(k("ssm.time_step_rank"));
        h.ssm_grupos = (int) g_->entero(k("ssm.group_count"));
        if (g_->clave(k("attention.recurrent_layers"))) {
            auto r = g_->enteros(k("attention.recurrent_layers"), L);
            for (size_t i = 0; i < L; ++i) h.recurrente[i] = r[i] != 0;
        } else {
            const int cada = (int) g_->entero(k("full_attention_interval"), 4);
            for (size_t i = 0; i < L; ++i) h.recurrente[i] = (i + 1) % cada != 0;
        }
    }
}

Peso Modelo::peso(const std::string & nombre, bool obligatorio) {
    Peso p;
    const InfoTensor * t = g_->tensor(nombre);
    if (!t) {
        if (obligatorio) throw std::runtime_error("missing tensor " + nombre);
        return p;
    }
    p.tipo = t->tipo;
    for (int d = 0; d < 4; ++d) p.ne[d] = t->ne[d];
    p.nb1 = t->bytes_fila();
    p.nb2 = p.nb1 * (size_t) t->ne[1];
    p.datos = g_->datos(*t);
    return p;
}

std::vector<float> Modelo::vector(const std::string & nombre, bool obligatorio) {
    Peso p = peso(nombre, obligatorio);
    if (p.vacio()) return {};
    std::vector<float> v((size_t) (p.ne[0] * p.ne[1] * p.ne[2]));
    descuantizar(p.tipo, p.datos, v.data(), (int64_t) v.size());
    return v;
}

void Modelo::leer_pesos() {
    const Hparams & h = hp_;
    tok_embd_ = peso("token_embd.weight");
    norm_salida_ = vector("output_norm.weight");
    salida_ = peso("output.weight", false);
    if (salida_.vacio()) salida_ = tok_embd_;
    sesgo_salida_ = vector("output.bias", false);
    if (h.n_vocab == 0) hp_.n_vocab = (int) salida_.ne[1];
    hp_.rope_factores = vector("rope_freqs.weight", false);
    if (g_->tensor("blk.0.ffn_norm_ada_down.weight"))
        throw std::runtime_error("the own engine can't run this model (real-time Voxtral) yet");
    capas_.resize((size_t) h.n_capas);
    for (int il = 0; il < h.n_capas; ++il) {
        Capa & c = capas_[il];
        auto n = [il](const char * s) { return "blk." + std::to_string(il) + "." + s; };
        c.attn_norm = vector(n("attn_norm.weight"));
        c.ffn_norm = vector(n("ffn_norm.weight"), false);
        if (c.ffn_norm.empty()) c.ffn_norm = vector(n("post_attention_norm.weight"));
        c.recurrente = h.recurrente[il];
        if (c.recurrente) {
            c.wqkv = peso(n("attn_qkv.weight"), false);
            c.ssm_z = peso(n("attn_gate.weight"), false);
            if (c.wqkv.vacio() || c.ssm_z.vacio()) c.ssm_in = peso(n("ssm_in.weight"));  // Qwen3-Next antiguo: qkvz juntos
            c.ssm_beta = peso(n("ssm_beta.weight"), false);
            c.ssm_alpha = peso(n("ssm_alpha.weight"), false);
            if (c.ssm_beta.vacio() || c.ssm_alpha.vacio()) c.ssm_ba = peso(n("ssm_ba.weight"));  // Qwen3-Next: beta y alfa juntas
            c.ssm_out = peso(n("ssm_out.weight"));
            c.ssm_dt_b = vector(n("ssm_dt.bias"));
            c.ssm_a = vector(n("ssm_a"));
            c.ssm_norm = vector(n("ssm_norm.weight"));
            c.conv1d = vector(n("ssm_conv1d.weight"));
        } else if (h.arq == Arq::DeepSeek2) {
            c.mla = true;
            c.wq = peso(n("attn_q.weight"), false);
            if (c.wq.vacio()) {
                c.wq_a = peso(n("attn_q_a.weight"));
                c.wq_b = peso(n("attn_q_b.weight"));
                c.q_a_norm = vector(n("attn_q_a_norm.weight"));
            }
            c.wkv_a = peso(n("attn_kv_a_mqa.weight"));
            c.kv_a_norm = vector(n("attn_kv_a_norm.weight"));
            c.wk_b = peso(n("attn_k_b.weight"), false);
            c.wv_b = peso(n("attn_v_b.weight"), false);
            if (c.wk_b.vacio()) c.wkv_b = peso(n("attn_kv_b.weight"));
            c.wo = peso(n("attn_output.weight"));
        } else {
            c.wqkv = peso(n("attn_qkv.weight"), false);
            if (c.wqkv.vacio()) {
                c.wq = peso(n("attn_q.weight"));
                c.wk = peso(n("attn_k.weight"));
                c.wv = peso(n("attn_v.weight"));
            }
            c.bq = vector(n("attn_q.bias"), false);
            c.bk = vector(n("attn_k.bias"), false);
            c.bv = vector(n("attn_v.bias"), false);
            c.bqkv = vector(n("attn_qkv.bias"), false);
            c.wo = peso(n("attn_output.weight"));
            c.bo = vector(n("attn_output.bias"), false);
            c.q_norm = vector(n("attn_q_norm.weight"), false);
            c.k_norm = vector(n("attn_k_norm.weight"), false);
        }
        // FFN
        const bool es_moe = h.n_expertos > 0 && !(h.arq == Arq::DeepSeek2 && il < h.capas_densas_inicio) &&
                            g_->tensor(n("ffn_gate_inp.weight")) != nullptr;
        c.moe = es_moe;
        if (es_moe) {
            c.n_usados = h.n_exp_usados[il];
            c.router = peso(n("ffn_gate_inp.weight"));
            c.router_b = vector(n("ffn_gate_inp.bias"), false);
            c.sesgo_seleccion = vector(n("exp_probs_b.bias"), false);
            c.gate_up_exps = peso(n("ffn_gate_up_exps.weight"), false);
            if (c.gate_up_exps.vacio()) {
                c.gate_exps = peso(n("ffn_gate_exps.weight"));
                c.up_exps = peso(n("ffn_up_exps.weight"));
            }
            c.down_exps = peso(n("ffn_down_exps.weight"));
            c.gate_sh = peso(n("ffn_gate_shexp.weight"), false);
            c.up_sh = peso(n("ffn_up_shexp.weight"), false);
            c.down_sh = peso(n("ffn_down_shexp.weight"), false);
            c.puerta_sh = peso(n("ffn_gate_inp_shexp.weight"), false);
        } else {
            c.ffn_gate = peso(n("ffn_gate.weight"));
            c.ffn_up = peso(n("ffn_up.weight"));
            c.ffn_down = peso(n("ffn_down.weight"));
            c.ffn_gate_b = vector(n("ffn_gate.bias"), false);
            c.ffn_up_b = vector(n("ffn_up.bias"), false);
            c.ffn_down_b = vector(n("ffn_down.bias"), false);
        }
    }
}

uint64_t Modelo::usar_gpu(Cocinero * c, uint64_t reserva) {
    return usar_gpus(c ? std::vector<Cocinero *>{c} : std::vector<Cocinero *>{}, reserva);
}

uint64_t Modelo::usar_gpus(const std::vector<Cocinero *> & cs, uint64_t reserva) {
    auto lista = [](Capa & cp) {
        return std::vector<Peso *>{&cp.wq, &cp.wk, &cp.wv, &cp.wqkv, &cp.wo, &cp.wq_a, &cp.wq_b, &cp.wkv_a, &cp.wkv_b,
                                   &cp.ssm_z, &cp.ssm_out, &cp.ssm_in, &cp.ffn_gate,
                                   &cp.ffn_up, &cp.ffn_down, &cp.gate_sh, &cp.up_sh, &cp.down_sh};
    };
    // Los pesos que estaban en una gráfica que deja de usarse vuelven a la CPU y su memoria se libera (antes de que
    // se cierre esa gráfica).
    auto soltar = [&](Peso & w) {
        if (w.gpu && std::find(cs.begin(), cs.end(), Cocinero::dueno(w.gpu)) == cs.end()) Cocinero::soltar_peso(w);
    };
    for (Capa & cp : capas_) for (Peso * w : lista(cp)) soltar(*w);
    soltar(salida_);
    gpu_ = cs.empty() ? nullptr : cs.front();
    usar_cocineros(cs);
    if (cs.empty()) return 0;
    uint64_t subidos = 0;
    // (ssm_beta, ssm_alpha y ssm_ba, de pocas filas, se quedan en la CPU: un envío a la gráfica cuesta más que calcularlas.)
    auto bytes = [](const Peso & w) { return w.vacio() ? 0 : (uint64_t) w.nb2 * (uint64_t) w.ne[2]; };
    // Cada gráfica se lleva una parte de las capas según lo que le cabe (la primera, menos lo de los expertos).
    std::vector<double> cabe(cs.size());
    double total_cabe = 0;
    for (size_t i = 0; i < cs.size(); ++i) {
        cabe[i] = (double) (cs[i]->libre() > (i == 0 ? reserva : 0) ? cs[i]->libre() - (i == 0 ? reserva : 0) : 0);
        total_cabe += cabe[i];
    }
    uint64_t total = 0;
    for (Capa & cp : capas_) for (Peso * w : lista(cp)) total += bytes(*w);
    size_t g = 0;
    double acumulado = 0, limite_g = total_cabe > 0 ? cabe[0] / total_cabe * (double) total : 0;
    for (Capa & cp : capas_) {
        uint64_t b_capa = 0;
        for (Peso * w : lista(cp)) b_capa += bytes(*w);
        while (g + 1 < cs.size() && acumulado + (double) b_capa / 2 > limite_g) {
            ++g;
            limite_g += total_cabe > 0 ? cabe[g] / total_cabe * (double) total : 0;
        }
        acumulado += (double) b_capa;
        for (Peso * w : lista(cp)) {
            if (w->vacio() || w->gpu) continue;
            const uint64_t b = bytes(*w);
            // Su gráfica; si no cabe, cualquier otra que tenga sitio; si no, se queda en la CPU.
            for (size_t k = 0; k < cs.size(); ++k) {
                Cocinero * c = cs[(g + k) % cs.size()];
                const uint64_t guarda = c == cs.front() ? reserva : 0;
                if (c->libre() < b + guarda) continue;
                if (c->subir_peso(*w)) {
                    subidos += b;
                    break;
                }
            }
        }
    }
    // La salida (vocabulario) al final, en la que tenga más sitio.
    Cocinero * mejor = nullptr;
    for (Cocinero * c : cs)
        if (!mejor || c->libre() > mejor->libre()) mejor = c;
    if (mejor && !salida_.vacio() && mejor->libre() >= bytes(salida_) + (mejor == cs.front() ? reserva : 0) && mejor->subir_peso(salida_))
        subidos += bytes(salida_);
    return subidos;
}

// ⚡ Borrador propio.  Con menos expertos por capa el modelo casi siempre elige el mismo token (medido en un MoE de 8 de
// 64: con 3 expertos, ~96 % igual), y cuesta menos de la mitad; la salida, solo con las filas de los candidatos.
bool Modelo::sabe_borrador() const {
    for (const Capa & c : capas_) if (c.recurrente) return false;  // su estado no se puede sobrescribir después
    return expertos_borrador() > 0;
}

// Expertos por capa del borrador: 3 de cada 8 (3 de 6, 2 de 4, 1 de 2); 0 si el modelo no tiene expertos.
int Modelo::expertos_borrador() const {
    int k = 0;
    for (const Capa & c : capas_)
        if (c.moe) k = std::max(k, c.n_usados);
    if (k <= 1) return 0;
    return std::max(1, std::min(k - 1, (3 * k + 7) / 8));
}

int32_t Modelo::borrador(Estado & st, int32_t token, const std::vector<int32_t> & candidatos, float * prob) {
    if (candidatos.empty()) throw std::runtime_error("draft without candidates");
    struct Volver {
        Modelo & m;
        ~Volver() { m.en_borrador_ = false; m.cand_borr_ = nullptr; }
    } volver{*this};
    en_borrador_ = true;
    k_borrador_ = expertos_borrador();
    cand_borr_ = &candidatos;
    std::vector<float> lg;
    evaluar(st, &token, 1, lg, false);
    size_t mejor = 0;
    for (size_t i = 1; i < lg.size(); ++i) if (lg[i] > lg[mejor]) mejor = i;
    if (prob) {
        double s = 0;
        for (float v : lg) s += std::exp((double) v - (double) lg[mejor]);
        *prob = (float) (1.0 / s);
    }
    return candidatos[mejor];
}

Estado Modelo::nuevo_estado(int n_ctx) const {
    const Hparams & h = hp_;
    Estado st;
    st.n_ctx = n_ctx;
    st.k.resize((size_t) h.n_capas);
    st.v.resize((size_t) h.n_capas);
    st.conv.resize((size_t) h.n_capas);
    st.ssm.resize((size_t) h.n_capas);
    for (int il = 0; il < h.n_capas; ++il) {
        const Capa & c = capas_[il];
        if (c.recurrente) {
            const int canales = h.ssm_interno + 2 * h.ssm_grupos * h.ssm_estado;
            const int hv = h.ssm_interno / h.ssm_dt_rango;
            st.conv[il].assign((size_t) (h.ssm_conv - 1) * canales, 0.0f);
            st.ssm[il].assign((size_t) h.ssm_dt_rango * hv * hv, 0.0f);
        } else if (c.mla && !c.wk_b.vacio()) {
            st.k[il].preparar(tipo_kv_, 1, h.kv_lora + h.n_rot);  // V = los primeros kv_lora valores de K
        } else if (c.mla) {
            st.k[il].preparar(tipo_kv_, h.n_cabezas[il], h.hd_k_mla);
            st.v[il].preparar(tipo_kv_, h.n_cabezas[il], h.hd_v_mla);
        } else {
            st.k[il].preparar(tipo_kv_, h.n_cabezas_kv[il], h.hd_k);
            st.v[il].preparar(tipo_kv_, h.n_cabezas_kv[il], h.hd_v);
        }
    }
    // (k y v empiezan vacíos: crecen con reservar() al escribir)
    return st;
}

Rope Modelo::rope_capa(int) const {
    const Hparams & h = hp_;
    Rope r;
    r.n_dims = h.n_rot;
    r.base = h.rope_base;
    r.escala_frec = h.rope_escala;
    r.ext = h.yarn_ext;
    r.atencion = h.yarn_atencion;
    r.beta_rapido = h.yarn_rapido;
    r.beta_lento = h.yarn_lento;
    r.ctx_original = h.ctx_original;
    r.factores = h.rope_factores.empty() ? nullptr : h.rope_factores.data();
    switch (h.arq) {
        case Arq::DeepSeek2:
        case Arq::Llama:
        case Arq::Mistral3: r.neox = false; break;
        case Arq::Qwen35:
        case Arq::Qwen35Moe:
            r.neox = false;
            r.imrope = true;
            for (int i = 0; i < 4; ++i) r.secciones[i] = h.secciones[i];
            break;
        default: r.neox = true; break;
    }
    return r;
}

// ---------------------------------------------------------------------------------------------------------------
void Modelo::evaluar(Estado & st, const int32_t * tokens, int n, std::vector<float> & logits, bool todos) {
    const Hparams & h = hp_;
    if (st.n_pos + n > st.n_ctx) throw std::runtime_error("it doesn't fit in the context");
    st.reservar(st.n_pos + n);
    const int64_t E = h.n_embd;
    fuente_->nuevo_paso();
    const bool adivino = adivino_ && !en_borrador_ && !en_lote_;  // un borrador no cuenta para el adivino (ni aprende ni avisa)
    if (adivino) {
        std::lock_guard<std::mutex> l(pistas_.mu);
        ++pistas_.paso;
        pistas_.pos = st.n_pos;
        pistas_.rel = 1.0f;
    }
    std::vector<float> x((size_t) (n * E)), hn((size_t) (n * E)), sal((size_t) (n * E));
    for (int t = 0; t < n; ++t) {
        if (tokens[t] < 0 || tokens[t] >= tok_embd_.ne[1]) throw std::runtime_error("token outside the vocabulary");
        fila_f32(tok_embd_, tokens[t], x.data() + t * E);
    }
    for (int il = 0; il < h.n_capas; ++il) {
        const Capa & c = capas_[il];
        auto t0 = Reloj::now();
        hilos_.para(n, [&](int64_t a, int64_t b, int) {
            for (int64_t t = a; t < b; ++t) rms_norm(x.data() + t * E, c.attn_norm.data(), hn.data() + t * E, E, h.eps);
        });
        if (c.recurrente) deltanet(il, st, hn.data(), n, sal.data());
        else if (c.mla) atencion_mla(il, st, hn.data(), n, sal.data());
        else atencion_normal(il, st, hn.data(), n, sal.data());
        for (int64_t i = 0; i < n * E; ++i) x[i] += sal[i];
        if (adivino && c.moe) {  // para afinar la adivinanza de esta capa en los tokens siguientes
            constexpr int kMaxFilas = 16;  // de un prompt largo basta con las últimas
            const int desde = std::max(0, n - kMaxFilas);
            std::lock_guard<std::mutex> l(pistas_.mu);
            if (pistas_.delta_atencion.size() < capas_.size()) {
                pistas_.delta_atencion.resize(capas_.size());
                pistas_.delta_pos.assign(capas_.size(), 0);
                pistas_.delta_n.assign(capas_.size(), 0);
            }
            // Media móvil: cada fila = (su atención + la media hasta la posición anterior) / 2.
            const int64_t p0 = st.n_pos + desde, f_ant = p0 - 1 - pistas_.delta_pos[il];
            std::vector<float> & d = pistas_.delta_atencion[il];
            std::vector<float> ant;
            if (f_ant >= 0 && f_ant < pistas_.delta_n[il] && (int64_t) d.size() >= (f_ant + 1) * E)
                ant.assign(d.begin() + f_ant * E, d.begin() + (f_ant + 1) * E);
            d.resize((size_t) (n - desde) * E);
            for (int64_t r = 0; r < n - desde; ++r) {
                const float * a = sal.data() + (size_t) (desde + r) * E;
                const float * m = r > 0 ? d.data() + (size_t) (r - 1) * E : (ant.empty() ? nullptr : ant.data());
                float * o = d.data() + (size_t) r * E;
                for (int64_t i = 0; i < E; ++i) o[i] = m ? 0.5f * (a[i] + m[i]) : a[i];
            }
            pistas_.delta_pos[il] = p0;
            pistas_.delta_n[il] = n - desde;
        }
        rendimiento.ms_atencion += ms_desde(t0);
        t0 = Reloj::now();
        hilos_.para(n, [&](int64_t a, int64_t b, int) {
            for (int64_t t = a; t < b; ++t) rms_norm(x.data() + t * E, c.ffn_norm.data(), hn.data() + t * E, E, h.eps);
        });
        if (c.moe) moe(il, hn.data(), n, sal.data(), x.data());
        else ffn_densa(c.ffn_gate, c.ffn_up, c.ffn_down, hn.data(), n, sal.data(), &c.ffn_gate_b, &c.ffn_up_b, &c.ffn_down_b);
        for (int64_t i = 0; i < n * E; ++i) x[i] += sal[i];
        rendimiento.ms_ffn += ms_desde(t0);
        // 🔮 Afinar: con la capa ya entera, la siguiente se adivina otra vez con el residuo completo (lo que de verdad
        // le llega, salvo su atención).  Mucho más certero; lo que falte se trae mientras calcula la atención.
        if (adivino && n <= 4 && il + 1 < h.n_capas && capas_[il + 1].moe) afinar_adivino(il + 1, x.data(), n);
    }
    auto t0 = Reloj::now();
    const int desde = todos ? 0 : n - 1;
    const int cuantos = n - desde;
    for (int t = desde; t < n; ++t) rms_norm(x.data() + t * E, norm_salida_.data(), hn.data() + (t - desde) * E, E, h.eps);
    if (en_borrador_ && cand_borr_) {
        // Borrador: solo las filas de los candidatos (en tramos seguidos), del último token.
        const std::vector<int32_t> & cd = *cand_borr_;
        logits.assign(cd.size(), 0.0f);
        Entrada en;
        en.preparar(hilos_, salida_.tipo, hn.data(), E, 1, E);
        hilos_.para((int64_t) cd.size(), [&](int64_t a, int64_t b, int) {
            for (int64_t i = a; i < b;) {
                int64_t j = i + 1;
                while (j < b && cd[(size_t) j] == cd[(size_t) j - 1] + 1) ++j;
                en.filas(salida_, salida_.fila(cd[(size_t) i]), j - i, logits.data() + i, 1);
                i = j;
            }
        }, 256);
        if (!sesgo_salida_.empty())
            for (size_t i = 0; i < cd.size(); ++i) logits[i] += sesgo_salida_[(size_t) cd[i]];
        rendimiento.ms_salida += ms_desde(t0);
        return;  // st.n_pos no se mueve
    }
    logits.assign((size_t) cuantos * h.n_vocab, 0.0f);
    matmul(hilos_, salida_, hn.data(), E, logits.data(), h.n_vocab, cuantos);
    if (!sesgo_salida_.empty())
        for (int t = 0; t < cuantos; ++t)
            for (int j = 0; j < h.n_vocab; ++j) logits[(size_t) t * h.n_vocab + j] += sesgo_salida_[j];
    rendimiento.ms_salida += ms_desde(t0);
    rendimiento.tokens += (uint64_t) n;
    st.n_pos += n;
}

void Modelo::evaluar_lote(const std::vector<Estado *> & sts, const int32_t * tokens, std::vector<float> & logits) {
    const Hparams & h = hp_;
    const int n = (int) sts.size();
    if (n == 0) return;
    for (Estado * s : sts) s->reservar(s->n_pos + 1);
    const int64_t E = h.n_embd;
    fuente_->nuevo_paso();
    struct Marca {
        bool & b;
        explicit Marca(bool & x) : b(x) { b = true; }
        ~Marca() { b = false; }
    } marca(en_lote_);
    std::vector<float> x((size_t) (n * E)), hn((size_t) (n * E)), sal((size_t) (n * E));
    for (int t = 0; t < n; ++t) {
        if (tokens[t] < 0 || tokens[t] >= tok_embd_.ne[1]) throw std::runtime_error("token outside the vocabulary");
        fila_f32(tok_embd_, tokens[t], x.data() + t * E);
    }
    for (int il = 0; il < h.n_capas; ++il) {
        const Capa & c = capas_[il];
        auto t0 = Reloj::now();
        hilos_.para(n, [&](int64_t a, int64_t b, int) {
            for (int64_t t = a; t < b; ++t) rms_norm(x.data() + t * E, c.attn_norm.data(), hn.data() + t * E, E, h.eps);
        });
        if (!c.recurrente && !c.mla) atencion_normal(il, *sts[0], hn.data(), n, sal.data(), &sts);
        else
            for (int t = 0; t < n; ++t) {  // MLA y capas recurrentes: cada conversación por su lado
                if (c.recurrente) deltanet(il, *sts[(size_t) t], hn.data() + t * E, 1, sal.data() + t * E);
                else atencion_mla(il, *sts[(size_t) t], hn.data() + t * E, 1, sal.data() + t * E);
            }
        for (int64_t i = 0; i < n * E; ++i) x[i] += sal[i];
        rendimiento.ms_atencion += ms_desde(t0);
        t0 = Reloj::now();
        hilos_.para(n, [&](int64_t a, int64_t b, int) {
            for (int64_t t = a; t < b; ++t) rms_norm(x.data() + t * E, c.ffn_norm.data(), hn.data() + t * E, E, h.eps);
        });
        if (c.moe) moe(il, hn.data(), n, sal.data(), x.data());
        else ffn_densa(c.ffn_gate, c.ffn_up, c.ffn_down, hn.data(), n, sal.data(), &c.ffn_gate_b, &c.ffn_up_b, &c.ffn_down_b);
        for (int64_t i = 0; i < n * E; ++i) x[i] += sal[i];
        rendimiento.ms_ffn += ms_desde(t0);
    }
    auto t0 = Reloj::now();
    for (int t = 0; t < n; ++t) rms_norm(x.data() + t * E, norm_salida_.data(), hn.data() + t * E, E, h.eps);
    logits.assign((size_t) n * h.n_vocab, 0.0f);
    matmul(hilos_, salida_, hn.data(), E, logits.data(), h.n_vocab, n);
    if (!sesgo_salida_.empty())
        for (int t = 0; t < n; ++t)
            for (int j = 0; j < h.n_vocab; ++j) logits[(size_t) t * h.n_vocab + j] += sesgo_salida_[j];
    rendimiento.ms_salida += ms_desde(t0);
    rendimiento.tokens += (uint64_t) n;
    for (Estado * s : sts) s->n_pos += 1;
}

uint64_t Modelo::bytes_kv_por_token() const {
    const Hparams & h = hp_;
    uint64_t b = 0;
    const auto lado = [&](int64_t cabezas, int64_t d) { b += (uint64_t) cabezas * FormaKV{tipo_kv_, d}.bytes_cabeza(); };
    for (int il = 0; il < h.n_capas; ++il) {
        const Capa & c = capas_[il];
        if (c.recurrente) continue;
        if (c.mla && !c.wk_b.vacio()) lado(1, h.kv_lora + h.n_rot);
        else if (c.mla) { lado(h.n_cabezas[il], h.hd_k_mla); lado(h.n_cabezas[il], h.hd_v_mla); }
        else { lado(h.n_cabezas_kv[il], h.hd_k); lado(h.n_cabezas_kv[il], h.hd_v); }
    }
    return b / (uint64_t) kFilasKV;
}

// Atención de Qwen2/3/3MoE y la de Qwen3.5 (con puerta por cabeza).
void Modelo::atencion_normal(int il, Estado & st, const float * hn, int n, float * sal, const std::vector<Estado *> * filas) {
    const Hparams & h = hp_;
    const Capa & c = capas_[il];
    const int nh = h.n_cabezas[il], nkv = h.n_cabezas_kv[il], hd = h.hd_k, hdv = h.hd_v;
    const bool con_puerta = h.arq == Arq::Qwen35 || h.arq == Arq::Qwen35Moe || h.arq == Arq::Qwen3Next;
    const int dq = nh * hd * (con_puerta ? 2 : 1), dk = nkv * hd, dv = nkv * hdv;
    const int64_t E = h.n_embd;
    std::vector<float> q((size_t) n * dq), k((size_t) n * dk), v((size_t) n * dv);
    if (!c.wqkv.vacio()) {
        std::vector<float> qkv((size_t) n * (dq + dk + dv));
        matmul(hilos_, c.wqkv, hn, E, qkv.data(), dq + dk + dv, n);
        for (int t = 0; t < n; ++t) {
            float * f = qkv.data() + (size_t) t * (dq + dk + dv);
            if (!c.bqkv.empty()) for (int i = 0; i < dq + dk + dv; ++i) f[i] += c.bqkv[i];
            std::memcpy(q.data() + (size_t) t * dq, f, (size_t) dq * 4);
            std::memcpy(k.data() + (size_t) t * dk, f + dq, (size_t) dk * 4);
            std::memcpy(v.data() + (size_t) t * dv, f + dq + dk, (size_t) dv * 4);
        }
    } else if (n == 1) {  // al escribir: q, k y v en un solo reparto
        const Peso * pw[3] = {&c.wq, &c.wk, &c.wv};
        float * py[3] = {q.data(), k.data(), v.data()};
        matmul_varios(hilos_, pw, py, 3, hn);
    } else {
        const Peso * pw[3] = {&c.wq, &c.wk, &c.wv};
        float * py[3] = {q.data(), k.data(), v.data()};
        if (!(c.wq.gpu && g_matmul_gpu_varios && g_matmul_gpu_varios(pw, py, 3, hn, n))) {  // en la gráfica: un envío
            matmul(hilos_, c.wq, hn, E, q.data(), dq, n);
            matmul(hilos_, c.wk, hn, E, k.data(), dk, n);
            matmul(hilos_, c.wv, hn, E, v.data(), dv, n);
        }
    }
    auto suma = [](float * f, const std::vector<float> & b, int n_tok, int d) {
        if (b.empty()) return;
        for (int t = 0; t < n_tok; ++t) for (int i = 0; i < d; ++i) f[(size_t) t * d + i] += b[i];
    };
    suma(q.data(), c.bq, n, dq);
    suma(k.data(), c.bk, n, dk);
    suma(v.data(), c.bv, n, dv);

    const Rope rope = rope_capa(il);
    const int paso_q = con_puerta ? 2 * hd : hd;
    if (filas) {
        // 🚦 Lote: la fila t es el siguiente token de la conversación (*filas)[t], en su posición y con su memoria.
        const float escala_l = h.escala_atencion != 0.0f ? h.escala_atencion : 1.0f / std::sqrt((float) hd);
        const int grupo_l = nh / nkv;
        std::vector<float> o((size_t) n * nh * hdv);
        hilos_.para(n, [&](int64_t a, int64_t b, int) {
            std::vector<float> tmp((size_t) hd), cs((size_t) std::max(2, rope.n_dims));
            for (int64_t t = a; t < b; ++t) {
                Estado & s = *(*filas)[(size_t) t];
                const int64_t pos = s.n_pos;
                rope.tabla(pos, cs.data());
                for (int hh = 0; hh < nh; ++hh) {
                    float * qh = q.data() + (size_t) t * dq + (size_t) hh * paso_q;
                    if (!c.q_norm.empty()) {
                        rms_norm(qh, c.q_norm.data(), tmp.data(), hd, h.eps);
                        std::memcpy(qh, tmp.data(), (size_t) hd * 4);
                    }
                    rope.aplicar_con(qh, cs.data());
                    if (h.temp_atencion != 0.0f && h.temp_suelo > 0) {
                        const float f = std::log(std::floor((float) pos / (float) h.temp_suelo) + 1.0f) * h.temp_atencion + 1.0f;
                        for (int i = 0; i < hd; ++i) qh[i] *= f;
                    }
                }
                for (int hh = 0; hh < nkv; ++hh) {
                    float * kh = k.data() + (size_t) t * dk + (size_t) hh * hd;
                    if (!c.k_norm.empty()) {
                        rms_norm(kh, c.k_norm.data(), tmp.data(), hd, h.eps);
                        std::memcpy(kh, tmp.data(), (size_t) hd * 4);
                    }
                    rope.aplicar_con(kh, cs.data());
                }
                s.k[il].poner(pos, k.data() + (size_t) t * dk);
                s.v[il].poner(pos, v.data() + (size_t) t * dv);
            }
        });
        hilos_.para((int64_t) n * nkv, [&](int64_t a, int64_t b, int) {
            std::vector<const float *> qs;
            std::vector<float *> os;
            std::vector<int64_t> np;
            std::vector<float> p;
            for (int64_t it = a; it < b; ++it) {
                const int t = (int) (it / nkv), kvh = (int) (it % nkv);
                Estado & s = *(*filas)[(size_t) t];
                qs.clear();
                os.clear();
                np.clear();
                for (int hh = kvh * grupo_l; hh < (kvh + 1) * grupo_l; ++hh) {
                    qs.push_back(q.data() + (size_t) t * dq + (size_t) hh * paso_q);
                    os.push_back(o.data() + ((size_t) t * nh + hh) * hdv);
                    np.push_back(s.n_pos + 1);
                }
                p.resize(qs.size() * (size_t) (s.n_pos + 1));
                atencion_kv(qs.data(), np.data(), (int) qs.size(), s.k[il].cabeza(kvh), s.v[il].cabeza(kvh), hd, hdv, escala_l, os.data(), p.data());
                if (con_puerta)
                    for (size_t i = 0; i < qs.size(); ++i) {
                        const float * gate = qs[i] + hd;
                        for (int j = 0; j < hdv; ++j) os[i][j] *= sigmoide(gate[j]);
                    }
            }
        }, 1);
        matmul(hilos_, c.wo, o.data(), (int64_t) nh * hdv, sal, h.n_embd, n);
        suma(sal, c.bo, n, h.n_embd);
        return;
    }
    LadoKV & K = st.k[il], & V = st.v[il];
    // Normas por cabeza, RoPE y guardar K/V en la caché.
    hilos_.para(n, [&](int64_t a, int64_t b, int) {
        std::vector<float> tmp((size_t) hd), cs((size_t) std::max(2, rope.n_dims));
        for (int64_t t = a; t < b; ++t) {
            const int64_t pos = st.n_pos + t;
            rope.tabla(pos, cs.data());  // una vez por token: vale para todas las cabezas
            for (int hh = 0; hh < nh; ++hh) {
                float * qh = q.data() + (size_t) t * dq + (size_t) hh * paso_q;
                if (!c.q_norm.empty()) {
                    rms_norm(qh, c.q_norm.data(), tmp.data(), hd, h.eps);
                    std::memcpy(qh, tmp.data(), (size_t) hd * 4);
                }
                rope.aplicar_con(qh, cs.data());
                if (h.temp_atencion != 0.0f && h.temp_suelo > 0) {  // temperatura de atención (Mistral3)
                    const float f = std::log(std::floor((float) pos / (float) h.temp_suelo) + 1.0f) * h.temp_atencion + 1.0f;
                    for (int i = 0; i < hd; ++i) qh[i] *= f;
                }
            }
            for (int hh = 0; hh < nkv; ++hh) {
                float * kh = k.data() + (size_t) t * dk + (size_t) hh * hd;
                if (!c.k_norm.empty()) {
                    rms_norm(kh, c.k_norm.data(), tmp.data(), hd, h.eps);
                    std::memcpy(kh, tmp.data(), (size_t) hd * 4);
                }
                rope.aplicar_con(kh, cs.data());
            }
            K.poner(pos, k.data() + (size_t) t * dk);
            V.poner(pos, v.data() + (size_t) t * dv);
        }
    });
    const float escala = h.escala_atencion != 0.0f ? h.escala_atencion : 1.0f / std::sqrt((float) hd);
    const int grupo = nh / nkv;
    std::vector<float> o((size_t) n * nh * hdv);
    if (n > 1) {
        // Leer el prompt: por grupos de cabezas que comparten K/V y unos cuantos tokens, cada fila de la caché se lee
        // una vez para todas sus consultas.
        constexpr int TT = 8;  // medido: 8 lee K/V la mitad de veces que 4 (-6 % en el núcleo de la atención); 16 no gana más
        const int64_t bloques_t = (n + TT - 1) / TT;
        hilos_.para((int64_t) nkv * bloques_t, [&](int64_t a, int64_t b, int) {
            std::vector<const float *> qs;
            std::vector<float *> os;
            std::vector<int64_t> np;
            std::vector<float> p;
            for (int64_t it = a; it < b; ++it) {
                const int kvh = (int) (it / bloques_t), t0 = (int) (it % bloques_t) * TT, t1 = std::min(n, t0 + TT);
                qs.clear();
                os.clear();
                np.clear();
                for (int t = t0; t < t1; ++t)
                    for (int hh = kvh * grupo; hh < (kvh + 1) * grupo; ++hh) {
                        qs.push_back(q.data() + (size_t) t * dq + (size_t) hh * paso_q);
                        os.push_back(o.data() + ((size_t) t * nh + hh) * hdv);
                        np.push_back(st.n_pos + t + 1);
                    }
                p.resize(qs.size() * (size_t) (st.n_pos + t1));
                atencion_kv(qs.data(), np.data(), (int) qs.size(), K.cabeza(kvh), V.cabeza(kvh), hd, hdv, escala, os.data(), p.data());
                if (con_puerta)
                    for (size_t i = 0; i < qs.size(); ++i) {
                        const float * gate = qs[i] + hd;
                        for (int j = 0; j < hdv; ++j) os[i][j] *= sigmoide(gate[j]);
                    }
            }
        }, 1, 16);  // con máscara causal los últimos tokens cuestan más: trozos pequeños para repartir bien
    } else {
        // ⚡ Un token: las cabezas de cada grupo GQA van juntas, así cada fila de K y V se lee una vez por grupo y no
        // una por cabeza (con 8 cabezas por grupo, 8 veces menos memoria; con contextos largos es lo que más pesa).
        // Si hay más hilos que grupos, cada grupo se parte para que trabajen todos.
        int sub = grupo;
        while (sub > 1 && (int64_t) nkv * ((grupo + sub - 1) / sub) < hilos_.n()) sub = (sub + 1) / 2;
        const int partes = (grupo + sub - 1) / sub;
        hilos_.para((int64_t) nkv * partes, [&](int64_t a, int64_t b, int) {
            std::vector<const float *> qs;
            std::vector<float *> os;
            std::vector<int64_t> np;
            std::vector<float> p;
            for (int64_t it = a; it < b; ++it) {
                const int kvh = (int) (it / partes), h0 = kvh * grupo + (int) (it % partes) * sub,
                          h1 = std::min((kvh + 1) * grupo, h0 + sub);
                qs.clear();
                os.clear();
                np.clear();
                for (int hh = h0; hh < h1; ++hh) {
                    qs.push_back(q.data() + (size_t) hh * paso_q);
                    os.push_back(o.data() + (size_t) hh * hdv);
                    np.push_back(st.n_pos + 1);
                }
                p.resize(qs.size() * (size_t) (st.n_pos + 1));
                atencion_kv(qs.data(), np.data(), (int) qs.size(), K.cabeza(kvh), V.cabeza(kvh), hd, hdv, escala, os.data(), p.data());
                if (con_puerta)
                    for (size_t i = 0; i < qs.size(); ++i) {
                        const float * gate = qs[i] + hd;
                        for (int j = 0; j < hdv; ++j) os[i][j] *= sigmoide(gate[j]);
                    }
            }
        }, 1);
    }
    matmul(hilos_, c.wo, o.data(), (int64_t) nh * hdv, sal, h.n_embd, n);
    suma(sal, c.bo, n, h.n_embd);
}

// MLA de DeepSeek/Kimi.  Con attn_k_b/attn_v_b se usa la forma "absorbida": la caché guarda el vector latente
// comprimido (kv_lora) más la parte con RoPE, una sola "cabeza" para todas.
void Modelo::atencion_mla(int il, Estado & st, const float * hn, int n, float * sal) {
    const Hparams & h = hp_;
    const Capa & c = capas_[il];
    const int nh = h.n_cabezas[il], hk = h.hd_k_mla, hv = h.hd_v_mla, rot = h.n_rot, nope = hk - rot, lora = h.kv_lora;
    const int64_t E = h.n_embd;
    std::vector<float> q((size_t) n * nh * hk);
    std::vector<float> kvpe((size_t) n * (lora + rot));
    // q (o su primera mitad) y kv_a leen la misma entrada: en la gráfica van en un solo envío.
    auto dos = [&](const Peso & a, float * ya, int64_t da, const Peso & b, float * yb, int64_t db) {
        const Peso * pw[2] = {&a, &b};
        float * py[2] = {ya, yb};
        if (a.gpu && g_matmul_gpu_varios && g_matmul_gpu_varios(pw, py, 2, hn, n)) return;
        matmul(hilos_, a, hn, E, ya, da, n);
        matmul(hilos_, b, hn, E, yb, db, n);
    };
    if (!c.wq.vacio()) {
        dos(c.wq, q.data(), (int64_t) nh * hk, c.wkv_a, kvpe.data(), lora + rot);
    } else {
        std::vector<float> qa((size_t) n * h.q_lora), qn((size_t) n * h.q_lora);
        dos(c.wq_a, qa.data(), h.q_lora, c.wkv_a, kvpe.data(), lora + rot);
        for (int t = 0; t < n; ++t) rms_norm(qa.data() + (size_t) t * h.q_lora, c.q_a_norm.data(), qn.data() + (size_t) t * h.q_lora, h.q_lora, h.eps);
        matmul(hilos_, c.wq_b, qn.data(), h.q_lora, q.data(), (int64_t) nh * hk, n);
    }

    // kq_scale con la corrección de YaRN (deepseek2.cpp)
    const float attn_org = h.yarn_atencion * (1.0f + 0.1f * std::log(1.0f / h.rope_escala));
    const float mscale = attn_org * (1.0f + 0.1f * h.yarn_log_mul * std::log(1.0f / h.rope_escala));
    const float escala = mscale * mscale / std::sqrt((float) hk);
    const Rope rope = rope_capa(il);
    std::vector<float> o((size_t) n * nh * hv);

    if (!c.wk_b.vacio()) {
        const int dK = lora + rot;
        LadoKV & K = st.k[il];
        std::vector<float> dst((size_t) dK);
        // Caché: [kv_cmpr normalizado | k_pe con RoPE]
        for (int t = 0; t < n; ++t) {
            const int64_t pos = st.n_pos + t;
            float * f = kvpe.data() + (size_t) t * dK;
            rms_norm(f, c.kv_a_norm.data(), dst.data(), lora, h.eps);
            std::memcpy(dst.data() + lora, f + lora, (size_t) rot * 4);
            rope.aplicar(dst.data() + lora, pos);
            K.poner(pos, dst.data());
        }
        // q_abs = wk_b(h) · q_nope ; Q = [q_abs | q_pe]
        std::vector<float> Q((size_t) n * nh * dK), cs((size_t) n * std::max(2, rope.n_dims));
        for (int t = 0; t < n; ++t) rope.tabla(st.n_pos + t, cs.data() + (size_t) t * std::max(2, rope.n_dims));
        hilos_.para((int64_t) n * nh, [&](int64_t a, int64_t b, int) {
            std::vector<float> fila((size_t) nope);
            for (int64_t i = a; i < b; ++i) {
                const int t = (int) (i / nh), hh = (int) (i % nh);
                float * qh = q.data() + ((size_t) t * nh + hh) * hk;
                float * Qh = Q.data() + ((size_t) t * nh + hh) * dK;
                for (int j = 0; j < lora; ++j) {
                    fila_f32(c.wk_b, j, fila.data(), hh);
                    Qh[j] = producto(fila.data(), qh, nope);
                }
                std::memcpy(Qh + lora, qh + nope, (size_t) rot * 4);
                rope.aplicar_con(Qh + lora, cs.data() + (size_t) t * std::max(2, rope.n_dims));
            }
        });
        // Atención (V = las primeras `lora` columnas de K) y descompresión con wv_b.
        hilos_.para((int64_t) n * nh, [&](int64_t a, int64_t b, int) {
            // (todas las cabezas miran la misma K: de 8 en 8, cada fila se trae de la RAM una vez para las 8)
            constexpr int64_t JJ = 8;
            std::vector<float> p((size_t) (st.n_pos + n) * (size_t) JJ), lat((size_t) lora * (size_t) JJ), fila((size_t) lora);
            for (int64_t i0 = a; i0 < b; i0 += JJ) {
                const float * qs[JJ];
                float * sal_l[JJ];
                int64_t np[JJ];
                const int nq = (int) std::min(JJ, b - i0);
                for (int q_ = 0; q_ < nq; ++q_) {
                    qs[q_] = Q.data() + (size_t) (i0 + q_) * dK;
                    sal_l[q_] = lat.data() + (size_t) q_ * lora;
                    np[q_] = st.n_pos + (i0 + q_) / nh + 1;
                }
                const VistaKV todo = K.cabeza(0);
                atencion_kv(qs, np, nq, todo, todo, dK, lora, escala, sal_l, p.data());
                for (int q_ = 0; q_ < nq; ++q_) {
                    const int64_t i = i0 + q_;
                    float * oh = o.data() + (size_t) i * hv;
                    for (int j = 0; j < hv; ++j) {
                        fila_f32(c.wv_b, j, fila.data(), (int) (i % nh));
                        oh[j] = producto(fila.data(), sal_l[q_], lora);
                    }
                }
            }
        });
    } else {
        // Sin absorción: wkv_b descomprime K_nope y V por cabeza.
        std::vector<float> cmpr((size_t) n * lora), kv((size_t) n * nh * (nope + hv));
        for (int t = 0; t < n; ++t) rms_norm(kvpe.data() + (size_t) t * (lora + rot), c.kv_a_norm.data(), cmpr.data() + (size_t) t * lora, lora, h.eps);
        matmul(hilos_, c.wkv_b, cmpr.data(), lora, kv.data(), (int64_t) nh * (nope + hv), n);
        LadoKV & K = st.k[il], & V = st.v[il];
        std::vector<float> kd((size_t) hk);
        for (int t = 0; t < n; ++t) {
            const int64_t pos = st.n_pos + t;
            std::vector<float> kpe(kvpe.begin() + (size_t) t * (lora + rot) + lora, kvpe.begin() + (size_t) (t + 1) * (lora + rot));
            std::vector<float> cs((size_t) std::max(2, rope.n_dims));
            rope.tabla(pos, cs.data());
            rope.aplicar_con(kpe.data(), cs.data());
            for (int hh = 0; hh < nh; ++hh) {
                const float * f = kv.data() + ((size_t) t * nh + hh) * (nope + hv);
                std::memcpy(kd.data(), f, (size_t) nope * 4);
                std::memcpy(kd.data() + nope, kpe.data(), (size_t) rot * 4);
                K.poner_cabeza(pos, hh, kd.data());
                V.poner_cabeza(pos, hh, f + nope);
                rope.aplicar_con(q.data() + ((size_t) t * nh + hh) * hk, cs.data(), nope);
            }
        }
        hilos_.para((int64_t) n * nh, [&](int64_t a, int64_t b, int) {
            std::vector<float> p((size_t) (st.n_pos + n));
            for (int64_t i = a; i < b; ++i) {
                const int t = (int) (i / nh), hh = (int) (i % nh);
                const float * qh = q.data() + ((size_t) t * nh + hh) * hk;
                float * oh = o.data() + ((size_t) t * nh + hh) * hv;
                const int64_t np = st.n_pos + t + 1;
                atencion_kv(&qh, &np, 1, K.cabeza(hh), V.cabeza(hh), hk, hv, escala, &oh, p.data());
            }
        });
    }
    matmul(hilos_, c.wo, o.data(), (int64_t) nh * hv, sal, h.n_embd, n);
}

// Gated DeltaNet de Qwen3.5 (delta-net-base.cpp + ggml_ssm_conv + ggml_gated_delta_net).
// Un paso de la regla delta para la cabeza `hh` con el token `t` (f: su fila de la convolución ya normalizada).  Lo
// usan deltanet() y volver_atras(): así rehacer unos tokens da exactamente el mismo estado.
void Modelo::paso_delta(float * M, const float * f, int t, int hh, int kh, const float * beta, const float * alfa, float * delta) const {
    const Hparams & h = hp_;
    const int hk = h.ssm_estado, nk = h.ssm_grupos, nv = h.ssm_dt_rango, hv = h.ssm_interno / nv;
    const float * kd = f + (size_t) (nk + kh) * hk;
    const float * vd = f + (size_t) 2 * nk * hk + (size_t) hh * hv;
    const float bt = beta[(size_t) t * nv + hh];
    const float dec = std::exp(alfa[(size_t) t * nv + hh]);
    for (int64_t i = 0; i < (int64_t) hv * hv; ++i) M[i] *= dec;
    for (int j = 0; j < hv; ++j) delta[j] = (vd[j] - producto(M + (size_t) j * hv, kd, hv)) * bt;
    for (int j = 0; j < hv; ++j) {
        float * fila = M + (size_t) j * hv;
        const float d = delta[j];
        for (int i = 0; i < hv; ++i) fila[i] += kd[i] * d;
    }
}

void Modelo::volver_atras(Estado & st, int quedan) {
    Estado::Deshacer & dh = st.deshacer;
    if (dh.n <= 0) return;
    const Hparams & h = hp_;
    const int hk = h.ssm_estado, nk = h.ssm_grupos, nv = h.ssm_dt_rango, hv = h.ssm_interno / nv, Kc = h.ssm_conv;
    const int canales = h.ssm_interno + 2 * nk * hk;
    quedan = std::clamp(quedan, 0, dh.n);
    for (int il = 0; il < h.n_capas; ++il) {
        if (!capas_[il].recurrente || (size_t) il >= dh.ssm0.size() || dh.ssm0[il].empty()) continue;
        // convolución: las K-1 filas de la ventana que acaban en el último token que queda
        std::memcpy(st.conv[il].data(), dh.ventana[il].data() + (size_t) quedan * canales, (size_t) (Kc - 1) * canales * 4);
        st.ssm[il] = dh.ssm0[il];
        const std::vector<float> & conv = dh.conv[il];
        hilos_.para(nv, [&](int64_t a, int64_t b, int) {
            std::vector<float> delta((size_t) hv);
            for (int64_t hh = a; hh < b; ++hh) {
                float * M = st.ssm[il].data() + (size_t) hh * hv * hv;
                const int kh = h.gdn_intercalado ? (int) (hh / (nv / nk)) : (int) (hh % nk);
                for (int t = 0; t < quedan; ++t)
                    paso_delta(M, conv.data() + (size_t) t * canales, t, (int) hh, kh, dh.beta[il].data(), dh.alfa[il].data(), delta.data());
            }
        });
    }
    dh.n = 0;
}

void Modelo::deltanet(int il, Estado & st, const float * hn, int n, float * sal) {
    const Hparams & h = hp_;
    const Capa & c = capas_[il];
    const int hk = h.ssm_estado, nk = h.ssm_grupos, nv = h.ssm_dt_rango, hv = h.ssm_interno / nv, Kc = h.ssm_conv;
    const int canales = h.ssm_interno + 2 * nk * hk;
    const int64_t E = h.n_embd;
    if (hk != hv) throw std::runtime_error("DeltaNet with different head sizes (not supported)");
    std::vector<float> qkv((size_t) n * canales), z((size_t) n * h.ssm_interno), beta((size_t) n * nv), alfa((size_t) n * nv);
    const int r = nv / nk;  // cabezas v por cada cabeza q/k
    if (c.ssm_in.vacio()) {
        const Peso * pw[2] = {&c.wqkv, &c.ssm_z};
        float * py[2] = {qkv.data(), z.data()};
        if (!(c.wqkv.gpu && g_matmul_gpu_varios && g_matmul_gpu_varios(pw, py, 2, hn, n))) {  // en la gráfica: un envío
            matmul(hilos_, c.wqkv, hn, E, qkv.data(), canales, n);
            matmul(hilos_, c.ssm_z, hn, E, z.data(), h.ssm_interno, n);
        }
    } else {
        // Qwen3-Next (formato antiguo): por cada cabeza k van juntos [q | k | v (r cabezas) | z (r cabezas)].
        const int por = 2 * hk + 2 * hv * r;
        std::vector<float> qkvz((size_t) n * nk * por);
        matmul(hilos_, c.ssm_in, hn, E, qkvz.data(), (int64_t) nk * por, n);
        for (int t = 0; t < n; ++t)
            for (int g = 0; g < nk; ++g) {
                const float * f = qkvz.data() + ((size_t) t * nk + g) * por;
                float * d = qkv.data() + (size_t) t * canales;
                std::memcpy(d + (size_t) g * hk, f, (size_t) hk * 4);
                std::memcpy(d + (size_t) (nk + g) * hk, f + hk, (size_t) hk * 4);
                std::memcpy(d + (size_t) 2 * nk * hk + (size_t) g * r * hv, f + 2 * hk, (size_t) r * hv * 4);
                std::memcpy(z.data() + (size_t) t * h.ssm_interno + (size_t) g * r * hv, f + 2 * hk + r * hv, (size_t) r * hv * 4);
            }
    }
    if (c.ssm_ba.vacio()) {
        matmul(hilos_, c.ssm_beta, hn, E, beta.data(), nv, n);
        matmul(hilos_, c.ssm_alpha, hn, E, alfa.data(), nv, n);
    } else {
        // Qwen3-Next: por cada cabeza k, [beta (r) | alfa (r)].
        std::vector<float> ba((size_t) n * 2 * nv);
        matmul(hilos_, c.ssm_ba, hn, E, ba.data(), 2 * nv, n);
        for (int t = 0; t < n; ++t)
            for (int g = 0; g < nk; ++g)
                for (int j = 0; j < r; ++j) {
                    beta[(size_t) t * nv + g * r + j] = ba[(size_t) t * 2 * nv + g * 2 * r + j];
                    alfa[(size_t) t * nv + g * r + j] = ba[(size_t) t * 2 * nv + g * 2 * r + r + j];
                }
    }
    for (int t = 0; t < n; ++t)
        for (int j = 0; j < nv; ++j) {
            float & b = beta[(size_t) t * nv + j];
            b = sigmoide(b);
            float & g = alfa[(size_t) t * nv + j];
            g = softplus(g + c.ssm_dt_b[j]) * c.ssm_a[j];
        }
    // Convolución causal por canal con el estado de los K-1 pasos anteriores.
    std::vector<float> ventana((size_t) (Kc - 1 + n) * canales), conv((size_t) n * canales);
    std::memcpy(ventana.data(), st.conv[il].data(), (size_t) (Kc - 1) * canales * 4);
    std::memcpy(ventana.data() + (size_t) (Kc - 1) * canales, qkv.data(), (size_t) n * canales * 4);
    hilos_.para(canales, [&](int64_t a, int64_t b, int) {
        for (int64_t ch = a; ch < b; ++ch) {
            const float * w = c.conv1d.data() + (size_t) ch * Kc;
            for (int t = 0; t < n; ++t) {
                float s = 0;
                for (int kk = 0; kk < Kc; ++kk) s += ventana[(size_t) (t + kk) * canales + ch] * w[kk];
                conv[(size_t) t * canales + ch] = silu(s);
            }
        }
    }, 64);
    std::memcpy(st.conv[il].data(), ventana.data() + (size_t) n * canales, (size_t) (Kc - 1) * canales * 4);
    Estado::Deshacer & dh = st.deshacer;
    const bool apuntar = dh.activo && n > 1;
    if (apuntar) {
        const size_t nc = (size_t) h.n_capas;
        for (auto * v : {&dh.ssm0, &dh.ventana, &dh.conv, &dh.beta, &dh.alfa}) if (v->size() < nc) v->resize(nc);
        dh.n = n;
        dh.ventana[il] = ventana;
        dh.beta[il] = beta;
        dh.alfa[il] = alfa;
        dh.ssm0[il] = st.ssm[il];  // el estado de antes del lote
    }
    // Normas L2 de q y k: x / sqrt(sum(x²) + eps)
    for (int t = 0; t < n; ++t) {
        float * f = conv.data() + (size_t) t * canales;
        for (int g = 0; g < 2 * nk; ++g) {
            float * x = f + (size_t) g * hk;
            double s = 0;
            for (int i = 0; i < hk; ++i) s += (double) x[i] * x[i];
            const float esc = 1.0f / std::sqrt((float) s + h.eps);
            for (int i = 0; i < hk; ++i) x[i] *= esc;
        }
    }
    if (apuntar) dh.conv[il] = conv;
    // Regla delta por cabeza de v.  Estado guardado traspuesto: M[j*S + i] = S[i][j].
    std::vector<float> out((size_t) n * nv * hv);
    const float escala = 1.0f / std::sqrt((float) hv);
    hilos_.para(nv, [&](int64_t a, int64_t b, int) {
        std::vector<float> delta((size_t) hv);
        for (int64_t hh = a; hh < b; ++hh) {
            float * M = st.ssm[il].data() + (size_t) hh * hv * hv;
            const int kh = h.gdn_intercalado ? (int) (hh / (nv / nk)) : (int) (hh % nk);
            for (int t = 0; t < n; ++t) {
                const float * f = conv.data() + (size_t) t * canales;
                const float * qd = f + (size_t) kh * hk;
                paso_delta(M, f, t, (int) hh, kh, beta.data(), alfa.data(), delta.data());
                float * o = out.data() + ((size_t) t * nv + hh) * hv;
                for (int j = 0; j < hv; ++j) o[j] = producto(M + (size_t) j * hv, qd, hv) * escala;
            }
        }
    });
    // rms(out por cabeza) * silu(z) -> ssm_out
    std::vector<float> tmp((size_t) hv);
    for (int t = 0; t < n; ++t)
        for (int hh = 0; hh < nv; ++hh) {
            float * o = out.data() + ((size_t) t * nv + hh) * hv;
            const float * zz = z.data() + (size_t) t * h.ssm_interno + (size_t) hh * hv;
            rms_norm(o, c.ssm_norm.data(), tmp.data(), hv, h.eps);
            for (int j = 0; j < hv; ++j) o[j] = tmp[j] * silu(zz[j]);
        }
    matmul(hilos_, c.ssm_out, out.data(), h.ssm_interno, sal, E, n);
}

void Modelo::ffn_densa(const Peso & g, const Peso & u, const Peso & d, const float * hn, int n, float * sal,
                       const std::vector<float> * bg, const std::vector<float> * bu, const std::vector<float> * bd) {
    const int64_t E = hp_.n_embd, F = g.ne[1];
    auto vacio = [](const std::vector<float> * v) { return !v || v->empty(); };
    // Las tres en la misma gráfica y sin sesgos: gate·up → activación → down en un solo envío.
    if (Cocinero * c = dueno_de(g); c && dueno_de(u) == c && dueno_de(d) == c && vacio(bg) && vacio(bu) && vacio(bd)) {
        Cocinero::TareaFfn t;
        t.gate = &g;
        t.up = &u;
        t.down = &d;
        t.x = hn;
        t.ld_x = E;
        t.m = n;
        t.y = sal;
        t.ld_y = E;
        c->ffn({t});
        return;
    }
    std::vector<float> a((size_t) n * F), b((size_t) n * F);
    matmul(hilos_, g, hn, E, a.data(), F, n);
    matmul(hilos_, u, hn, E, b.data(), F, n);
    auto sesgo = [n](float * v, const std::vector<float> * s, int64_t d2) {
        if (s && !s->empty())
            for (int t = 0; t < n; ++t)
                for (int64_t i = 0; i < d2; ++i) v[t * d2 + i] += (*s)[i];
    };
    sesgo(a.data(), bg, F);
    sesgo(b.data(), bu, F);
    for (int t = 0; t < n; ++t) silu_por(a.data() + (size_t) t * F, b.data() + (size_t) t * F, a.data() + (size_t) t * F, F);
    matmul(hilos_, d, a.data(), F, sal, E, n);
    sesgo(sal, bd, E);
}

// Enrutado de expertos (build_moe_ffn de llama.cpp).
void Modelo::enrutar(int il, const float * hn, int n, std::vector<int> & sel, std::vector<float> & pesos, int k_pedido,
                     Hilos * hilos, std::vector<float> * puntos) {
    Hilos & hh_ = hilos ? *hilos : hilos_;
    const Hparams & h = hp_;
    const Capa & c = capas_[il];
    const int ne = (int) c.router.ne[1];
    const int k = k_pedido > 0 ? std::min(k_pedido, ne) : c.n_usados;
    std::vector<float> lg((size_t) n * ne);
    matmul(hh_, c.router, hn, h.n_embd, lg.data(), ne, n, 0, 0, -1);
    sel.assign((size_t) n * k, 0);
    pesos.assign((size_t) n * k, 0.0f);
    std::vector<float> prob((size_t) ne), selp((size_t) ne);
    std::vector<int> idx((size_t) ne);
    if (puntos) puntos->assign((size_t) n * ne, 0.0f);
    for (int t = 0; t < n; ++t) {
        float * l = lg.data() + (size_t) t * ne;
        if (!c.router_b.empty()) for (int e = 0; e < ne; ++e) l[e] += c.router_b[e];
        switch (h.puerta) {
            case Puerta::Softmax: std::copy(l, l + ne, prob.begin()); softmax(prob.data(), ne); break;
            case Puerta::Sigmoide: for (int e = 0; e < ne; ++e) prob[e] = sigmoide(l[e]); break;
            case Puerta::SoftmaxPeso: std::copy(l, l + ne, prob.begin()); break;
            case Puerta::RaizSoftplus: for (int e = 0; e < ne; ++e) prob[e] = std::sqrt(softplus(l[e])); break;
        }
        selp = prob;
        if (!c.sesgo_seleccion.empty()) for (int e = 0; e < ne; ++e) selp[e] += c.sesgo_seleccion[e];
        if (h.n_grupos > 1) {
            // Puntuación de cada grupo = suma de sus 2 mejores; se quedan los n_grupos_usados mejores grupos.
            const int por = ne / h.n_grupos;
            std::vector<std::pair<float, int>> gs;
            for (int g = 0; g < h.n_grupos; ++g) {
                float m1 = -INFINITY, m2 = -INFINITY;
                for (int e = g * por; e < (g + 1) * por; ++e) {
                    if (selp[e] > m1) { m2 = m1; m1 = selp[e]; }
                    else if (selp[e] > m2) m2 = selp[e];
                }
                gs.push_back({m1 + m2, g});
            }
            std::stable_sort(gs.begin(), gs.end(), [](auto & a, auto & b) { return a.first > b.first; });
            std::vector<bool> vale((size_t) h.n_grupos, false);
            for (int i = 0; i < h.n_grupos_usados; ++i) vale[gs[i].second] = true;
            for (int e = 0; e < ne; ++e) if (!vale[e / por]) selp[e] = -INFINITY;
        }
        if (puntos) std::copy(selp.begin(), selp.end(), puntos->begin() + (long) ((size_t) t * ne));
        std::iota(idx.begin(), idx.end(), 0);
        std::partial_sort(idx.begin(), idx.begin() + k, idx.end(), [&](int a, int b) {
            return selp[a] > selp[b] || (selp[a] == selp[b] && a < b);
        });
        float * w = pesos.data() + (size_t) t * k;
        int * s = sel.data() + (size_t) t * k;
        for (int i = 0; i < k; ++i) {
            s[i] = idx[i];
            w[i] = prob[idx[i]];
        }
        if (h.puerta == Puerta::SoftmaxPeso) softmax(w, k);
        if (h.normalizar_pesos) {
            double suma = 0;
            for (int i = 0; i < k; ++i) suma += w[i];
            const float sm = std::max((float) suma, 6.103515625e-5f);
            for (int i = 0; i < k; ++i) w[i] /= sm;
        }
        if (h.escala_pesos != 0.0f && h.escala_pesos != 1.0f) for (int i = 0; i < k; ++i) w[i] *= h.escala_pesos;
    }
}

// 🔮 Adivino temprano (en su propio hilo): con el residuo tras la atención (+ el experto compartido) y la atención que
// tuvo la capa siguiente en el token anterior, se prueba el enrutador de L+1 y se piden los expertos seguros.
void Modelo::encargar_adivino(int il, const float * residuo, const float * compartido, int n) {
    if (!hilo_adivino_) {
        hilo_adivino_ = std::make_unique<HiloAdivino>();
        HiloAdivino * ha = hilo_adivino_.get();
        ha->t = std::thread([this, ha] {
            for (;;) {
                TrabajoAdivino tr;
                {
                    std::unique_lock<std::mutex> l(ha->mu);
                    ha->cv.wait(l, [&] { return ha->salir || !ha->buzon.empty(); });
                    if (ha->salir) return;
                }
                if (ha->buzon.take(tr))
                    adivinar(tr.il, tr.residuo.data(), tr.compartido.empty() ? nullptr : tr.compartido.data(), tr.n, ha->uno);
            }
        });
    }
    const int64_t E = hp_.n_embd;
    TrabajoAdivino tr;
    tr.il = il;
    tr.n = n;
    tr.residuo.assign(residuo, residuo + (size_t) n * E);
    if (compartido) tr.compartido.assign(compartido, compartido + (size_t) n * E);
    hilo_adivino_->buzon.submit(std::move(tr));
    {
        std::lock_guard<std::mutex> l(hilo_adivino_->mu);
    }
    hilo_adivino_->cv.notify_one();
}

void Modelo::adivinar(int il, const float * residuo, const float * compartido, int n, Hilos & hh) {
    const Hparams & h = hp_;
    const int64_t E = h.n_embd;
    std::vector<float> xp((size_t) n * E), xn((size_t) n * E);
    for (int t = 0; t < n; ++t)
        cece::adivino::build_lookahead_residual_input(residuo + (size_t) t * E, compartido ? compartido + (size_t) t * E : nullptr,
                                                     xp.data() + (size_t) t * E, E, 1.0f);
    // (Antes también se adivinaba L+2, pero acertaba poco: traía más de lo que servía.)
    int objetivo = il;
    do ++objetivo; while (objetivo < h.n_capas && !capas_[objetivo].moe);
    if (objetivo >= h.n_capas) return;
    {
        const Capa & co = capas_[objetivo];
        // la atención de la capa objetivo en el token anterior (ver afinar_adivino)
        const std::vector<float> delta = delta_previo(objetivo);
        std::vector<float> xd((size_t) E);
        for (int t = 0; t < n; ++t) {
            const float * xt = xp.data() + (size_t) t * E;
            if (delta.size() == (size_t) E) {
                for (int64_t i = 0; i < E; ++i) xd[i] = xt[i] + delta[i];
                xt = xd.data();
            }
            rms_norm(xt, co.ffn_norm.data(), xn.data() + (size_t) t * E, E, h.eps);
        }
        std::vector<int> pred;
        elegir_adivinados(objetivo, xn.data(), n, co.n_usados + adivino_extra_, pred, hh, kTemprano);
        fuente_->anticipar(objetivo, pred, 1);
    }
}

// Escala en la que se comparan las puntuaciones del enrutador: con softmax, el logaritmo de la probabilidad (las
// diferencias entre expertos son las de los logits, que no cambian de escala de un token a otro); si no, tal cual.
static void escala_margen(Puerta puerta, const float * selp, float * z, int ne) {
    for (int e = 0; e < ne; ++e)
        z[e] = puerta == Puerta::Softmax ? (selp[e] > 0.0f ? std::log(selp[e]) : -INFINITY) : selp[e];
}

// 🔮 Elige expertos para la capa `objetivo` con el enrutador de esa capa (ver PistasAdivino): la afinada, los K más los
// dudosos; la temprana y la lejana, solo los seguros.  Mientras no se sabe cuánto se equivoca una adivinanza en esa
// capa, los K.
void Modelo::elegir_adivinados(int objetivo, const float * xn, int n, int K, std::vector<int> & pred, Hilos & hh, TipoAdivino tipo,
                               std::vector<int> * seguros) {
    std::vector<int> sel;
    std::vector<float> w, puntos;
    enrutar(objetivo, xn, n, sel, w, K, &hh, &puntos);
    const Capa & co = capas_[objetivo];
    const int ne = (int) co.router.ne[1];
    const int k = std::min(co.n_usados, ne);
    float var = 0, m = 0;
    {
        std::lock_guard<std::mutex> l(pistas_.mu);
        if ((size_t) objetivo < pistas_.var[tipo].size()) var = pistas_.var[tipo][objetivo];
        if (tipo == kAfinado) {
            m = (size_t) objetivo < pistas_.margen.size() ? pistas_.margen[objetivo] : 2.0f;
            m *= pistas_.rel;  // este token se está saliendo de lo normal: más margen
        } else {
            m = -0.5f;  // seguros: por encima del K-ésimo
        }
    }
    const bool con_error = var > 0.0f && k > 0;
    pred.clear();
    std::vector<float> z((size_t) ne), orden((size_t) ne), z0;
    std::vector<int> p0;  // lo del primer token (es lo que se mide: con varios, el resto usa una atención más vieja)
    for (int t = 0; t < n; ++t) {
        const size_t antes = pred.size();
        escala_margen(hp_.puerta, puntos.data() + (size_t) t * ne, z.data(), ne);
        if (t == 0) z0 = z;
        if (!con_error || (tipo == kAfinado && K > k)) pred.insert(pred.end(), sel.begin() + (size_t) t * K, sel.begin() + (size_t) (t + 1) * K);
        if (con_error) {
            orden = z;
            std::nth_element(orden.begin(), orden.begin() + (k - 1), orden.end(), std::greater<float>());
            const float umbral = orden[(size_t) k - 1] - m * std::sqrt(var);
            for (int e = 0; e < ne; ++e)
                if (std::isfinite(z[e]) && z[e] >= umbral) pred.push_back(e);
            if (tipo == kAfinado)  // los K siempre (con empates o error, el umbral podría dejar alguno fuera)
                pred.insert(pred.end(), sel.begin() + (size_t) t * K, sel.begin() + (size_t) t * K + k);
        }
        if (t == 0) p0.assign(pred.begin() + (long) antes, pred.end());
        if (t == 0 && seguros) {  // los k del enrutador para el primer token, del más seguro al menos
            seguros->assign(sel.begin(), sel.begin() + std::min(K, k));
            std::sort(seguros->begin(), seguros->end(), [&](int a, int b) { return z[a] > z[b] || (z[a] == z[b] && a < b); });
        }
    }
    std::sort(pred.begin(), pred.end());
    pred.erase(std::unique(pred.begin(), pred.end()), pred.end());
    if (n <= 4) {  // (los lotes más grandes son el prompt: no se miden)
        std::sort(p0.begin(), p0.end());
        p0.erase(std::unique(p0.begin(), p0.end()), p0.end());
        std::lock_guard<std::mutex> l(pistas_.mu);
        auto & P = pistas_.pred[tipo];
        if (P.size() < capas_.size()) {
            P.resize(capas_.size());
            pistas_.puntos[tipo].resize(capas_.size());
            pistas_.paso_pred[tipo].assign(capas_.size(), 0);
        }
        P[objetivo] = std::move(p0);
        pistas_.puntos[tipo][objetivo] = std::move(z0);
        pistas_.paso_pred[tipo][objetivo] = pistas_.paso;
    }
}

std::vector<float> Modelo::delta_previo(int capa) {
    std::lock_guard<std::mutex> l(pistas_.mu);
    if ((size_t) capa >= pistas_.delta_atencion.size()) return {};
    const int64_t E = hp_.n_embd, fila = pistas_.pos - 1 - pistas_.delta_pos[capa];
    if (fila < 0 || fila >= pistas_.delta_n[capa]) return {};
    const auto & d = pistas_.delta_atencion[capa];
    if ((int64_t) d.size() < (fila + 1) * E) return {};
    return std::vector<float>(d.begin() + fila * E, d.begin() + (fila + 1) * E);
}

void Modelo::afinar_adivino(int objetivo, const float * x, int n) {
    const int64_t E = hp_.n_embd;
    const Capa & co = capas_[objetivo];
    std::vector<float> xn((size_t) n * E), xd((size_t) E);
    const std::vector<float> delta = delta_previo(objetivo);
    for (int t = 0; t < n; ++t) {
        // Lo que le llega al enrutador es residuo + atención de su capa: la atención aún no está, se usa la del token
        // anterior en esa capa (cambia poco de un token al siguiente).
        const float * xt = x + (size_t) t * E;
        if (delta.size() == (size_t) E) {
            for (int64_t i = 0; i < E; ++i) xd[i] = xt[i] + delta[i];
            xt = xd.data();
        }
        rms_norm(xt, co.ffn_norm.data(), xn.data() + (size_t) t * E, E, hp_.eps);
    }
    std::vector<int> pred, seguros;
    elegir_adivinados(objetivo, xn.data(), n, co.n_usados + adivino_extra_, pred, hilos_, kAfinado, n == 1 ? &seguros : nullptr);
    if (!seguros.empty()) {
        // Primero los k que elegiría el enrutador; los dudosos, detrás: los que más seguro se usan llegan antes, y si la
        // capa llega antes que los dudosos y no los usa, no se leen.
        std::vector<int> primero(seguros), dudosos;
        std::sort(primero.begin(), primero.end());
        for (int e : pred) if (!std::binary_search(primero.begin(), primero.end(), e)) dudosos.push_back(e);
        fuente_->anticipar(objetivo, seguros, 1);
        if (!dudosos.empty()) fuente_->anticipar(objetivo, dudosos, 2);
    } else {
        fuente_->anticipar(objetivo, pred, 1);
    }
    // 🔁 Y entra un poco en los turnos: los más seguros pueden subir ya a la gráfica mientras la CPU hace la atención.
    if (n == 1 && !seguros.empty()) fuente_->adelantar_gpu(objetivo, seguros);
}

// Tras enrutar de verdad una capa (un solo token): se mide cada adivinanza (cuántos de los elegidos estaban y cuántos
// de los adivinados se usaron), el error de sus puntuaciones y, con los fallos de la afinada, se ajusta su margen.
void Modelo::aprender_adivino(int il, const int * sel, int k, int n, const float * puntos_verdad) {
    std::lock_guard<std::mutex> l(pistas_.mu);
    bool hay[kTiposAdivino];
    bool alguna = false;
    for (int t = 0; t < kTiposAdivino; ++t) {
        hay[t] = (size_t) il < pistas_.pred[t].size() && pistas_.paso_pred[t][il] == pistas_.paso;
        alguna = alguna || hay[t];
    }
    if (!alguna) return;
    auto esta = [](const std::vector<int> & v, int e) { return std::binary_search(v.begin(), v.end(), e); };
    // De un lote, cada experto distinto cuenta una vez (como al traerlos).
    std::vector<int> elegidos(sel, sel + (size_t) n * k);
    std::sort(elegidos.begin(), elegidos.end());
    elegidos.erase(std::unique(elegidos.begin(), elegidos.end()), elegidos.end());
    ++pistas_.medidas;
    pistas_.elegidos += elegidos.size();
    std::vector<int> u;
    for (int t = 0; t < kTiposAdivino; ++t)
        if (hay[t]) {
            const auto & P = pistas_.pred[t][il];
            pistas_.n_pred[t] += P.size();
            u.insert(u.end(), P.begin(), P.end());
            for (int e : elegidos) pistas_.en[t] += esta(P, e);
        }
    std::sort(u.begin(), u.end());
    u.erase(std::unique(u.begin(), u.end()), u.end());
    pistas_.n_union += u.size();
    for (int e : elegidos) pistas_.en_union += esta(u, e);
    if (!puntos_verdad) return;
    const int ne = (int) capas_[il].router.ne[1];
    std::vector<float> zv((size_t) ne);
    escala_margen(hp_.puerta, puntos_verdad, zv.data(), ne);
    for (int t = 0; t < kTiposAdivino; ++t) {
        if (!hay[t]) continue;
        // Error de las puntuaciones adivinadas, sin el desplazamiento común a todos los expertos de ese token.
        const std::vector<float> & zp = pistas_.puntos[t][il];
        if ((int) zp.size() != ne) continue;
        double s1 = 0, s2 = 0;
        int c = 0;
        for (int e = 0; e < ne; ++e)
            if (std::isfinite(zp[e]) && std::isfinite(zv[e])) {
                const double d = (double) zp[e] - zv[e];
                s1 += d;
                s2 += d * d;
                ++c;
            }
        if (c < 2) continue;
        double var = std::max(0.0, s2 / c - (s1 / c) * (s1 / c));
        if (pistas_.var[t].size() < capas_.size()) pistas_.var[t].assign(capas_.size(), 0.0f);
        float & v = pistas_.var[t][il];
        if (t == kAfinado)  // para la capa siguiente de este mismo token
            pistas_.rel = v > 0.0f ? std::clamp((float) std::sqrt(var / v), 0.25f, 4.0f) : 1.0f;
        // Media móvil; un token raro (un cambio brusco de tema) cuenta como mucho 4 veces la varianza que ya había.
        if (v > 0.0f) var = std::min(var, 4.0 * v);
        v = v <= 0.0f ? (float) var : (float) (0.9 * v + 0.1 * var);
    }
    if (hay[kAfinado]) {
        // Margen de esta capa: sube con cada fallo y baja un poco con cada acierto; se equilibra con 1 fallo por cada
        // 2000 elegidos (99,95 % de los expertos adivinados a tiempo).  Uno por capa: unas capas se adivinan mucho
        // mejor que otras y un margen común traía de más en todas.
        int fallos = 0;
        for (int e : elegidos) fallos += !esta(pistas_.pred[kAfinado][il], e);
        constexpr float subida = 0.05f, objetivo_fallos = 0.0005f;
        if (pistas_.margen.size() < capas_.size()) pistas_.margen.resize(capas_.size(), 2.0f);
        float & mg = pistas_.margen[il];
        mg = std::clamp(mg + (fallos ? subida * fallos : -subida * objetivo_fallos * (float) elegidos.size()), 0.25f, 8.0f);
    }
}

std::string Modelo::resumen_adivino() {
    std::lock_guard<std::mutex> l(pistas_.mu);
    if (!pistas_.elegidos) return "";
    auto pc = [&](uint64_t a, uint64_t b) { return b ? 100.0 * (double) a / (double) b : 0.0; };
    const double m = (double) std::max<uint64_t>(1, pistas_.medidas);
    double margen_medio = 0;
    for (float x : pistas_.margen) margen_medio += x;
    margen_medio = pistas_.margen.empty() ? 2.0 : margen_medio / (double) pistas_.margen.size();
    char b[480];
    std::snprintf(b, sizeof b,
                  "predictor per token: early %.1f%% (%.1f experts, right %.1f%%), refined %.2f%% (%.1f, right %.1f%%), together "
                  "%.2f%% (right %.1f%%) · mean margin %.2f",
                  pc(pistas_.en[kTemprano], pistas_.elegidos), pistas_.n_pred[kTemprano] / m, pc(pistas_.en[kTemprano], pistas_.n_pred[kTemprano]),
                  pc(pistas_.en[kAfinado], pistas_.elegidos), pistas_.n_pred[kAfinado] / m, pc(pistas_.en[kAfinado], pistas_.n_pred[kAfinado]),
                  pc(pistas_.en_union, pistas_.elegidos), pc(pistas_.en_union, pistas_.n_union), margen_medio);
    return b;
}

// o += w·y.  La única forma de sumar la salida de un experto: así, se sume en directo o desde su hueco, el resultado es
// idéntico bit a bit (la misma operación, con o sin FMA según el compilador, en el mismo orden).
static inline void sumar_experto(float * o, const float * y, float w, int64_t n) {
    for (int64_t c = 0; c < n; ++c) o[c] += w * y[c];
}

void Modelo::moe(int il, const float * hn, int n, float * sal, const float * residuo) {
    const Hparams & h = hp_;
    const Capa & c = capas_[il];
    const int64_t E = h.n_embd;
    std::vector<int> sel;
    std::vector<float> w;
    std::vector<float> puntos_verdad;
    const bool adivino = adivino_ && !en_borrador_ && !en_lote_;
    const bool medir = adivino && n <= 4;  // de varios tokens se mide el primero
    const int k = en_borrador_ && k_borrador_ > 0 ? std::min(k_borrador_, c.n_usados) : c.n_usados;
    enrutar(il, hn, n, sel, w, k, nullptr, medir ? &puntos_verdad : nullptr);
    if (medir) aprender_adivino(il, sel.data(), k, 1, puntos_verdad.data());

    // Agrupa los tokens por experto: cada experto se pide una vez y se usa con todos sus tokens.
    std::vector<std::vector<std::pair<int, float>>> por_exp((size_t) c.router.ne[1]);
    for (int t = 0; t < n; ++t)
        for (int i = 0; i < k; ++i) por_exp[sel[(size_t) t * k + i]].push_back({t, w[(size_t) t * k + i]});
    std::vector<int> usados;
    for (int e = 0; e < (int) por_exp.size(); ++e) if (!por_exp[e].empty()) usados.push_back(e);
    fuente_->elegidos(il, usados);  // los que falten se piden ya (urgentes)
    if (gpu_ && n > 1) {  // leer el prompt: reparto CPU/gráfica según las filas de cada experto
        std::vector<int> filas(usados.size());
        for (size_t i = 0; i < usados.size(); ++i) filas[i] = (int) por_exp[usados[i]].size();
        fuente_->plan_prompt(il, usados, filas, hilos_.n());
    }
    if (gpu_) fuente_->decidir_gpu(il, usados);  // antes de calcular y en orden: no depende de quién llegue antes

    // Experto(s) compartido(s): primero, porque el adivino los usa (como la cocina).
    std::vector<float> compartido;
    if (!c.gate_sh.vacio()) {
        compartido.resize((size_t) n * E);
        ffn_densa(c.gate_sh, c.up_sh, c.down_sh, hn, n, compartido.data());
        if (!c.puerta_sh.vacio()) {
            std::vector<float> g((size_t) n);
            matmul(hilos_, c.puerta_sh, hn, E, g.data(), 1, n);
            for (int t = 0; t < n; ++t) {
                const float f = sigmoide(g[t]);
                for (int64_t j = 0; j < E; ++j) compartido[(size_t) t * E + j] *= f;
            }
        }
    }
    // Con lotes grandes (el prompt) se usan casi todos los expertos: no hace falta adivinar.
    if (adivino && n <= 4) {
        if (adivino_sincrono_) adivinar(il, residuo, compartido.empty() ? nullptr : compartido.data(), n, hilos_);
        else encargar_adivino(il, residuo, compartido.empty() ? nullptr : compartido.data(), n);
    }

    std::fill(sal, sal + n * E, 0.0f);
    std::vector<float> sal_gpu;
    // 🎯 Misma salida en cada ejecución: por token, las aportaciones se suman en orden de experto.  Con todos los
    // expertos listos (y sin gráfica) hay una sola tanda y se suma directamente.  Si alguno aún viene, cada experto deja
    // su salida en su hueco y se suman al final en ese orden, llegue antes el que llegue.  Si los huecos no caben
    // (prompts enormes), se espera a todos y va en una sola tanda.
    bool una_tanda = false;
    Huecos hu;
    {
        bool todos = true;
        for (int e : usados) todos = todos && fuente_->listo(il, e);
        const double bytes = (double) n * k * E * sizeof(float);
        if (gpu_ || !todos) {
            if (bytes <= 512.0 * 1048576.0) {
                hu.fila.resize(por_exp.size());
                hu.y.assign((size_t) n * k * E, 0.0f);
                hu.w.assign((size_t) n * k, 0.0f);
                std::vector<int> orden((size_t) k);
                for (int t = 0; t < n; ++t) {
                    for (int i = 0; i < k; ++i) orden[i] = i;
                    std::sort(orden.begin(), orden.end(), [&](int a, int b) { return sel[(size_t) t * k + a] < sel[(size_t) t * k + b]; });
                    for (int r = 0; r < k; ++r) {
                        const int i = orden[r], e = sel[(size_t) t * k + i];
                        hu.fila[e].push_back(t * k + r);  // mismo orden que por_exp[e] (tokens crecientes)
                        hu.w[(size_t) t * k + r] = w[(size_t) t * k + i];
                    }
                }
            } else if (!gpu_) {
                una_tanda = true;
            }
        }
    }
    // Se calcula por "tandas": todos los expertos que ya están listos a la vez.  Si alguno aún viene del SSD, va en
    // la tanda siguiente.
    std::vector<int> pendientes = usados;
    std::map<int, Entrada> entradas;  // la entrada cuantizada una vez por formato de peso
    while (!pendientes.empty()) {
        std::vector<int> tanda;
        for (size_t i = 0; i < pendientes.size();) {
            if (fuente_->listo(il, pendientes[i])) {
                tanda.push_back(pendientes[i]);
                pendientes.erase(pendientes.begin() + (long) i);
            } else {
                ++i;
            }
        }
        if (una_tanda) {  // todos juntos, en orden (pedir() espera a los que falten)
            tanda.insert(tanda.end(), pendientes.begin(), pendientes.end());
            pendientes.clear();
            std::sort(tanda.begin(), tanda.end());
        }
        if (tanda.empty()) {  // nada listo: se espera al primero
            tanda.push_back(pendientes.front());
            pendientes.erase(pendientes.begin());
        }
        const std::vector<int> pedidos = tanda;
        std::vector<VistaExperto> ve(tanda.size());
        for (size_t j = 0; j < tanda.size(); ++j) ve[j] = fuente_->pedir(il, tanda[j]);

        // 👨‍🍳 Reparto en tres (reparto en tres): los expertos que ya están en la gráfica (o que la cocina decide subir) los
        // calcula la GPU en otro hilo; los demás, la CPU a la vez.
        std::vector<int> g_ids;
        std::vector<VistaExperto> g_ve;
        if (gpu_) {
            std::vector<int> t_cpu;
            std::vector<VistaExperto> v_cpu;
            for (size_t j = 0; j < tanda.size(); ++j) {
                if (fuente_->en_gpu(il, tanda[j], ve[j])) {
                    g_ids.push_back(tanda[j]);
                    g_ve.push_back(ve[j]);
                } else {
                    t_cpu.push_back(tanda[j]);
                    v_cpu.push_back(ve[j]);
                }
            }
            tanda = t_cpu;
            ve = v_cpu;
        }
        bool en_gpu_ahora = false;
        if (!g_ids.empty()) {
            if (sal_gpu.empty() && !hu.activos()) sal_gpu.assign((size_t) n * E, 0.0f);
            if (!trab_gpu_) trab_gpu_ = std::make_unique<Trabajador>();
            en_gpu_ahora = true;
            trab_gpu_->encargar([&, g_ids, g_ve]() {
                // ⚡ Un solo envío: los expertos que llegan a la VRAM, y gate·up → activación → down de todos.
                const size_t ng = g_ids.size();
                std::vector<std::vector<float>> xin(ng), ys(ng);
                std::vector<Cocinero::TareaFfn> tareas(ng);
                for (size_t q = 0; q < ng; ++q) {
                    const VistaExperto & v = g_ve[q];
                    const auto & lista = por_exp[g_ids[q]];
                    const int m = (int) lista.size();
                    xin[q].resize((size_t) m * E);
                    for (int i = 0; i < m; ++i) std::memcpy(xin[q].data() + (size_t) i * E, hn + (size_t) lista[i].first * E, (size_t) E * 4);
                    ys[q].resize((size_t) m * E);
                    Cocinero::TareaFfn & t = tareas[q];
                    if (!v.gate_up.vacio()) t.gate_up = &v.gate_up;
                    else { t.gate = &v.gate; t.up = &v.up; }
                    t.down = &v.down;
                    t.x = xin[q].data();
                    t.ld_x = E;
                    t.m = m;
                    t.y = ys[q].data();
                    t.ld_y = E;
                }
                gpu_->ffn(tareas, fuente_->tomar_subidas());
                for (size_t q = 0; q < ng; ++q) {
                    const auto & lista = por_exp[g_ids[q]];
                    for (size_t i = 0; i < lista.size(); ++i) {
                        const float * yy = ys[q].data() + i * E;
                        if (hu.activos()) std::memcpy(hu.y.data() + (size_t) hu.fila[g_ids[q]][i] * E, yy, (size_t) E * sizeof(float));
                        else sumar_experto(sal_gpu.data() + (size_t) lista[i].first * E, yy, lista[i].second, E);
                    }
                }
            });
        }
        const int nt = (int) tanda.size();
        if (nt > 0) {
            // Filas de gate+up de cada experto (prefijos para repartir todas las filas entre los hilos).
            std::vector<int64_t> F((size_t) nt), ini((size_t) nt + 1, 0), off_act((size_t) nt + 1, 0);
            for (int j = 0; j < nt; ++j) {
                F[j] = !ve[j].gate_up.vacio() ? ve[j].gate_up.ne[1] / 2 : ve[j].gate.ne[1];
                ini[j + 1] = ini[j] + 2 * F[j];
                off_act[j + 1] = off_act[j] + F[j] * (int64_t) por_exp[tanda[j]].size();
            }
            if (n > 1) {  // leer el prompt: por expertos, con el núcleo de 8 filas x 4 tokens
                moe_cpu_lote(por_exp, tanda, ve, F, off_act, hn, sal, hu.activos() ? &hu : nullptr);
            } else {
                for (int j = 0; j < nt; ++j) {
                    const Tipo tp = !ve[j].gate_up.vacio() ? ve[j].gate_up.tipo : ve[j].gate.tipo;
                    if (!entradas[(int) tp].lista()) entradas[(int) tp].preparar(hilos_, tp, hn, E, n, E);
                    if (ve[j].gate_up.vacio() && ve[j].up.tipo != tp && !entradas[(int) ve[j].up.tipo].lista())
                        entradas[(int) ve[j].up.tipo].preparar(hilos_, ve[j].up.tipo, hn, E, n, E);
                }
                std::vector<float> gu((size_t) off_act[nt] * 2);  // por experto: [token][gate F | up F]
                // Un solo token: cada hilo hace tramos seguidos de filas de cada experto (núcleo de filas).
                hilos_.para(ini[nt], [&](int64_t a2, int64_t b2, int) {
                    int j = (int) (std::upper_bound(ini.begin(), ini.end(), a2) - ini.begin()) - 1;
                    for (int64_t r = a2; r < b2;) {
                        while (r >= ini[j + 1]) ++j;
                        const int64_t fin = std::min(b2, ini[j + 1]), fl = r - ini[j], fl_fin = fin - ini[j];
                        const VistaExperto & v = ve[j];
                        float * base = gu.data() + (size_t) off_act[j] * 2;
                        auto tramo = [&](const Peso & wp, int64_t desde, int64_t hasta, int64_t salida) {
                            if (desde < hasta) entradas.at((int) wp.tipo).filas(wp, wp.fila(desde), hasta - desde, base + salida + desde, 1);
                        };
                        if (!v.gate_up.vacio()) {
                            tramo(v.gate_up, fl, fl_fin, 0);
                        } else {
                            tramo(v.gate, fl, std::min(fl_fin, F[j]), 0);
                            tramo(v.up, std::max(fl, F[j]) - F[j], fl_fin - F[j], F[j]);
                        }
                        r = fin;
                    }
                }, 8);
                // Activación SiLU(gate)·up, compacta: por experto [token][F]
                std::vector<float> act((size_t) off_act[nt]);
                for (int j = 0; j < nt; ++j) {
                    const size_t m = por_exp[tanda[j]].size();
                    for (size_t i = 0; i < m; ++i) {
                        const float * g = gu.data() + (size_t) off_act[j] * 2 + i * 2 * F[j];
                        float * d = act.data() + (size_t) off_act[j] + i * F[j];
                        silu_por(g, g + F[j], d, F[j]);
                    }
                }
                // down: cada hilo se queda con unas filas de la salida y suma la aportación de todos los expertos.
                std::vector<Entrada> en_down((size_t) nt);
                for (int j = 0; j < nt; ++j)
                    en_down[j].preparar(hilos_, ve[j].down.tipo, act.data() + off_act[j], F[j], (int) por_exp[tanda[j]].size(), F[j]);
                hilos_.para(E, [&](int64_t a2, int64_t b2, int) {
                    static thread_local std::vector<float> tmp;
                    if ((int64_t) tmp.size() < b2 - a2) tmp.resize((size_t) (b2 - a2));
                    for (int j = 0; j < nt; ++j) {  // por experto, en orden: cada salida suma igual que antes
                        const auto & lista = por_exp[tanda[j]];
                        en_down[j].filas(ve[j].down, ve[j].down.fila(a2), b2 - a2, tmp.data(), b2 - a2);
                        if (hu.activos()) std::memcpy(hu.y.data() + (size_t) hu.fila[tanda[j]][0] * E + a2, tmp.data(), (size_t) (b2 - a2) * sizeof(float));
                        else sumar_experto(sal + (size_t) lista[0].first * E + a2, tmp.data(), lista[0].second, b2 - a2);
                    }
                }, 16);
            }
        }
        if (en_gpu_ahora) trab_gpu_->esperar();
        for (int e2 : pedidos) fuente_->soltar(il, e2);
    }
    if (hu.activos())
        hilos_.para(n, [&](int64_t a2, int64_t b2, int) {
            for (int64_t t = a2; t < b2; ++t)
                for (int r = 0; r < k; ++r)
                    sumar_experto(sal + (size_t) t * E, hu.y.data() + ((size_t) t * k + r) * E, hu.w[(size_t) t * k + r], E);
        });
    if (!sal_gpu.empty()) for (size_t i = 0; i < sal_gpu.size(); ++i) sal[i] += sal_gpu[i];
    if (!compartido.empty()) for (size_t i = 0; i < compartido.size(); ++i) sal[i] += compartido[i];
}

// Expertos en la CPU con varios tokens (leer el prompt).  Cada experto cuantiza solo sus tokens; si son 4 o más y el
// formato lo permite, usa el núcleo de 8 filas x 4 tokens (repack de ggml) con los pesos reordenados al vuelo.
void Modelo::moe_cpu_lote(const PorExperto & por_exp_, const std::vector<int> & tanda, const std::vector<VistaExperto> & ve,
                          const std::vector<int64_t> & F, const std::vector<int64_t> & off_act, const float * hn, float * sal,
                          Huecos * hu) {
    const int64_t E = hp_.n_embd;
    const int nt = (int) tanda.size();
    // los tokens de cada experto
    std::vector<std::vector<int>> toks((size_t) nt);
    for (int j = 0; j < nt; ++j)
        for (const auto & p : por_exp_[tanda[j]]) toks[j].push_back(p.first);
    std::vector<Entrada> en_g((size_t) nt), en_u((size_t) nt);
    // entradas: gate(+up) y up si va aparte con otro formato.  ⚡ Con núcleo de filas, cada token se cuantiza una vez
    // por formato y cada experto copia los suyos (un token va a K expertos: antes se cuantizaba K veces).
    int n_tok = 0;
    for (const auto & tk : toks) for (int t : tk) n_tok = std::max(n_tok, t + 1);
    std::map<int, std::pair<std::vector<uint8_t>, size_t>> base;  // [tipo] los tokens preparados y sus bytes
    auto preparada = [&](Tipo t) -> const std::pair<std::vector<uint8_t>, size_t> & {
        auto it = base.find((int) t);
        if (it == base.end()) {
            it = base.emplace((int) t, std::pair<std::vector<uint8_t>, size_t>{}).first;
            it->second.second = Entrada::preparar_tokens(hilos_, t, hn, E, n_tok, E, it->second.first);
        }
        return it->second;
    };
    for (int j = 0; j < nt; ++j) {
        const VistaExperto & v = ve[j];
        preparada(!v.gate_up.vacio() ? v.gate_up.tipo : v.gate.tipo);
        if (v.gate_up.vacio()) preparada(v.up.tipo);
    }
    hilos_.para(nt, [&](int64_t a, int64_t b, int) {
        for (int64_t j = a; j < b; ++j) {
            const VistaExperto & v = ve[j];
            const int m = (int) toks[j].size();
            auto preparar = [&](Entrada & en, Tipo t) {
                const auto & pb = base.at((int) t);
                if (pb.second) en.preparar_copia(t, pb.first.data(), pb.second, toks[j].data(), m, E);
                else en.preparar(hilos_, t, hn, E, m, E, toks[j].data(), true);
            };
            const Tipo tg = !v.gate_up.vacio() ? v.gate_up.tipo : v.gate.tipo;
            preparar(en_g[j], tg);
            if (v.gate_up.vacio() && v.up.tipo != tg) preparar(en_u[j], v.up.tipo);
        }
    });
    // gate/up: trabajo en grupos de 8 filas de cada matriz
    struct Pieza {
        int j;
        const Peso * w;
        const Entrada * en;
        int64_t salida, filas, g0;  // columna de salida, filas de la matriz, primer grupo
    };
    std::vector<Pieza> piezas;
    int64_t grupos = 0;
    for (int j = 0; j < nt; ++j) {
        const VistaExperto & v = ve[j];
        auto pon = [&](const Peso * w, const Entrada * en, int64_t salida, int64_t filas) {
            piezas.push_back({j, w, en, salida, filas, grupos});
            grupos += (filas + 7) / 8;
        };
        if (!v.gate_up.vacio()) {
            pon(&v.gate_up, &en_g[j], 0, 2 * F[j]);
        } else {
            pon(&v.gate, &en_g[j], 0, F[j]);
            pon(&v.up, en_u[j].lista() ? &en_u[j] : &en_g[j], F[j], F[j]);
        }
    }
    std::vector<float> gu((size_t) off_act[nt] * 2);  // por experto: [token][gate F | up F]
    hilos_.para(grupos, [&](int64_t a, int64_t b, int) {
        size_t p = (size_t) (std::upper_bound(piezas.begin(), piezas.end(), a, [](int64_t v, const Pieza & q) { return v < q.g0; }) - piezas.begin()) - 1;
        for (int64_t g = a; g < b;) {
            while (p + 1 < piezas.size() && g >= piezas[p + 1].g0) ++p;
            const Pieza & q = piezas[p];
            const int64_t fin = std::min<int64_t>(b, q.g0 + (q.filas + 7) / 8);
            const int64_t f0 = (g - q.g0) * 8, f1 = std::min<int64_t>(q.filas, (fin - q.g0) * 8);
            float * base = gu.data() + (size_t) off_act[q.j] * 2;
            q.en->bloque(*q.w, 0, f0, f1 - f0, base + q.salida + f0, 2 * F[q.j]);
            g = fin;
        }
    }, 1, 16);  // los expertos tienen distinto número de tokens: trozos pequeños para repartir bien
    // SiLU(gate)·up, compacta: por experto [token][F]
    std::vector<float> act((size_t) off_act[nt]);
    hilos_.para(nt, [&](int64_t a, int64_t b, int) {
        for (int64_t j = a; j < b; ++j) {
            const size_t m = toks[j].size();
            for (size_t i = 0; i < m; ++i) {
                const float * g = gu.data() + (size_t) off_act[j] * 2 + i * 2 * F[j];
                float * d = act.data() + (size_t) off_act[j] + i * F[j];
                silu_por(g, g + F[j], d, F[j]);
            }
        }
    });
    // down: cada hilo se queda con unas filas de la salida (grupos de 8) y suma la aportación de todos los expertos
    std::vector<Entrada> en_d((size_t) nt);
    hilos_.para(nt, [&](int64_t a, int64_t b, int) {
        for (int64_t j = a; j < b; ++j)
            en_d[j].preparar(hilos_, ve[j].down.tipo, act.data() + off_act[j], F[j], (int) toks[j].size(), F[j], nullptr, true);
    });
    hilos_.para((E + 7) / 8, [&](int64_t a, int64_t b, int) {
        static thread_local std::vector<float> tmp;
        for (int64_t d0 = a * 8; d0 < std::min<int64_t>(E, b * 8); d0 += 64) {
            const int64_t d1 = std::min<int64_t>({E, b * 8, d0 + 64}), nd = d1 - d0;
            for (int j = 0; j < nt; ++j) {
                const auto & lista = por_exp_[tanda[j]];
                const size_t m = lista.size();
                if (tmp.size() < m * (size_t) nd) tmp.resize(m * (size_t) nd);
                en_d[j].bloque(ve[j].down, 0, d0, nd, tmp.data(), nd);
                for (size_t i = 0; i < m; ++i) {
                    const float * y = tmp.data() + i * nd;
                    if (hu) std::memcpy(hu->y.data() + (size_t) hu->fila[tanda[j]][i] * E + d0, y, (size_t) nd * sizeof(float));
                    else sumar_experto(sal + (size_t) lista[i].first * E + d0, y, lista[i].second, nd);
                }
            }
        }
    });
}

}  // namespace cece::nucleo
