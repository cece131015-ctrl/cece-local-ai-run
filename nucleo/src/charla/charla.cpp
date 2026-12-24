// nucleo/src/charla/charla.cpp
#include "charla.hpp"
#include "../cocina/prefill/chunk_plan.hpp"

#include "jinja/caps.h"
#include "jinja/lexer.h"
#include "jinja/parser.h"
#include "jinja/runtime.h"
#include "jinja/value.h"
#include "json.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace cece::nucleo {

namespace {
using Reloj = std::chrono::steady_clock;
double seg_desde(Reloj::time_point t) { return std::chrono::duration<double>(Reloj::now() - t).count(); }

// Separa en streaming el razonamiento (<think>…</think>) de la respuesta aunque las etiquetas lleguen partidas.
class Separador {
  public:
    explicit Separador(bool pensando) : pensando_(pensando) {}
    template <typename F> void meter(const std::string & trozo, F && emitir) {
        pend_ += trozo;
        for (;;) {
            const std::string & tag = pensando_ ? fin_ : ini_;
            const size_t p = pend_.find(tag);
            if (p != std::string::npos) {
                if (p > 0) emitir(limpiar(pend_.substr(0, p)), pensando_);
                pend_ = pend_.substr(p + tag.size());
                if (pensando_) quitar_saltos_ = true;
                pensando_ = !pensando_;
                continue;
            }
            size_t guardar = 0;
            for (size_t k = std::min(tag.size() - 1, pend_.size()); k > 0; --k)
                if (pend_.compare(pend_.size() - k, k, tag, 0, k) == 0) {
                    guardar = k;
                    break;
                }
            std::string sale = pend_.substr(0, pend_.size() - guardar);
            pend_ = pend_.substr(pend_.size() - guardar);
            sale = limpiar(sale);
            if (!sale.empty()) emitir(sale, pensando_);
            return;
        }
    }
    template <typename F> void terminar(F && emitir) {
        if (!pend_.empty()) emitir(pend_, pensando_);
        pend_.clear();
    }
    bool pensando() const { return pensando_; }

  private:
    std::string ini_ = "<think>", fin_ = "</think>", pend_;
    bool pensando_, quitar_saltos_ = false;
    std::string limpiar(std::string s) {
        if (!pensando_ && quitar_saltos_) {
            size_t i = 0;
            while (i < s.size() && (s[i] == '\n' || s[i] == '\r' || s[i] == ' ')) ++i;
            s = s.substr(i);
            if (!s.empty()) quitar_saltos_ = false;
        }
        return s;
    }
};

// Cuántos bytes del principio forman caracteres UTF-8 completos (un token puede partir un carácter).
size_t utf8_completo(const std::string & s) {
    size_t i = s.size(), atras = 0;
    while (i > 0 && atras < 4) {
        const unsigned char c = (unsigned char) s[i - 1];
        if ((c & 0xC0) != 0x80) {  // inicio de carácter (o ASCII)
            const size_t largo = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
            return atras + 1 >= largo ? s.size() : i - 1;
        }
        --i;
        ++atras;
    }
    return s.size();
}

std::string fecha_hoy() {
    char b[64];
    const std::time_t t = std::time(nullptr);
    std::strftime(b, sizeof b, "%d %b %Y", std::localtime(&t));
    return b;
}
}  // namespace

struct Charla::Plantilla {
    std::string fuente;
    cece_jinja::program prog;
    bool sistema = true;  // ¿acepta el rol "system"?  (si no, se junta con el primer mensaje, como llama.cpp)
};

Charla::Charla(const fs::path & ruta, const OpcionesCharla & o) {
    m_ = std::make_unique<Modelo>(ruta, o.hilos);
    tok_ = std::make_unique<Tokenizador>(m_->gguf());
    n_ctx_ = std::max(256, std::min(o.contexto, m_->hp().n_ctx_entreno > 0 ? m_->hp().n_ctx_entreno : o.contexto));
    if (o.ram_kv_max > 0) {
        // La caché K/V de este motor va en float: cada token de contexto cuesta esto en todas las capas.
        const Hparams & hp = m_->hp();
        uint64_t por_token = 0;
        for (int il = 0; il < hp.n_capas; ++il) {
            if (hp.recurrente[il]) continue;
            const Capa & c = m_->capa(il);
            if (c.mla && !c.wk_b.vacio()) por_token += (uint64_t) (hp.kv_lora + hp.n_rot);
            else if (c.mla) por_token += (uint64_t) hp.n_cabezas[il] * (hp.hd_k_mla + hp.hd_v_mla);
            else por_token += (uint64_t) hp.n_cabezas_kv[il] * (hp.hd_k + hp.hd_v);
        }
        por_token *= sizeof(float);
        if (por_token > 0 && (uint64_t) n_ctx_ * por_token > o.ram_kv_max) {
            const int cabe = (int) std::max<uint64_t>(2048, o.ram_kv_max / por_token / 1024 * 1024);
            if (cabe < n_ctx_) {
                char b[200];
                std::snprintf(b, sizeof b, "context of %d tokens instead of %d: its memory (%.1f GB) doesn't fit in the free RAM",
                              cabe, n_ctx_, (double) n_ctx_ * (double) por_token / 1e9);
                aviso_contexto_ = b;
                n_ctx_ = cabe;
            }
        }
    }
    trozo_ = o.trozo_prompt;
    espec_ = o.especulativa;
    forzar_borr_ = o.borrador_forzado;
    k_borr_ = std::max(0, std::min(o.borrador, 16));
    if (const char * v = std::getenv("CECE_BORRADOR")) k_borr_ = std::max(0, std::min(16, std::atoi(v)));
    propio_ = o.borrador_propio && m_->sabe_borrador();
    forzar_propio_ = propio_ && o.borrador_propio_forzado;
    if (const char * v = std::getenv("CECE_SIN_BORRADOR_PROPIO"); v && *v && *v != '0') propio_ = false;
    {   // huella del estado guardable: archivo, tamaño, fecha y forma del modelo
        std::error_code ec;
        std::string h = "cece-kv-2|" + ruta.string();
        h += "|" + std::to_string(fs::file_size(ruta, ec)) + "|" + std::to_string((long long) fs::last_write_time(ruta, ec).time_since_epoch().count());
        const Hparams & hp = m_->hp();
        h += "|" + std::to_string(hp.n_capas) + "|" + std::to_string(n_ctx_);
        for (int i = 0; i < hp.n_capas; ++i) h += "|" + std::to_string(hp.n_cabezas_kv[i]) + "," + std::to_string(hp.recurrente[i] ? 1 : 0);
        uint64_t x = 1469598103934665603ull;
        for (unsigned char c : h) x = (x ^ c) * 1099511628211ull;
        char b[24];
        std::snprintf(b, sizeof b, "%016llx", (unsigned long long) x);
        huella_ = b;
    }
    st_ = m_->nuevo_estado(n_ctx_);
    for (bool r : m_->hp().recurrente) recurrente_ |= r;
    bool hay_expertos = false;
    for (int i = 0; i < m_->hp().n_capas; ++i) hay_expertos |= m_->capa(i).moe;
    hay_expertos_ = hay_expertos;
    // 👨‍🍳 Gráficas: primero los pesos densos (se usan en cada token, repartidos entre todas); lo que sobra en la
    // primera, huecos para expertos.
    if (o.gpu != -2) {
        std::string err;
        const std::vector<InfoGpu> todas = listar_gpus_vulkan(&err);
        const char * sw = std::getenv("CECE_GPU_SOFTWARE");
        const bool vale_sw = sw && *sw && *sw != '0';
        std::vector<int> elegidas = o.gpus;
        if (elegidas.empty() && o.gpu >= 0) elegidas.push_back(o.gpu);
        if (elegidas.empty()) {
            int hay_dedicada = 0;
            for (const InfoGpu & g : todas) hay_dedicada += g.discreta;
            for (const InfoGpu & g : todas) {
                if (g.software && !vale_sw) continue;
                if (o.gpu == -3 || g.discreta || (!hay_dedicada && !g.software)) elegidas.push_back(g.indice);
            }
            if (elegidas.empty() && vale_sw)
                for (const InfoGpu & g : todas) if (g.software) { elegidas.push_back(g.indice); break; }
            // Sin dedicadas: solo la mejor integrada (dos integradas no suman nada).
            if (!hay_dedicada && o.gpu != -3 && elegidas.size() > 1) elegidas.resize(1);
        }
        const uint64_t limite = (uint64_t) (o.vram_gb * 1073741824.0);
        for (int idx : elegidas) {
            std::string e2;
            auto c = Cocinero::crear(idx, limite, e2);
            if (c) cocineros_.push_back(std::move(c));
            else if (err.empty()) err = e2;
        }
        if (cocineros_.empty() && (!o.gpus.empty() || o.gpu >= 0)) aviso_gpu_ = err;
        // La que más VRAM tiene, primero (guarda los expertos).
        std::stable_sort(cocineros_.begin(), cocineros_.end(), [](auto & a, auto & b) { return a->limite() > b->limite(); });
        if (!cocineros_.empty()) cocinero_principal_ = cocineros_.front().get();
    }
    // 🧑‍🍳 La cocina de expertos hace falta si hay gráfica (los huecos de la VRAM se llenan desde la RAM) o si los
    // expertos no caben holgados en la RAM.  Si caben, leerlos directamente del archivo es más rápido.
    if (hay_expertos && o.cocina != 0) {
        uint64_t bytes_exp = 0;
        for (const InfoTensor & t : m_->gguf().tensores())
            if (t.nombre.find("_exps.") != std::string::npos) bytes_exp += t.bytes;
        const bool hace_falta = o.cocina == 1 || o.ram_expertos_gb > 0 || cocinero_principal_ ||
                                (double) bytes_exp > 0.5 * (double) ram_libre_bytes();
        if (hace_falta) {
            // 🧮 La caché de expertos nunca se come la RAM que hace falta para lo demás: los pesos densos que se quedan
            // en la RAM (si no van a la gráfica), la K/V (ya reservada, así que ya no cuenta como libre) y un margen
            // para el cálculo y el sistema.  Si no, con modelos más grandes que la RAM el sistema mata el programa.
            uint64_t pedido = (uint64_t) (o.ram_expertos_gb * 1073741824.0);
            {
                uint64_t total = 0;
                for (const InfoTensor & t : m_->gguf().tensores()) total += t.bytes;
                const uint64_t densos = total > bytes_exp ? total - bytes_exp : 0;
                const bool densos_en_gpu = cocinero_principal_ && cocinero_principal_->limite() > densos + densos / 8;
                const uint64_t libre = ram_libre_bytes();
                // Margen medido con un modelo más grande que la RAM: con menos, el sistema empieza a echar de la RAM
                // los pesos densos y hay que volver a leerlos del SSD en cada token (4 veces más lento).
                const uint64_t margen = std::max<uint64_t>(2ull << 30, libre / 4);
                const uint64_t reservado = (densos_en_gpu ? 0 : densos) + margen;
                const uint64_t tope = libre > reservado + (256ull << 20) ? libre - reservado : (256ull << 20);
                // Automático: todos los expertos si caben; si no, toda la RAM que sobra (la copia de los expertos que
                // guarda la caché de archivos se devuelve al sistema, así que esta es la única: cuanto más grande, menos
                // se lee del SSD).
                const uint64_t quiero = pedido ? pedido : bytes_exp + bytes_exp / 32 + (64ull << 20);
                if (quiero > tope) {
                    if (pedido) {
                        char b[240];
                        std::snprintf(b, sizeof b, "expert cache of %.1f GB instead of %.1f: the rest of the free RAM is needed for "
                                                   "the dense weights, the context memory and the computation", tope / 1073741824.0, pedido / 1073741824.0);
                        aviso_memoria_ = b;
                    }
                    pedido = tope;
                } else {
                    pedido = quiero;
                }
            }
            cocina_ = std::make_unique<Cocina>(*m_, pedido);
            m_->usar_fuente(cocina_.get());
            m_->usar_adivino(o.adivino, o.adivino_extra);
        }
    }
    // Perfil de expertos de otras veces: los más usados empiezan a venir a la RAM ya, sin esperar turno: mientras
    // tanto se suben a la gráfica los pesos densos (los dos leen del archivo a la vez).
    perfil_ = o.perfil;
    if (cocina_ && !perfil_.empty()) cocina_->cargar_perfil(perfil_);
    if (o.gpu != -2) {
        if (cocinero_principal_) {
            std::vector<Cocinero *> cs;
            for (auto & c : cocineros_) cs.push_back(c.get());
            uint64_t reserva = 0;
            if (cocina_) {
                int max_k = 0;
                for (int i = 0; i < m_->hp().n_capas; ++i) max_k = std::max(max_k, m_->capa(i).n_usados);
                reserva = std::min<uint64_t>(cocina_->bytes_expertos_modelo(),
                                             std::max<uint64_t>(cocinero_principal_->limite() / 4, (uint64_t) (4 * max_k) * cocina_->bytes_por_experto()));
            }
            vram_densos_ = m_->usar_gpus(cs, reserva);
            if (cocina_) cocina_->usar_gpu(cocinero_principal_, cocinero_principal_->libre(), m_->hilos().n());
        } else if (!o.gpus.empty() || o.gpu >= 0 || !aviso_gpu_.empty()) {
            if (aviso_gpu_.empty()) aviso_gpu_ = "couldn't use the GPU";
        }
    }
    rng_.seed(std::random_device{}());
    if (tok_->bos() >= 0) bos_txt_ = tok_->pieza(tok_->bos(), true);
    const int64_t eos = m_->gguf().entero("tokenizer.ggml.eos_token_id", -1);
    if (eos >= 0) eos_txt_ = tok_->pieza((int32_t) eos, true);
    tok_inicio_ = tok_->id("<think>");
    tok_cierre_ = tok_->id("</think>");
    plantilla_ = std::make_unique<Plantilla>();
    plantilla_->fuente = tok_->plantilla();
    if (plantilla_->fuente.empty()) {
        // Sin plantilla en el GGUF: ChatML, la de Qwen.
        plantilla_->fuente =
            "{% for m in messages %}<|im_start|>{{ m.role }}\n{{ m.content }}<|im_end|>\n{% endfor %}"
            "{% if add_generation_prompt %}<|im_start|>assistant\n{% endif %}";
    }
    cece_jinja::lexer lx;
    plantilla_->prog = cece_jinja::parse_from_tokens(lx.tokenize(plantilla_->fuente));
    try {
        plantilla_->sistema = cece_jinja::caps_get(plantilla_->prog).supports_system_role;
    } catch (...) {
    }
}

Charla::~Charla() {
    if (cocina_ && !perfil_.empty()) cocina_->guardar_perfil(perfil_);
    m_->usar_fuente(nullptr);  // la cocina se destruye antes que el modelo
    cocina_.reset();
    m_->usar_gpus({});
    cocineros_.clear();
}

std::string Charla::descripcion() const {
    std::string s = std::string("own engine · ") + nombre_arq(m_->hp().arq) + " · CPU " + simd_activo() + " · " +
                    std::to_string(m_->hilos().n()) + " threads";
    if (cocinero_principal_) {
        char b[512];
        std::string nombres;
        for (auto & c : cocineros_) nombres += (nombres.empty() ? "" : " + ") + c->gpu().nombre;
        std::snprintf(b, sizeof b, " · %s %s (Vulkan): %.2f GB of dense weights", cocineros_.size() > 1 ? "GPUs" : "GPU",
                      nombres.c_str(), vram_densos_ / 1073741824.0);
        s += b;
        if (cocina_ && cocina_->huecos_gpu() > 0) {
            s += ", " + std::to_string(cocina_->huecos_gpu()) + " experts in VRAM";
            s += " · the active ones take turns";
        }
    }
    if (cocina_)
        s += " · expert cache: " + std::to_string(cocina_->huecos()) + " experts in RAM (" +
             std::to_string((int) (cocina_->huecos() * (double) cocina_->bytes_por_experto() / 1048576.0)) + " MB)" +
             (m_->adivino() ? " + predictor" : "");
    return s;
}

std::string Charla::renderizar(const std::vector<MensajeCharla> & historial, const std::string & sistema,
                               const PensarCharla & pensar, bool generar) const {
    cece_comun_json msgs = cece_comun_json::array();
    std::string sis = sistema;
    if (!pensar.instruccion.empty()) sis = sis.empty() ? pensar.instruccion : sis + "\n\n" + pensar.instruccion;
    if (!sis.empty() && plantilla_->sistema) msgs.push_back({{"role", "system"}, {"content", sis}});
    bool juntar = !sis.empty() && !plantilla_->sistema;
    for (const auto & m : historial) {
        cece_comun_json j = cece_comun_json::object();
        j["role"] = m.rol;
        j["content"] = juntar ? sis + "\n" + m.texto : m.texto;
        juntar = false;
        if (m.rol == "assistant" && !m.razonamiento.empty()) j["reasoning_content"] = m.razonamiento;
        msgs.push_back(j);
    }
    cece_comun_json in = cece_comun_json::object();
    in["messages"] = msgs;
    in["add_generation_prompt"] = generar;
    in["enable_thinking"] = pensar.activo;
    in["thinking"] = pensar.activo;  // DeepSeek V3.1+
    if (!pensar.esfuerzo.empty()) in["reasoning_effort"] = pensar.esfuerzo;
    in["date_string"] = fecha_hoy();
    in["bos_token"] = bos_txt_;
    in["eos_token"] = eos_txt_;
    cece_jinja::context ctx(plantilla_->fuente);
    cece_jinja::global_from_json(ctx, in, false);
    ctx.set_val("bos_token", cece_jinja::mk_val<cece_jinja::value_string>(bos_txt_));
    ctx.set_val("eos_token", cece_jinja::mk_val<cece_jinja::value_string>(eos_txt_));
    cece_jinja::runtime rt(ctx);
    const cece_jinja::value r = rt.execute(plantilla_->prog);
    std::string s = cece_jinja::runtime::gather_string_parts(r)->as_string().str();
    // El tokenizador ya pone el BOS si el modelo lo pide: no repetirlo.
    if (tok_->pone_bos() && !bos_txt_.empty() && s.compare(0, bos_txt_.size(), bos_txt_) == 0) s.erase(0, bos_txt_.size());
    return s;
}

void Charla::hacer_foto() {
    if (!recurrente_) return;
    foto_.n_pos = st_.n_pos;
    foto_.conv = st_.conv;
    foto_.ssm = st_.ssm;
}

// ---------------------------------------------------------------------------------- memoria entre sesiones
// El contexto (tokens, K/V y estado recurrente) se escribe igual en un archivo que en un bloque de la RAM: mientras el
// programa está abierto los chats guardan su contexto en la RAM, y al cerrar ese mismo bloque va al disco.
namespace {
constexpr char kMagiaKV[8] = {'C', 'E', 'C', 'E', 'K', 'V', '0', '2'};
struct Escritor {
    FILE * f = nullptr;                 // a un archivo...
    std::vector<uint8_t> * b = nullptr; // ...o a la RAM (con los dos nulos solo cuenta los bytes)
    size_t n = 0;
    bool ok = true;
    void bytes(const void * p, size_t k) {
        if (!ok || !k) return;
        n += k;
        if (f) { if (std::fwrite(p, 1, k, f) != k) ok = false; }
        else if (b) b->insert(b->end(), (const uint8_t *) p, (const uint8_t *) p + k);
    }
    template <class T> void num(T v) { bytes(&v, sizeof v); }
    void floats(const float * p, size_t k) { num<uint64_t>(k); bytes(p, k * sizeof(float)); }
};
struct Lector {
    FILE * f = nullptr;
    const uint8_t * p = nullptr;  // o de un bloque de la RAM
    size_t tam = 0, pos = 0;
    bool ok = true;
    void bytes(void * d, size_t k) {
        if (!ok || !k) return;
        if (f) { if (std::fread(d, 1, k, f) != k) ok = false; return; }
        if (pos + k > tam) { ok = false; return; }
        std::memcpy(d, p + pos, k);
        pos += k;
    }
    template <class T> T num() { T v{}; bytes(&v, sizeof v); return v; }
    // Lee un vector de floats; `esperado` = su tamaño exacto (0 = vacío) para no fiarse del archivo.
    bool floats(float * d, size_t esperado) {
        const uint64_t k = num<uint64_t>();
        if (!ok || k != esperado) { ok = false; return false; }
        bytes(d, esperado * sizeof(float));
        return ok;
    }
};
}  // namespace

// Tokens del contexto que se pueden guardar (0: nada).  En los modelos con capas recurrentes solo la posición de la foto
// (no se puede "volver atrás").
size_t Charla::tokens_guardables() const {
    size_t n = std::min<size_t>(en_memoria_.size(), (size_t) st_.n_pos);
    if (recurrente_) {
        if (foto_.n_pos <= 0) return 0;
        n = std::min<size_t>(n, (size_t) foto_.n_pos);
        if ((size_t) foto_.n_pos != n) return 0;
    }
    return n;
}

template <class W> void Charla::escribir_estado(W & w, size_t n) const {
    const bool usa_foto = recurrente_;
    w.bytes(kMagiaKV, sizeof kMagiaKV);
    w.template num<uint32_t>((uint32_t) huella_.size());
    w.bytes(huella_.data(), huella_.size());
    w.template num<uint32_t>((uint32_t) n);
    w.bytes(en_memoria_.data(), n * sizeof(int32_t));
    w.template num<uint32_t>((uint32_t) st_.k.size());
    for (size_t il = 0; il < st_.k.size(); ++il) {
        // Solo las filas usadas.
        const size_t fk = (size_t) st_.dk[il], fv = (size_t) st_.dv[il];
        w.floats(st_.k[il].data(), fk * n);
        w.floats(st_.v[il].data(), fv * n);
        const auto & cv = usa_foto ? foto_.conv[il] : st_.conv[il];
        const auto & ss = usa_foto ? foto_.ssm[il] : st_.ssm[il];
        w.floats(cv.data(), cv.size());
        w.floats(ss.data(), ss.size());
    }
    w.bytes("FIN!", 4);
}

bool Charla::guardar_estado(const fs::path & archivo) {
    const size_t n = tokens_guardables();
    if (n == 0) return false;
    std::error_code ec;
    fs::create_directories(archivo.parent_path(), ec);
    const fs::path tmp = archivo.string() + ".tmp";
    FILE * f = std::fopen(tmp.string().c_str(), "wb");
    if (!f) return false;
    Escritor w;
    w.f = f;
    escribir_estado(w, n);
    const bool ok = w.ok && std::fflush(f) == 0;
    std::fclose(f);
    if (!ok) { fs::remove(tmp, ec); return false; }
    fs::rename(tmp, archivo, ec);
    return !ec;
}

bool Charla::guardar_estado(std::vector<uint8_t> & bloque, size_t max_bytes) {
    bloque.clear();
    const size_t n = tokens_guardables();
    if (n == 0) return false;
    Escritor cuenta;  // primero cuánto ocupa: si no cabe en lo permitido, ni se copia
    escribir_estado(cuenta, n);
    if (max_bytes > 0 && cuenta.n > max_bytes) return false;
    bloque.reserve(cuenta.n);
    Escritor w;
    w.b = &bloque;
    escribir_estado(w, n);
    if (!w.ok) { bloque.clear(); return false; }
    return true;
}

template <class R> size_t Charla::leer_estado(R & r) {
    char magia[8];
    r.bytes(magia, sizeof magia);
    if (!r.ok || std::memcmp(magia, kMagiaKV, sizeof magia) != 0) return 0;
    const uint32_t lh = r.template num<uint32_t>();
    if (!r.ok || lh != huella_.size()) return 0;
    std::string h(lh, '\0');
    r.bytes(h.data(), lh);
    if (!r.ok || h != huella_) return 0;   // otro modelo, otro archivo u otro contexto: no sirve
    const uint32_t n = r.template num<uint32_t>();
    if (!r.ok || n == 0 || (int) n >= n_ctx_) return 0;
    std::vector<int32_t> toks(n);
    r.bytes(toks.data(), n * sizeof(int32_t));
    const uint32_t capas = r.template num<uint32_t>();
    if (!r.ok || (int) capas != m_->hp().n_capas) return 0;
    Estado nuevo = m_->nuevo_estado(n_ctx_);   // si algo falla, el estado actual no se toca
    nuevo.reservar((int) n);
    for (uint32_t il = 0; il < capas && r.ok; ++il) {
        const size_t fk = (size_t) nuevo.dk[il], fv = (size_t) nuevo.dv[il];
        r.floats(nuevo.k[il].data(), fk * n);
        r.floats(nuevo.v[il].data(), fv * n);
        r.floats(nuevo.conv[il].data(), nuevo.conv[il].size());
        r.floats(nuevo.ssm[il].data(), nuevo.ssm[il].size());
    }
    char fin[4];
    r.bytes(fin, 4);
    if (!r.ok || std::memcmp(fin, "FIN!", 4) != 0) return 0;
    nuevo.n_pos = (int) n;
    st_ = std::move(nuevo);
    en_memoria_ = std::move(toks);
    foto_ = Foto{};
    if (recurrente_) {
        foto_.n_pos = (int) n;
        foto_.conv = st_.conv;
        foto_.ssm = st_.ssm;
    }
    return n;
}

size_t Charla::cargar_estado(const fs::path & archivo) {
    std::error_code ec;
    if (!fs::exists(archivo, ec)) return 0;
    FILE * f = std::fopen(archivo.string().c_str(), "rb");
    if (!f) return 0;
    Lector r;
    r.f = f;
    const size_t n = leer_estado(r);
    std::fclose(f);
    return n;
}

size_t Charla::cargar_estado(const std::vector<uint8_t> & bloque) {
    Lector r;
    r.p = bloque.data();
    r.tam = bloque.size();
    return leer_estado(r);
}

// ---------------------------------------------------------------------------------- escritura especulativa
// Busca en lo que ya hay en memoria (prompt y respuesta) la última vez que acabó igual que ahora (3 tokens, o 2 si no
// hay) y propone lo que vino después.
// Borrador por n-gramas: se busca el final de lo escrito (4, 3 o 2 tokens) en lo anterior y se propone lo que vino
// después.  Si el final aparece varias veces, se toma lo que vino después más a menudo (no solo la última vez), y se
// sigue token a token mientras la mayoría esté clara.  Así acierta más en textos que se repiten con variaciones.
void Charla::TablaTarea::contar(size_t p, int signo) {
    const int32_t sig = toks[p];
    for (int o = 1; o <= kOrden && (size_t) o <= p; ++o) {
        const uint64_t c = clave(o, toks.data() + (p - (size_t) o));
        if (signo > 0) {
            Sig & e = m[c];
            e.ultimo = sig;
            ++e.total;
            int i = 0;
            while (i < e.k && e.tok[i] != sig) ++i;
            if (i < e.k) { ++e.n[i]; continue; }
            if (e.k < kSig) { e.tok[e.k] = sig; e.n[e.k++] = 1; continue; }
            // Lleno: entra en lugar del que menos ha salido, si ese solo salió una vez (los raros no se guardan).
            int menor = 0;
            for (int j = 1; j < kSig; ++j) if (e.n[j] < e.n[menor]) menor = j;
            if (e.n[menor] <= 1) { e.tok[menor] = sig; e.n[menor] = 1; }
        } else {
            const auto it = m.find(c);
            if (it == m.end()) continue;
            Sig & e = it->second;
            if (e.total) --e.total;
            for (int i = 0; i < e.k; ++i) {
                if (e.tok[i] != sig) continue;
                if (--e.n[i] == 0) { e.tok[i] = e.tok[e.k - 1]; e.n[i] = e.n[e.k - 1]; --e.k; }
                break;
            }
            if (e.total == 0) m.erase(it);
        }
    }
}

void Charla::TablaTarea::seguir(const std::vector<int32_t> & memoria) {
    // Lo común con lo ya contado (lo normal: todo, y solo hay que añadir lo nuevo del final).
    size_t c = std::min(toks.size(), memoria.size());
    if (c && std::memcmp(toks.data(), memoria.data(), c * sizeof(int32_t)) != 0)
        c = (size_t) (std::mismatch(toks.begin(), toks.begin() + (long) c, memoria.begin()).first - toks.begin());
    for (size_t p = toks.size(); p-- > c;) contar(p, -1);
    toks.resize(c);
    if (memoria.size() > c) m.reserve(m.size() + (memoria.size() - c) * 2);
    for (size_t p = c; p < memoria.size(); ++p) {
        toks.push_back(memoria[p]);
        contar(p, +1);
    }
}

std::vector<int32_t> Charla::proponer(int32_t t, int max, std::vector<float> * conf) const {
    std::vector<int32_t> d;
    if (conf) conf->clear();
    const std::vector<int32_t> & h = en_memoria_;   // `t` va al final de la historia aunque aún no esté
    const long n0 = (long) h.size() + 1;
    if (n0 < 2 || max <= 0) return d;
    // en(i): la historia, luego `t` y luego lo ya propuesto
    auto en = [&](long i) -> int32_t {
        if (i < n0 - 1) return h[(size_t) i];
        if (i == n0 - 1) return t;
        return d[(size_t) (i - n0)];
    };
    int32_t ult[TablaTarea::kOrden];
    while ((int) d.size() < max) {
        const long n = n0 + (long) d.size();
        int32_t mejor = -1;
        float seguro = 0.0f;
        // 🎯 De la secuencia más larga a la más corta (4 → 1): lo que más veces ha venido detrás en TODA la tarea.
        for (int largo = TablaTarea::kOrden; largo >= 1 && mejor < 0; --largo) {
            if (n < largo) continue;
            for (int q = 0; q < largo; ++q) ult[q] = en(n - largo + q);
            const TablaTarea::Sig * e = tarea_.buscar(TablaTarea::clave(largo, ult));
            if (!e) continue;
            int b = 0;
            for (int i = 1; i < e->k; ++i)
                if (e->n[i] > e->n[b] || (e->n[i] == e->n[b] && e->tok[i] == e->ultimo)) b = i;  // empate: el más reciente
            if (e->k && 2 * e->n[b] >= e->total) {  // claro: la mitad o más de las veces
                mejor = e->tok[b];
                seguro = (float) (e->n[b] + 1) / (float) (e->total + 2);
            } else if (d.empty() && largo >= 2 && e->ultimo >= 0) {  // al menos uno: lo que vino la última vez
                uint32_t veces = 1;
                for (int i = 0; i < e->k; ++i) if (e->tok[i] == e->ultimo) veces = e->n[i];
                mejor = e->ultimo;
                seguro = (float) (veces + 1) / (float) (e->total + 2);
            }
            // (con 1 solo token de contexto, solo si está claro: si no, casi nunca acierta)
        }
        if (mejor < 0) break;
        d.push_back(mejor);
        if (conf) conf->push_back(seguro);
    }
    return d;
}

void Charla::ver_candidato(int32_t t) {
    if (t < 0 || (size_t) t >= visto_.size() || visto_[(size_t) t]) return;
    visto_[(size_t) t] = 1;
    cand_.insert(std::lower_bound(cand_.begin(), cand_.end(), t), t);
}

const std::vector<int32_t> & Charla::candidatos(int32_t t) {
    if (visto_.empty()) {
        const int V = m_->hp().n_vocab;
        visto_.assign((size_t) V, 0);
        for (int i = 0; i < std::min(V, 8192); ++i) visto_[(size_t) i] = 1;
        cand_.clear();
        for (int i = 0; i < std::min(V, 8192); ++i) cand_.push_back(i);
        cand_hasta_ = 0;
    }
    if (cand_hasta_ > en_memoria_.size()) cand_hasta_ = en_memoria_.size();  // la memoria se recortó: lo visto se queda
    if (en_memoria_.size() - cand_hasta_ > 64) {  // muchos de golpe (un prompt): se marcan y se rehace la lista una vez
        bool nuevos = false;
        for (size_t i = cand_hasta_; i < en_memoria_.size(); ++i) {
            const int32_t x = en_memoria_[i];
            if (x >= 0 && (size_t) x < visto_.size() && !visto_[(size_t) x]) { visto_[(size_t) x] = 1; nuevos = true; }
        }
        if (nuevos) {
            cand_.clear();
            for (size_t i = 0; i < visto_.size(); ++i) if (visto_[i]) cand_.push_back((int32_t) i);
        }
    } else {
        for (size_t i = cand_hasta_; i < en_memoria_.size(); ++i) ver_candidato(en_memoria_[i]);
    }
    cand_hasta_ = en_memoria_.size();
    ver_candidato(t);
    return cand_;
}

// ⚡ Borrador propio: el modelo con menos expertos propone un token tras otro.  Cada uno se queda si sube los tokens
// por tiempo esperados: L propuestos dan de media 1 + a1 + a1·a2 + … tokens (a = lo que acierta su nivel de
// seguridad) y cuestan L borradores más comprobar 1 + L tokens a la vez.  En cuanto proponer otro no compensa, para.
// Cuántos proponer: mientras el siguiente suba los tokens por tiempo esperados.  L propuestos dan de media
// 1 + a1 + a1·a2 + … tokens (a = lo que acierta su nivel de seguridad) y cuestan L borradores más comprobar 1 + L
// tokens a la vez.  Antes de calcular otro se mira si subiría acertando lo de siempre: si no, no se calcula.
void Charla::proponer_propio(int32_t t, int max, std::vector<int32_t> & d, std::vector<float> & conf) {
    d.clear();
    conf.clear();
    Borrador & b = borr_;
    if (max <= 0) return;
    const double c0 = 0.25;  // hasta medirlo: coste de cada token de más al comprobar
    auto coste_comprobar = [&](int L) { return b.coste[L] > 0 ? b.coste[L] : 1.0 + c0 * L; };
    const double cb = b.ms_propio > 0 && b.ms_uno > 0 ? b.ms_propio / b.ms_uno : 0.45;  // un borrador, en tokens solos
    const std::vector<int32_t> & cand = candidatos(t);
    const int p0 = st_.n_pos;
    double suma = 1.0, pot = 1.0, mejor = 0.0;
    int largo = 0;
    int32_t ult = t;
    const auto t0 = Reloj::now();
    int hechos = 0;
    for (int j = 1; j <= max; ++j) {
        if (j > 1 && (suma + pot * b.media_propio) / (j * cb + coste_comprobar(j)) <= mejor * 1.01) break;
        st_.n_pos = p0 + j - 1;
        float pr = 0;
        const int32_t x = m_->borrador(st_, ult, cand, &pr);
        ++hechos;
        d.push_back(x);
        conf.push_back(pr);
        pot *= b.acierto_propio[Borrador::nivel(pr)];
        suma += pot;
        const double rinde = suma / (j * cb + coste_comprobar(j));
        if (rinde > mejor * 1.01) {
            mejor = rinde;
            largo = j;
        }
        ult = x;
    }
    st_.n_pos = p0;
    b.ms_borradores = seg_desde(t0) * 1000.0;
    const double ms = b.ms_borradores / std::max(1, hechos);
    b.ms_propio = b.ms_propio > 0 ? 0.8 * b.ms_propio + 0.2 * ms : ms;
    d.resize((size_t) std::max(1, largo));
    conf.resize(d.size());
}

// Una ronda de comprobación termina (todo lo propuesto aceptado, o un fallo): si la propuso el borrador propio, lo
// que costó de verdad (borradores + comprobar) entre los tokens que dio.
void Charla::cerrar_ronda() {
    Borrador & b = borr_;
    if (b.ronda_propia && b.servidos > 0) {
        const double x = b.ms_ronda / b.servidos;
        b.ms_por_token_propio = b.ms_por_token_propio > 0 ? 0.8 * b.ms_por_token_propio + 0.2 * x : x;
    }
    b.ronda_propia = false;
    b.servidos = 0;
    b.ms_ronda = 0;
}

// Lo propuesto que aún no se ha confirmado se deshace: la posición vuelve atrás y, en los modelos con capas
// recurrentes, su estado vuelve a ser el de tras el último token aceptado (el real + los aceptados).
void Charla::cerrar_borrador() {
    cerrar_ronda();
    Borrador & b = borr_;
    if (!b.toks.empty()) {
        st_.n_pos -= (int) b.toks.size();
        if (recurrente_) m_->volver_atras(st_, 1 + (int) b.fila);
    }
    b.soltar();
}

void Charla::avanzar(int32_t t, std::vector<float> & lg, ResultadoCharla & r) {
    const int V = m_->hp().n_vocab;
    Borrador & b = borr_;
    if (!b.toks.empty()) {
        if (b.toks.front() == t) {   // acierto: su K/V y los logits de después ya están calculados
            ++r.aceptados;
            ++b.servidos;
            b.aprender(b.conf[b.fila], true, b.propio[b.fila]);
            lg.assign(b.lg.begin() + (long) (b.fila * V), b.lg.begin() + (long) ((b.fila + 1) * V));
            ++b.fila;  // sin borrar del principio (movería todas las filas que quedan)
            b.toks.erase(b.toks.begin());
            en_memoria_.push_back(t);
            if (b.toks.empty()) {
                cerrar_ronda();
                b.soltar();
            }
            return;
        }
        // Fallo: se vuelve a la posición de antes del borrador (la caché que sobra se sobrescribe; las capas
        // recurrentes, a su estado tras el último token aceptado).
        b.aprender(b.conf[b.fila], false, b.propio[b.fila]);
        cerrar_borrador();
    }
    std::vector<int32_t> d;
    std::vector<float> conf;
    double rinde_ngram = 1.0;  // tokens por tiempo que se esperan de lo que propongan los n-gramas (1: nada)
    if (espec_ && k_borr_ > 0) {
        // ⚡ Cuántos proponer: los que más tokens den por tiempo.  Cada token propuesto acierta según lo seguro que sea
        // (aprendido de los aciertos de antes, por niveles); L propuestos dan de media 1 + a1 + a1·a2 + … tokens y
        // cuestan lo medido para 1 + L tokens a la vez (en un MoE cada uno trae sus expertos).  Si ni uno compensa,
        // no se propone nada; aun así, cada 16 tokens se prueba con uno para seguir aprendiendo.
        tarea_.seguir(en_memoria_);  // (lo normal: solo los tokens nuevos)
        d = proponer(t, std::min(k_borr_, n_ctx_ - 2 - st_.n_pos), &conf);
        if (proponedor_ && d.size() < 3) {  // 📖 lo que dice el diccionario de fuera, si propone más
            std::vector<int32_t> e = proponedor_(en_memoria_, t, std::min(k_borr_, n_ctx_ - 2 - st_.n_pos));
            if (e.size() > d.size()) {
                d = std::move(e);
                conf.assign(d.size(), 0.6f);
            }
        }
        const double c0 = m_->hp().n_expertos > 1 ? 0.25 : 0.1;  // hasta medirlo: coste de cada token de más
        int largo = 0;
        double mejor = 1.0, suma = 1.0, pot = 1.0;
        for (int L = 1; L <= (int) d.size(); ++L) {
            pot *= b.acierto[Borrador::nivel(conf[L - 1])];
            suma += pot;
            const double coste = b.coste[L] > 0 ? b.coste[L] : 1.0 + c0 * L;
            const double rinde = suma / coste;
            if (rinde > mejor * 1.01) { mejor = rinde; largo = L; }
        }
        if (largo == 0 && !d.empty() && ++b.sin_probar >= 16) largo = 1;
        if (largo > 0) b.sin_probar = 0;
        rinde_ngram = largo > 0 ? mejor : 1.0;
        if (forzar_borr_) {  // pruebas: siempre algo que comprobar (lo último escrito si no hay nada mejor)
            const int k = std::min(k_borr_, n_ctx_ - 2 - st_.n_pos);
            for (size_t i = en_memoria_.size(); (int) d.size() < k && i-- > 0;) {
                d.push_back(en_memoria_[i]);
                conf.push_back(0.5f);
            }
            largo = (int) d.size();
        }
        d.resize((size_t) largo);
        conf.resize((size_t) largo);
    }
    // ⚡ Borrador propio: se usa si lo que de verdad le cuesta cada token (borradores + comprobar, entre los tokens que
    // dio, medido) es menos que la otra opción (lo que propongan los n-gramas, o un token solo).  Hasta medirlo se
    // supone que sí; si deja de compensar se deja, y cada 32 tokens se prueba otra vez (el texto cambia).  (Sin saber lo
    // que tarda un token solo no se puede comparar: el primero, y uno de cada 64, van solos.)
    bool de_propio = false;
    const bool medir_uno = !forzar_propio_ && (b.ms_uno <= 0 || ++b.sin_medir_uno >= 64);
    const int max_propio = std::min(k_borr_, n_ctx_ - 2 - st_.n_pos);
    if (espec_ && k_borr_ > 0 && propio_ && !forzar_borr_ && !medir_uno && max_propio > 0) {
        const double ms_otro = b.ms_uno / rinde_ngram;
        const double ms_propio = b.ms_por_token_propio > 0 ? b.ms_por_token_propio : 0.8 * b.ms_uno;
        bool usar = forzar_propio_ || ms_propio < ms_otro * 0.97;
        if (usar) b.sin_probar_propio = 0;
        else if (++b.sin_probar_propio >= 32) usar = true, b.sin_probar_propio = 0;
        if (usar) {
            proponer_propio(t, max_propio, d, conf);
            de_propio = !d.empty();
        }
    }
    if (d.empty()) {
        const auto t0 = Reloj::now();
        m_->evaluar(st_, &t, 1, lg, false);
        const double ms = seg_desde(t0) * 1000.0;
        b.ms_uno = b.ms_uno > 0 ? 0.8 * b.ms_uno + 0.2 * ms : ms;
        b.sin_medir_uno = 0;
        en_memoria_.push_back(t);
        return;
    }
    std::vector<int32_t> lote;
    lote.push_back(t);
    lote.insert(lote.end(), d.begin(), d.end());
    std::vector<float> todo;
    const auto t0 = Reloj::now();
    st_.deshacer.activo = recurrente_;  // capas recurrentes: apuntar para poder volver atrás
    m_->evaluar(st_, lote.data(), (int) lote.size(), todo, true);
    st_.deshacer.activo = false;
    const double ms_comprobar = seg_desde(t0) * 1000.0;
    b.ronda_propia = de_propio;
    b.ms_ronda = ms_comprobar + (de_propio ? b.ms_borradores : 0.0);
    b.servidos = 1;
    if (b.ms_uno > 0) {  // coste de comprobar 1 + L tokens, en tokens solos
        const double c = std::max(1.0, ms_comprobar / b.ms_uno);
        double & m = b.coste[d.size()];
        m = m > 0 ? 0.8 * m + 0.2 * c : c;
    }
    lg.assign(todo.begin(), todo.begin() + V);
    b.toks = d;
    b.conf = conf;
    b.propio.assign(d.size(), de_propio ? 1 : 0);
    b.lg.assign(todo.begin() + V, todo.end());
    b.fila = 0;
    r.propuestos += (int) d.size();
    en_memoria_.push_back(t);
}

int Charla::preparar_memoria(const std::vector<int32_t> & prompt) {
    size_t comun = 0;
    while (comun < prompt.size() && comun < en_memoria_.size() && prompt[comun] == en_memoria_[comun]) ++comun;
    if (comun == prompt.size() && comun > 0) --comun;  // al menos un token que calcular (para tener logits)
    if (!recurrente_) {
        st_.n_pos = (int) comun;
        en_memoria_.resize(comun);
        return (int) comun;
    }
    // Recurrente: solo se puede seguir desde el final (si coincide todo) o desde la foto.
    if (comun == en_memoria_.size()) return (int) comun;
    if (foto_.n_pos > 0 && (size_t) foto_.n_pos <= comun) {
        st_.n_pos = foto_.n_pos;
        st_.conv = foto_.conv;
        st_.ssm = foto_.ssm;
        en_memoria_.resize((size_t) foto_.n_pos);
        return foto_.n_pos;
    }
    st_ = m_->nuevo_estado(n_ctx_);
    en_memoria_.clear();
    foto_.n_pos = -1;
    return 0;
}

// Tokens escritos que miran las penalizaciones (repetición y presence_penalty), como penalty_last_n en llama.cpp.
static constexpr size_t kVentanaRepeticion = 256;

int Charla::muestrear(std::vector<float> & lg, const std::vector<int32_t> & recientes) {
    const MuestreoCharla & s = muestreo;
    const int V = (int) lg.size();
    if (s.repeticion != 1.0f || s.presencia != 0.0f) {
        // Una vez por token distinto (como llama.cpp), aunque se repita en la ventana.
        std::vector<int32_t> u(recientes.begin(), recientes.end());
        std::sort(u.begin(), u.end());
        u.erase(std::unique(u.begin(), u.end()), u.end());
        for (int32_t t : u) {
            if (t < 0 || t >= V) continue;
            if (s.repeticion != 1.0f) lg[t] = lg[t] > 0 ? lg[t] / s.repeticion : lg[t] * s.repeticion;
            lg[t] -= s.presencia;
        }
    }
    if (s.temp <= 0.0f) return (int) (std::max_element(lg.begin(), lg.end()) - lg.begin());
    int k = s.top_k > 0 ? std::min(s.top_k, V) : V;
    std::vector<int> idx;
    if (k < V) {
        // Los k mayores de una pasada (montículo pequeño): no se ordena el vocabulario entero en cada token.
        std::vector<std::pair<float, int>> top;
        top.reserve((size_t) k + 1);
        auto menor = [](const std::pair<float, int> & a, const std::pair<float, int> & b) { return a.first > b.first; };
        for (int i = 0; i < V; ++i) {
            const float v = lg[i];
            if ((int) top.size() < k) {
                top.push_back({v, i});
                if ((int) top.size() == k) std::make_heap(top.begin(), top.end(), menor);
            } else if (v > top.front().first) {
                std::pop_heap(top.begin(), top.end(), menor);
                top.back() = {v, i};
                std::push_heap(top.begin(), top.end(), menor);
            }
        }
        std::sort(top.begin(), top.end(), [](const std::pair<float, int> & a, const std::pair<float, int> & b) {
            return a.first != b.first ? a.first > b.first : a.second < b.second;
        });
        idx.resize((size_t) k);
        for (int i = 0; i < k; ++i) idx[i] = top[i].second;
    } else {
        idx.resize((size_t) V);
        for (int i = 0; i < V; ++i) idx[i] = i;
        std::partial_sort(idx.begin(), idx.begin() + k, idx.end(), [&](int a, int b) { return lg[a] > lg[b]; });
    }
    std::vector<double> p((size_t) k);
    const double m = lg[idx[0]];
    double suma = 0;
    for (int i = 0; i < k; ++i) suma += p[i] = std::exp((lg[idx[i]] - m) / s.temp);
    for (auto & x : p) x /= suma;
    // min_p y top_p
    int corte = k;
    for (int i = 1; i < k; ++i)
        if (p[i] < s.min_p * p[0]) { corte = i; break; }
    double acum = 0;
    for (int i = 0; i < corte; ++i) {
        acum += p[i];
        if (acum >= s.top_p) { corte = i + 1; break; }
    }
    std::discrete_distribution<int> d(p.begin(), p.begin() + corte);
    return idx[d(rng_)];
}

ResultadoCharla Charla::responder(const std::vector<MensajeCharla> & historial, const std::string & sistema,
                                  const PensarCharla & pensar, int max_tokens, int & olvidados,
                                  const std::function<bool(const std::string &, bool)> & salida) {
    ResultadoCharla r;
    if (muestreo.semilla != 0xFFFFFFFFu) rng_.seed(muestreo.semilla);
    // Prompt: si no cabe, se olvidan los mensajes más antiguos (de dos en dos: pregunta y respuesta).
    std::vector<int32_t> prompt;
    for (;;) {
        if (olvidados < 0) olvidados = 0;
        std::vector<MensajeCharla> h(historial.begin() + std::min<size_t>((size_t) olvidados, historial.size()), historial.end());
        try {
            prompt = tok_->tokenizar(renderizar(h, sistema, pensar), true);
        } catch (const std::exception & e) {
            r.error = std::string("model template: ") + e.what();
            return r;
        }
        int reserva = std::max(256, max_tokens > 0 ? max_tokens : n_ctx_ / 4);
        // Sitio para pensar: el presupuesto entero y algo para responder (como mucho la mitad del contexto; sin
        // presupuesto, la mitad).  Así los mensajes viejos se olvidan antes y el razonamiento no se queda sin sitio.
        if (pensar.activo && max_tokens <= 0 && tok_cierre_ >= 0)  // (solo los modelos que razonan)
            reserva = std::max(reserva, pensar.presupuesto > 0 ? std::min(pensar.presupuesto + 1024, n_ctx_ / 2) : n_ctx_ / 2);
        if ((int) prompt.size() + reserva <= n_ctx_ || h.size() <= 1) break;
        olvidados += 2;
    }
    r.olvidados = olvidados;
    if ((int) prompt.size() >= n_ctx_) {
        r.error = "the message doesn't fit in the context";
        return r;
    }
    // Lectura del prompt (lo que no estaba ya en memoria).
    const int reutil = preparar_memoria(prompt);
    r.reutilizados = reutil;
    std::vector<float> lg;
    auto t0 = Reloj::now();
    size_t i = (size_t) reutil;
    r.lector_externo = leer_con_lector(prompt, i);
    for (const int64_t n : trozos_prompt((int64_t) (prompt.size() - i))) {
        m_->evaluar(st_, prompt.data() + i, (int) n, lg, false);
        en_memoria_.insert(en_memoria_.end(), prompt.begin() + (long) i, prompt.begin() + (long) (i + n));
        i += (size_t) n;
    }
    r.leidos = (int) prompt.size() - reutil;
    const double ts = seg_desde(t0);
    r.lectura_tok_s = r.leidos > 0 && ts > 0 ? r.leidos / ts : 0;
    hacer_foto();

    // ¿El prompt ya deja abierto el razonamiento?  (Qwen3.5, DeepSeek R1/V3.1 thinking…)
    const std::string cola = tok_->texto(std::vector<int32_t>(prompt.end() - std::min<long>(8, (long) prompt.size()), prompt.end()), true);
    const size_t pi = cola.rfind("<think>"), pc = cola.rfind("</think>");
    const bool abierto = pi != std::string::npos && (pc == std::string::npos || pc < pi);
    Separador sep(abierto);
    std::vector<int32_t> forzados, recientes;
    std::string utf8_pend;
    const std::vector<int32_t> cierre = tok_->tokenizar("\n</think>\n\n", true, false);
    const std::vector<int32_t> repaso = pensar.texto_repaso.empty() ? std::vector<int32_t>{} : tok_->tokenizar(pensar.texto_repaso, true, false);
    int repasos_quedan = pensar.repasos;
    generados_.clear();
    borr_.soltar();  // lo aprendido (aciertos y costes) se queda
    bool seguir = true;
    auto emitir = [&](const std::string & s, bool razon) {
        if (s.empty()) return;
        (razon ? r.razonamiento : r.texto) += s;
        if (seguir && !salida(s, razon)) seguir = false;
    };
    t0 = Reloj::now();
    const int limite = max_tokens > 0 ? max_tokens : n_ctx_;
    // 💭 Sin presupuesto se piensa todo lo que haga falta; solo si el contexto se va a acabar se cierra el razonamiento
    // para que quepa la respuesta (si no, se cortaría a medias y sin responder).
    const int sitio_respuesta = std::max(256, n_ctx_ / 8);
    bool acabo = false;  // (el modelo dio la respuesta por terminada)
    while (r.tokens < limite && st_.n_pos < n_ctx_ - 1) {
        int32_t t;
        if (!forzados.empty()) {
            t = forzados.front();
            forzados.erase(forzados.begin());
        } else {
            t = muestrear(lg, recientes);
            if (sep.pensando()) {
                ++r.tokens_razon;
                const bool sin_sitio = n_ctx_ - st_.n_pos <= sitio_respuesta;
                // xmax: en vez de cerrar el razonamiento, repasarlo (si queda sitio para el repaso y la respuesta).
                if (t == tok_cierre_ && repasos_quedan > 0 && !repaso.empty() &&
                    n_ctx_ - st_.n_pos > sitio_respuesta + (int) repaso.size() + 256) {
                    --repasos_quedan;
                    ++r.repasos;
                    forzados = repaso;
                    t = forzados.front();
                    forzados.erase(forzados.begin());
                } else if (t != tok_cierre_ && ((pensar.presupuesto >= 0 && r.tokens_razon >= pensar.presupuesto) || sin_sitio)) {
                    if (pensar.presupuesto >= 0 && r.tokens_razon >= pensar.presupuesto) r.razon_recortada = true;
                    else r.razon_sin_sitio = true;
                    forzados = cierre;
                    t = forzados.front();
                    forzados.erase(forzados.begin());
                }
            }
            if (tok_->es_fin(t) && !muestreo.ignorar_fin) { acabo = true; break; }
        }
        ++r.tokens;
        r.huella = (r.huella ^ (uint64_t) (uint32_t) t) * 1099511628211ull;
        generados_.push_back(t);
        recientes.push_back(t);
        if (recientes.size() > kVentanaRepeticion) recientes.erase(recientes.begin());
        utf8_pend += tok_->pieza(t, t == tok_inicio_ || t == tok_cierre_);
        const size_t listo = utf8_completo(utf8_pend);
        if (listo > 0) {
            sep.meter(utf8_pend.substr(0, listo), emitir);
            utf8_pend.erase(0, listo);
        }
        if (!seguir) {
            r.parada = true;
            break;
        }
        avanzar(t, lg, r);
    }
    r.cortada = !acabo && !r.parada && st_.n_pos >= n_ctx_ - 1 && r.tokens < limite;
    cerrar_borrador();  // lo propuesto que quedó sin confirmar no cuenta (ni en la caché ni en el estado recurrente)
    if (!utf8_pend.empty()) sep.meter(utf8_pend, emitir);
    sep.terminar(emitir);
    r.segundos = seg_desde(t0);
    r.tok_s = r.segundos > 0 ? r.tokens / r.segundos : 0;
    return r;
}

// 🪨 Trozos en que se lee el prompt (prefill::one_card_chunks): iguales y en la rejilla de 256 tokens, los
// menos posibles.  Si los expertos no caben en la RAM y vienen del disco, los trozos son más grandes: cada trozo
// vuelve a traer casi todos los expertos, así se traen menos veces.  El tope también mira la memoria que piden.
std::vector<int64_t> Charla::trozos_prompt(int64_t tokens) const {
    int64_t cap = 512;
    if (cocina_ && (uint64_t) cocina_->huecos() * cocina_->bytes_por_experto() < cocina_->bytes_expertos_modelo()) {
        // gate/up/activación de un trozo: tokens * expertos por token * 3 * ancho (floats); como mucho ~512 MB
        const Hparams & h = m_->hp();
        int64_t k = 1;
        for (int c : h.n_exp_usados) k = std::max<int64_t>(k, c);
        const int64_t f = std::max<int64_t>(1, h.n_ff_exp);
        const int64_t por_token = k * 3 * f * 4;
        cap = std::max<int64_t>(512, std::min<int64_t>(2048, (512ll << 20) / std::max<int64_t>(1, por_token) / 256 * 256));
    }
    if (trozo_ > 0) cap = std::max<int64_t>(16, trozo_);
    if (const char * v = std::getenv("CECE_TROZO_PROMPT")) cap = std::max<int64_t>(16, std::atoll(v));
    const auto [trozo, cabeza] = cece::prefill::one_card_chunks(tokens, cap, false, 0);
    return cece::prefill::chunk_list(tokens, trozo, cabeza);
}

// 🔀 Motor mixto: si hay lector de fuera y compensa, lee el prompt hasta el penúltimo token; el último lo calcula este
// motor para tener sus logits (y escribir desde ahí).  `i` avanza hasta donde quedó leído.  Con capas recurrentes el
// lector deja también su estado en esa posición (solo lo hace ik_llama.cpp; el programa no da otro lector en ese caso).
bool Charla::leer_con_lector(const std::vector<int32_t> & prompt, size_t & i) {
    if (!lector_ || prompt.size() < 2) return false;
    const int desde = (int) i, hasta = (int) prompt.size() - 1;
    if (hasta - desde < lector_minimo_) return false;
    if (!lector_(prompt, desde, hasta, st_)) return false;
    en_memoria_.resize((size_t) desde);
    en_memoria_.insert(en_memoria_.end(), prompt.begin() + desde, prompt.begin() + hasta);
    st_.n_pos = hasta;
    i = (size_t) hasta;
    return true;
}

ResultadoCharla Charla::medir(int n_prompt, int n_gen) {
    ResultadoCharla r;
    st_ = m_->nuevo_estado(n_ctx_);
    en_memoria_.clear();
    foto_.n_pos = -1;
    std::vector<int32_t> p((size_t) n_prompt);
    for (int i = 0; i < n_prompt; ++i) p[i] = 100 + (i * 7919) % std::max(1, tok_->n_vocab() - 200);
    std::vector<float> lg;
    auto t0 = Reloj::now();
    size_t i_lector = 0;
    r.lector_externo = leer_con_lector(p, i_lector);
    int i0 = (int) i_lector;
    for (const int64_t n : trozos_prompt(n_prompt - i0)) {
        m_->evaluar(st_, p.data() + i0, (int) n, lg, false);
        i0 += (int) n;
    }
    const double tl = seg_desde(t0);
    r.leidos = n_prompt;
    r.lectura_tok_s = tl > 0 ? n_prompt / tl : 0;
    en_memoria_ = p;
    borr_.soltar();  // lo aprendido (aciertos y costes) se queda
    generados_.clear();
    t0 = Reloj::now();
    for (int i = 0; i < n_gen && st_.n_pos < n_ctx_ - 1; ++i) {
        int32_t t = (int32_t) (std::max_element(lg.begin(), lg.end()) - lg.begin());
        generados_.push_back(t);
        avanzar(t, lg, r);
        ++r.tokens;
        r.huella = (r.huella ^ (uint64_t) (uint32_t) t) * 1099511628211ull;
    }
    cerrar_borrador();
    r.segundos = seg_desde(t0);
    r.tok_s = r.segundos > 0 ? r.tokens / r.segundos : 0;
    return r;
}


// ------------------------------------------------------------------ 🚦 lote continuo
struct LoteCharla::Pedido {
    TrabajoLote * t = nullptr;
    ResultadoCharla r;
    bool hecho = false;
};

struct LoteCharla::Hueco {
    Estado st;
    std::vector<int32_t> en_memoria;  // lo que ya está en su memoria K/V, en orden
    uint64_t conv = 0, uso = 0;
    Pedido * p = nullptr;
    // lectura del prompt
    std::vector<int32_t> prompt;
    size_t leido = 0;
    Reloj::time_point t_lectura, t_escritura;
    // escritura
    bool escribiendo = false;
    std::vector<float> lg;
    std::unique_ptr<Separador> sep;
    std::vector<int32_t> forzados, recientes, cierre;
    std::string utf8_pend;
    bool seguir = true;
    int limite = 0;
};

LoteCharla::LoteCharla(Charla & ch, int huecos, int contexto_hueco) : ch_(ch), ctx_hueco_(std::max(256, contexto_hueco)) {
    for (int i = 0; i < std::max(1, huecos); ++i) {
        auto h = std::make_unique<Hueco>();
        huecos_.push_back(std::move(h));
    }
    est_.huecos = (int) huecos_.size();
    hilo_ = std::thread([this] { bucle(); });
}

LoteCharla::~LoteCharla() {
    {
        std::lock_guard<std::mutex> l(mu_);
        salir_ = true;
    }
    cv_.notify_all();
    if (hilo_.joinable()) hilo_.join();
}

ResultadoCharla LoteCharla::atender(TrabajoLote & t) {
    Pedido p;
    p.t = &t;
    {
        std::lock_guard<std::mutex> l(mu_);
        cola_.push_back(&p);
    }
    cv_.notify_all();
    std::unique_lock<std::mutex> l(mu_);
    cv_hecho_.wait(l, [&] { return p.hecho; });
    return p.r;
}

EstadisticasLote LoteCharla::estadisticas() {
    std::lock_guard<std::mutex> l(mu_);
    EstadisticasLote e = est_;
    e.activos = 0;
    for (const auto & h : huecos_) e.activos += h->p != nullptr;
    e.esperando = (int) cola_.size();
    return e;
}

// Pone un pedido en un hueco: el prompt, y lo que ya estaba en su memoria se reutiliza.
bool LoteCharla::admitir(Hueco & h, Pedido * p) {
    TrabajoLote & t = *p->t;
    std::vector<int32_t> prompt;
    try {
        prompt = ch_.tok_->tokenizar(ch_.renderizar(t.historial, t.sistema, t.pensar), true);
    } catch (const std::exception & e) {
        p->r.error = std::string("model template: ") + e.what();
        return false;
    }
    const int reserva = std::max(64, t.max_tokens > 0 ? std::min(t.max_tokens, ctx_hueco_ / 2) : ctx_hueco_ / 4);
    if ((int) prompt.size() + reserva > ctx_hueco_) {
        p->r.error = "the message doesn't fit in the context of each conversation in the batch (" + std::to_string(ctx_hueco_) +
                     " tokens; raise --context or lower --parallel)";
        return false;
    }
    if (h.st.n_ctx != ctx_hueco_) h.st = ch_.m_->nuevo_estado(ctx_hueco_), h.en_memoria.clear();
    size_t comun = 0;
    while (comun < prompt.size() && comun < h.en_memoria.size() && prompt[comun] == h.en_memoria[comun]) ++comun;
    if (comun == prompt.size() && comun > 0) --comun;  // al menos un token que calcular (para tener logits)
    if (ch_.recurrente_ && comun < h.en_memoria.size()) {  // un estado recurrente no se puede recortar: desde cero
        h.st = ch_.m_->nuevo_estado(ctx_hueco_);
        comun = 0;
    }
    // 🔗 Prefijo compartido: si otra conversación ya tiene leído un principio más largo igual (p. ej. las mismas
    // instrucciones de sistema de un agente), se copia su memoria K/V en vez de leerlo otra vez.  (Con capas recurrentes
    // no: su estado no se puede partir por posiciones.)
    if (!ch_.recurrente_) {
        Hueco * mejor = nullptr;
        size_t largo = comun;
        for (auto & o : huecos_) {
            if (o.get() == &h || o->en_memoria.empty() || o->st.n_ctx == 0) continue;
            size_t c = 0;
            const size_t lim = std::min({prompt.size() - 1, o->en_memoria.size(), (size_t) o->st.n_pos});
            while (c < lim && prompt[c] == o->en_memoria[c]) ++c;
            if (c > largo) { largo = c; mejor = o.get(); }
        }
        if (mejor && largo >= comun + 32) {
            h.st.reservar((int) largo);
            for (size_t il = 0; il < h.st.k.size(); ++il) {
                if (h.st.dk[il]) std::memcpy(h.st.k[il].data() + comun * (size_t) h.st.dk[il], mejor->st.k[il].data() + comun * (size_t) h.st.dk[il],
                                             (largo - comun) * (size_t) h.st.dk[il] * sizeof(float));
                if (h.st.dv[il]) std::memcpy(h.st.v[il].data() + comun * (size_t) h.st.dv[il], mejor->st.v[il].data() + comun * (size_t) h.st.dv[il],
                                             (largo - comun) * (size_t) h.st.dv[il] * sizeof(float));
            }
            h.en_memoria.resize(comun);
            h.en_memoria.insert(h.en_memoria.end(), prompt.begin() + (long) comun, prompt.begin() + (long) largo);
            est_.compartidos += largo - comun;
            comun = largo;
        }
    }
    h.st.n_pos = (int) comun;
    h.en_memoria.resize(comun);
    h.p = p;
    h.conv = t.conversacion;
    h.uso = ++reloj_;
    h.prompt = std::move(prompt);
    h.leido = comun;
    h.escribiendo = false;
    h.seguir = true;
    h.forzados.clear();
    h.recientes.clear();
    h.utf8_pend.clear();
    p->r.reutilizados = (int) comun;
    est_.reutilizados += comun;
    h.t_lectura = Reloj::now();
    return true;
}

// Lee un trozo del prompt del hueco (los trozos grandes van por la lectura en lote del motor).  Cuando termina, deja
// listos los logits del último token y empieza a escribir.
void LoteCharla::leer_trozo(Hueco & h) {
    const int64_t queda = (int64_t) (h.prompt.size() - h.leido);
    int64_t n = std::min<int64_t>(queda, std::max<int64_t>(64, ch_.trozos_prompt(queda).empty() ? 512 : ch_.trozos_prompt(queda).front()));
    // ⏱ Si otras están escribiendo, trozos que tarden como mucho ~2 pasos de escritura: así su streaming no se para
    // mientras se lee un prompt largo (y la lectura sigue en lotes de al menos 32 tokens).
    bool otros = false;
    for (auto & o : huecos_) otros = otros || (o.get() != &h && o->p && o->escribiendo);
    // (Con lector de fuera, trozos de al menos 128: con menos, sus núcleos de lectura en lote apenas ganan.)
    if (otros && ms_tok_lectura_ > 0 && ms_paso_ > 0)
        n = std::min<int64_t>(n, std::clamp<int64_t>((int64_t) (2.0 * ms_paso_ / ms_tok_lectura_), ch_.lector_ ? 128 : 32, 512));
    const auto t0 = Reloj::now();
    // 🔀 Como en Charla: si hay lector de fuera (ik_llama.cpp), lee él hasta el penúltimo token del prompt y el último
    // lo calcula el motor propio (sus logits son los que escriben).  Los huecos se leen por orden de llegada, así que
    // la caché del lector sigue al mismo hueco de trozo en trozo y no relee nada.
    const size_t fin_lector = h.prompt.size() - 1;
    bool de_fuera = false;
    if (ch_.lector_ && h.leido < fin_lector && (int64_t) (fin_lector - h.leido) >= ch_.lector_minimo_) {
        const int desde = (int) h.leido, hasta = (int) std::min<size_t>(fin_lector, h.leido + (size_t) std::max<int64_t>(n, ch_.lector_minimo_));
        if (ch_.lector_(h.prompt, desde, hasta, h.st)) {
            h.st.n_pos = hasta;
            n = hasta - desde;
            de_fuera = true;
        }
    }
    if (!de_fuera) {
        if (ch_.lector_ && h.leido < fin_lector && h.leido + (size_t) n > fin_lector) n = (int64_t) (fin_lector - h.leido);  // (el último, aparte)
        ch_.m_->evaluar(h.st, h.prompt.data() + h.leido, (int) n, h.lg, false);
    }
    const double ms = std::chrono::duration<double, std::milli>(Reloj::now() - t0).count();
    // (el último token solo, para los logits, no cuenta: diría que leer es tan lento como escribir)
    if (n >= 16) ms_tok_lectura_ = ms_tok_lectura_ > 0 ? 0.7 * ms_tok_lectura_ + 0.3 * ms / (double) n : ms / (double) n;
    h.en_memoria.insert(h.en_memoria.end(), h.prompt.begin() + (long) h.leido, h.prompt.begin() + (long) (h.leido + (size_t) n));
    h.leido += (size_t) n;
    if (h.leido < h.prompt.size()) return;
    Pedido & p = *h.p;
    p.r.leidos = (int) h.prompt.size() - p.r.reutilizados;
    est_.tokens_leidos += (uint64_t) p.r.leidos;
    const double ts = std::chrono::duration<double>(Reloj::now() - h.t_lectura).count();
    p.r.lectura_tok_s = p.r.leidos > 0 && ts > 0 ? p.r.leidos / ts : 0;
    const std::string cola = ch_.tok_->texto(std::vector<int32_t>(h.prompt.end() - std::min<long>(8, (long) h.prompt.size()), h.prompt.end()), true);
    const size_t pi = cola.rfind("<think>"), pc = cola.rfind("</think>");
    h.sep = std::make_unique<Separador>(pi != std::string::npos && (pc == std::string::npos || pc < pi));
    h.cierre = ch_.tok_->tokenizar("\n</think>\n\n", true, false);
    h.limite = h.p->t->max_tokens > 0 ? h.p->t->max_tokens : ctx_hueco_;
    h.escribiendo = true;
    h.t_escritura = Reloj::now();
}

void LoteCharla::terminar(Hueco & h) {
    Pedido & p = *h.p;
    auto emitir = [&](const std::string & s, bool razon) {
        if (s.empty()) return;
        (razon ? p.r.razonamiento : p.r.texto) += s;
        if (h.seguir && !p.t->salida(s, razon)) h.seguir = false;
    };
    if (h.sep) {
        if (!h.utf8_pend.empty()) h.sep->meter(h.utf8_pend, emitir);
        h.sep->terminar(emitir);
    }
    p.r.segundos = std::chrono::duration<double>(Reloj::now() - h.t_escritura).count();
    p.r.tok_s = p.r.segundos > 0 ? p.r.tokens / p.r.segundos : 0;
    h.p = nullptr;
    h.escribiendo = false;
    h.sep.reset();
    std::lock_guard<std::mutex> l(mu_);
    p.hecho = true;
    cv_hecho_.notify_all();
}

// Un paso de escritura: un token de cada conversación que está escribiendo, todas a la vez.
void LoteCharla::paso() {
    std::vector<Hueco *> activos;
    for (auto & h : huecos_) if (h->p && h->escribiendo) activos.push_back(h.get());
    if (activos.empty()) return;
    std::vector<Estado *> sts;
    std::vector<int32_t> toks;
    std::vector<Hueco *> siguen;
    for (Hueco * h : activos) {
        Pedido & p = *h->p;
        ResultadoCharla & r = p.r;
        const TrabajoLote & t = *p.t;
        int32_t tok;
        if (!h->forzados.empty()) {
            tok = h->forzados.front();
            h->forzados.erase(h->forzados.begin());
        } else {
            ch_.muestreo = t.muestreo;
            tok = ch_.muestrear(h->lg, h->recientes);
            if (h->sep->pensando()) {
                ++r.tokens_razon;
                const bool sin_sitio = ctx_hueco_ - h->st.n_pos <= std::max(128, ctx_hueco_ / 8);
                if (tok != ch_.tok_cierre_ && ((t.pensar.presupuesto >= 0 && r.tokens_razon >= t.pensar.presupuesto) || sin_sitio)) {
                    if (t.pensar.presupuesto >= 0 && r.tokens_razon >= t.pensar.presupuesto) r.razon_recortada = true;
                    else r.razon_sin_sitio = true;
                    h->forzados = h->cierre;
                    tok = h->forzados.front();
                    h->forzados.erase(h->forzados.begin());
                }
            }
            if (ch_.tok_->es_fin(tok) && !t.muestreo.ignorar_fin) { terminar(*h); continue; }
        }
        ++r.tokens;
        r.huella = (r.huella ^ (uint64_t) (uint32_t) tok) * 1099511628211ull;
        h->recientes.push_back(tok);
        if (h->recientes.size() > kVentanaRepeticion) h->recientes.erase(h->recientes.begin());
        h->utf8_pend += ch_.tok_->pieza(tok, tok == ch_.tok_inicio_ || tok == ch_.tok_cierre_);
        const size_t listo = utf8_completo(h->utf8_pend);
        if (listo > 0) {
            auto emitir = [&](const std::string & s, bool razon) {
                if (s.empty()) return;
                (razon ? r.razonamiento : r.texto) += s;
                if (h->seguir && !t.salida(s, razon)) h->seguir = false;
            };
            h->sep->meter(h->utf8_pend.substr(0, listo), emitir);
            h->utf8_pend.erase(0, listo);
        }
        if (!h->seguir) { r.parada = true; terminar(*h); continue; }
        if (r.tokens >= h->limite || h->st.n_pos >= ctx_hueco_ - 1) {
            r.cortada = t.max_tokens <= 0 || r.tokens < h->limite;
            terminar(*h);
            continue;
        }
        sts.push_back(&h->st);
        toks.push_back(tok);
        siguen.push_back(h);
    }
    if (sts.empty()) return;
    std::vector<float> lg;
    const auto t0 = Reloj::now();
    ch_.m_->evaluar_lote(sts, toks.data(), lg);
    const double ms = std::chrono::duration<double, std::milli>(Reloj::now() - t0).count();
    ms_paso_ = ms_paso_ > 0 ? 0.8 * ms_paso_ + 0.2 * ms : ms;
    const size_t V = (size_t) ch_.m_->hp().n_vocab;
    for (size_t i = 0; i < siguen.size(); ++i) {
        siguen[i]->lg.assign(lg.begin() + (long) (i * V), lg.begin() + (long) ((i + 1) * V));
        siguen[i]->en_memoria.push_back(toks[i]);
    }
    ++est_.pasos;
    est_.tokens += sts.size();
    est_.max_juntos = std::max(est_.max_juntos, (int) sts.size());
}

void LoteCharla::bucle() {
    for (;;) {
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait(l, [&] {
                if (salir_ || !cola_.empty()) return true;
                for (auto & h : huecos_) if (h->p) return true;
                return false;
            });
            if (salir_) {
                for (auto * p : cola_) { p->r.error = "the model was unloaded"; p->hecho = true; }
                cola_.clear();
                cv_hecho_.notify_all();
                return;
            }
        }
        // 1. Los que esperan, a un hueco libre: mejor el que ya tuvo esa conversación; si no, el que lleve más sin usarse.
        for (;;) {
            Pedido * p = nullptr;
            {
                std::lock_guard<std::mutex> l(mu_);
                if (cola_.empty()) break;
                p = cola_.front();
            }
            Hueco * elegido = nullptr;
            for (auto & h : huecos_) if (!h->p && h->conv == p->t->conversacion && p->t->conversacion != 0) elegido = h.get();
            if (!elegido)
                for (auto & h : huecos_) if (!h->p && (!elegido || h->uso < elegido->uso)) elegido = h.get();
            if (!elegido) break;
            {
                std::lock_guard<std::mutex> l(mu_);
                cola_.pop_front();
            }
            try {
                if (!admitir(*elegido, p)) {
                    std::lock_guard<std::mutex> l(mu_);
                    p->hecho = true;
                    cv_hecho_.notify_all();
                }
            } catch (const std::exception & e) {
                elegido->p = nullptr;
                std::lock_guard<std::mutex> l(mu_);
                p->r.error = e.what();
                p->hecho = true;
                cv_hecho_.notify_all();
            }
        }
        // 2. Un trozo de lectura de quien esté leyendo su prompt (uno por vuelta: así la escritura de los demás sigue).
        try {
            Hueco * lector = nullptr;
            for (auto & h : huecos_) if (h->p && !h->escribiendo && (!lector || h->uso < lector->uso)) lector = h.get();
            // (si quien espera ya se fue, no se sigue leyendo su prompt)
            if (lector && !lector->p->t->salida("", false)) {
                lector->p->r.parada = true;
                terminar(*lector);
                lector = nullptr;
            }
            if (lector) leer_trozo(*lector);
            // 3. Un paso de escritura de todos los que escriben.
            paso();
        } catch (const std::exception & e) {
            for (auto & h : huecos_)
                if (h->p) {
                    h->p->r.error = e.what();
                    h->st = Estado{};
                    h->en_memoria.clear();
                    terminar(*h);
                }
        }
    }
}

}  // namespace cece::nucleo
