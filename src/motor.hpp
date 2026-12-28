// motor.hpp - carga el modelo con el plan y conversa: plantilla de chat del propio modelo (Jinja de llama.cpp),
// reutiliza el KV entre turnos, separa el razonamiento (<think>…) de la respuesta y se puede parar con Ctrl+C.
//
// Velocidad (1.2):
//   ⚡ decodificación especulativa: la cabeza MTP del modelo (Qwen3.5+, GLM, DeepSeek…) y/o n-gramas adivinan varios
//      tokens y el modelo los comprueba todos en una sola pasada.  Con muestreo voraz el texto es idéntico.
//   🔁 modelos con memoria recurrente/híbrida: un checkpoint al final del mensaje del usuario evita releer toda la
//      conversación en cada turno.
//   🧵 un grupo de hilos fijo (no se crean ni destruyen hilos en cada token).
#pragma once

#include "chats.hpp"
#include "engram.hpp"
#include "gguf_info.hpp"
#include "plan.hpp"
#include "util.hpp"

#include "chat.h"
#include "common.h"
#include "ggml-cpu.h"
#include "llama.h"
#include "mtmd.h"
#include "mtmd-helper.h"
#include "sampling.h"
#include "speculative.h"

#include <cstring>
#include <functional>
#include <regex>

namespace cece {

struct Muestreo {
    float temp = 0.7f, top_p = 0.95f, min_p = 0.05f, repeticion = 1.0f;
    float presencia = 0.0f;    // 🔁 presence_penalty: resta a cada token ya escrito (contra los bucles)
    int top_k = 40;
    uint32_t semilla = LLAMA_DEFAULT_SEED;
    bool ignorar_fin = false;  // solo para medir: no para al generar fin de texto
    std::string familia;       // "qwen": usa el muestreo que recomienda su autor (distinto pensando y programando)
    bool temp_usuario = false; // la temperatura la eligió el usuario (--temp, /temp, la petición): no se cambia
};

// 🔁 El muestreo que recomienda el autor de cada familia (antes de leer el que traiga el GGUF).  Qwen 3, 3.5, 3.6 y 4:
// top_k 20, top_p 0.8, min_p 0 y presence_penalty 1.5, que es lo que evita que los modelos pequeños se queden
// repitiendo lo mismo (p. ej. una lista que se alarga sin fin).
inline void muestreo_de_familia(Muestreo & s, const std::string & arch) {
    std::string a;
    for (char c : arch) a += (char) std::tolower((unsigned char) c);
    if (a.rfind("qwen3", 0) == 0 || a.rfind("qwen4", 0) == 0) {
        s.familia = "qwen";
        s.temp = 0.7f;
        s.top_p = 0.8f;
        s.top_k = 20;
        s.min_p = 0.0f;
        s.presencia = 1.5f;
    }
}

// 🧑‍💻 Esta generación es del agente que programa: muestreo de código (sin presence_penalty, que estropea el código).
inline thread_local bool g_programando = false;

// El muestreo de esta generación: Qwen pensando va con temperatura 1.0 y top_p 0.95 (0.6 programando); programando, sin
// presence_penalty.  Voraz (temperatura 0: pruebas y medidas), sin penalizaciones: el texto exacto de siempre.
inline Muestreo muestreo_efectivo(Muestreo s, bool piensa) {
    if (s.familia == "qwen") {
        if (piensa) {
            if (!s.temp_usuario) s.temp = g_programando ? 0.6f : 1.0f;
            s.top_p = 0.95f;
        }
        if (g_programando) s.presencia = 0.0f;
    }
    if (s.temp <= 0.0f) s.presencia = 0.0f;
    return s;
}

struct Respuesta {
    std::string texto, razonamiento, error;
    int tokens = 0, olvidados = 0;
    int leidos = 0, reutilizados = 0;  // tokens del prompt calculados / ya en memoria
    int propuestos = 0, aceptados = 0; // tokens del borrador especulativo
    double tok_s = 0, lectura_tok_s = 0, segundos = 0;
    bool parada = false;
    bool razon_recortada = false;      // el razonamiento llegó a su presupuesto y se cerró
    bool razon_sin_sitio = false;      // se cerró porque se acababa el contexto (sin presupuesto)
    int tokens_razon = 0;
    int repasos = 0;                   // xmax: veces que el motor hizo repasar el razonamiento
    uint64_t huella = 1469598103934665603ull;  // FNV-1a de los tokens generados (para comparar salidas)
    std::string lector;                // quién leyó el prompt en el motor mixto ("llama.cpp" o "")
    bool cortada = false;              // ➡️ se quedó sin sitio a mitad de la respuesta (ver continuar.hpp)
    int continuaciones = 0;            // veces que siguió sola
    bool bucle = false;                // 🔁 se cortó porque repetía lo mismo una y otra vez (queda una sola copia)
    std::string quien;                 // ☁️ qué IA contestó («cerebras:gpt-oss-120b»), si no fue la que se pidió
    long no_cupo = 0;                  // ☁️ no cabía en el límite de la empresa: cuántos tokens deja por petición
};

// 🔁 Tras generar con un vigía: si saltó, no fue una parada del usuario, y en el historial queda una sola copia de lo
// que se repetía (si el modelo relee su bucle, lo sigue).
inline void tras_vigia(const VigiaBucle & v, Respuesta & r) {
    if (!v.disparado) return;
    r.bucle = true;
    r.parada = false;
    if (VigiaBucle::quitar_repeticion(r.texto)) r.texto = recortar(r.texto);
    if (VigiaBucle::quitar_repeticion(r.razonamiento)) r.razonamiento = recortar(r.razonamiento);
}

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
                    if (f.empty()) continue;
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
                if (tag.empty()) return;
                for (size_t k = std::min(tag.size() - 1, pend_.size()); k > guardar; --k)
                    if (pend_.compare(pend_.size() - k, k, tag, 0, k) == 0) { guardar = k; break; }
            };
            if (pensando_) for (const auto & f : fines_) probar(f);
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
    bool pensando() const { return pensando_; }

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

// 🧵 Hilos de la CPU que esperan trabajo entre token y token.  Sin esto, en los binarios sin OpenMP (macOS, clang)
// ggml crea y destruye todos los hilos en cada token.
class Hilos {
  public:
    ~Hilos() { soltar(); }
    void unir(llama_context * ctx, int n, int n_lote) {
        ggml_backend_dev_t cpu = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_CPU);
        if (cpu == nullptr) return;
        ggml_backend_reg_t reg = ggml_backend_dev_backend_reg(cpu);
        auto * nuevo = (decltype(ggml_threadpool_new) *) ggml_backend_reg_get_proc_address(reg, "ggml_threadpool_new");
        libre_ = (decltype(ggml_threadpool_free) *) ggml_backend_reg_get_proc_address(reg, "ggml_threadpool_free");
        if (nuevo == nullptr || libre_ == nullptr) { libre_ = nullptr; return; }
        ggml_threadpool_params p = ggml_threadpool_params_default(std::max(1, n));
        ggml_threadpool_params pl = ggml_threadpool_params_default(std::max(1, n_lote));
        if (!ggml_threadpool_params_match(&p, &pl)) {
            lote_ = nuevo(&pl);
            p.paused = true;  // el de generar duerme mientras se lee el prompt
        }
        gen_ = nuevo(&p);
        if (gen_ == nullptr) { soltar(); return; }
        llama_attach_threadpool(ctx, gen_, lote_);
        ctx_ = ctx;
    }
    void soltar() {
        if (ctx_) llama_detach_threadpool(ctx_);
        ctx_ = nullptr;
        if (libre_) {
            if (gen_) libre_(gen_);
            if (lote_) libre_(lote_);
        }
        gen_ = lote_ = nullptr;
    }

  private:
    llama_context * ctx_ = nullptr;
    ggml_threadpool * gen_ = nullptr, * lote_ = nullptr;
    decltype(ggml_threadpool_free) * libre_ = nullptr;
};

// ⚖️ ¿Compensa la especulativa en ESTE equipo?  Depende de dónde estén los pesos: con todo en la GPU comprobar 4
// tokens cuesta casi lo mismo que 1, pero con los expertos de un MoE en la RAM cada token del lote despierta otros
// expertos y la comprobación sale cara.  En vez de adivinarlo, se mide: tandas con borrador y sin él, y se queda con
// la más rápida (volviendo a probar la otra de vez en cuando, porque el texto cambia).
struct Control {
    bool on = true, probando = true;
    int quedan = 0, peor_seguidas = 0;
    double r_on = -1, r_off = -1;  // tokens/s medios de cada modo
    int tok = 0;
    double seg = 0;
    bool puede_apagar = true;      // con cabeza MTP hay un coste fijo (alimentarla en cada paso) que se puede quitar
    bool apagar_del_todo = false;  // la cabeza MTP siempre pierde: se libera y se sigue solo con n-gramas

    void anotar(int n, double s) {
        tok += n;
        seg += s;
        if (tok < (on ? 32 : 16)) return;
        const double r = seg > 0 ? tok / seg : 0;
        tok = 0;
        seg = 0;
        double & mio = on ? r_on : r_off;
        mio = mio < 0 ? r : 0.6 * mio + 0.4 * r;
        if (!probando && --quedan > 0) return;
        if (r_off < 0) { on = false; probando = true; return; }  // aún no se ha medido sin borrador
        const bool mejor_on = r_on >= r_off * 1.03;
        peor_seguidas = r_off > r_on * 1.2 ? peor_seguidas + 1 : 0;
        if (peor_seguidas >= 3 && puede_apagar) apagar_del_todo = true;
        if (probando) {  // acaba de medir: se usa el mejor durante un rato
            on = mejor_on;
            probando = false;
            quedan = 6;
        } else {         // se vuelve a probar el otro modo una tanda
            on = !mejor_on;
            probando = true;
        }
    }
};

// 💭 Cuánto piensa el modelo antes de responder: el nivel da los tokens de razonamiento como mucho.
//   bajo = 1024 · medio = 4096 · alto = 12000 (por defecto) · extra = 20000 · max = 56000 · un número = esos tokens
//   personalizado: eliges los tokens de entrada (prompt e historial) y de salida (razonar + responder)
// Al llegar al presupuesto, el razonamiento se cierra con una frase y el modelo responde.  Cada nivel abre el chat con
// contexto de sobra para su razonamiento (si no se pidió --contexto y la memoria da): si no cabe, piensa hasta donde
// quepa y se avisa.  El nivel también se pasa a la plantilla (reasoning_effort) para los modelos que lo entienden.
//
// 🧠 xmax: sin límite y pensando MÁS de lo que el modelo pensaría solo.  Cuando intenta cerrar el razonamiento, el
// motor cambia ese cierre por "Wait, …" y el modelo repasa lo que ha pensado ("budget forcing", del trabajo s1:
// alargar el razonamiento así mejora las respuestas difíciles).  Lo hace hasta `repasos()` veces; además pide a la
// plantilla el esfuerzo máximo, le indica que razone paso a paso y comprueba, y deja medio contexto para pensar.
struct NivelPensar {
    std::string nombre = "alto";  // no, bajo, medio, alto, extra, max, xmax, personalizado o un número de tokens
    int entrada = 0, salida = 0;  // personalizado: tokens para leer y para escribir (0: sin elegir)
    bool automatico = false;      // ☁️ no lo has elegido: por API, lo justo para que conteste pronto
    static constexpr int kBajo = 1024, kMedio = 4096, kAlto = 12000, kExtra = 20000, kMax = 56000;
    static constexpr const char * kNiveles = "no, low (1024), medium (4096), high (12000), extra (20000), max (56000), xmax, "
                                             "custom (--input N --output N) or a number of tokens";
    static bool es_numero(const std::string & n) {
        return !n.empty() && n.size() < 8 && std::all_of(n.begin(), n.end(), [](char c) { return c >= '0' && c <= '9'; });
    }
    bool activo() const { return nombre != "no"; }
    bool xmax() const { return nombre == "xmax"; }
    bool personalizado() const { return nombre == "personalizado"; }
    // Personalizado: de la salida, lo que se guarda para la respuesta (el resto es para razonar).
    int respuesta_personalizada() const { return std::clamp(salida / 4, 256, 4096); }
    // Tokens de razonamiento como mucho (-1: sin límite).
    int presupuesto() const {
        if (es_numero(nombre)) return std::atoi(nombre.c_str());
        if (nombre == "bajo") return kBajo;
        if (nombre == "medio") return kMedio;
        if (nombre == "alto") return kAlto;
        if (nombre == "extra") return kExtra;
        if (nombre == "max") return kMax;
        if (personalizado()) return salida > 0 ? std::max(0, salida - respuesta_personalizada()) : -1;
        return -1;
    }
    int repasos() const { return xmax() ? 2 : 0; }
    // Tokens que puede escribir cada respuesta (0: sin límite propio; solo personalizado lo fija).
    int max_salida() const { return personalizado() ? salida : 0; }
    // Contexto que necesita el nivel (0: el normal).  Su razonamiento + unos 6000 tokens para el prompt y la respuesta;
    // personalizado, entrada + salida; xmax, 32768.
    uint32_t contexto() const {
        if (!activo()) return 0;
        if (personalizado()) return entrada > 0 && salida > 0 ? (uint32_t) (entrada + salida) : 0;
        if (xmax()) return 32768;
        const int p = presupuesto();
        if (p <= kMedio) return 8192;
        return (uint32_t) ((p + 6144 + 1023) / 1024 * 1024);
    }
    const char * esfuerzo() const {
        if (!activo()) return nullptr;
        if (xmax()) return "high";
        const int p = presupuesto();
        if (p < 0) return "high";
        return p <= kBajo ? "low" : p <= kMedio ? "medium" : "high";
    }
    static bool valido(const std::string & n) {
        return n == "no" || n == "bajo" || n == "medio" || n == "alto" || n == "extra" || n == "max" || n == "xmax" ||
               n == "personalizado" || es_numero(n);
    }
    // Su nombre para enseñarlo (dentro se guarda en español: es lo que ya hay en los ajustes de cada uno).
    std::string en_ingles() const {
        return nombre == "bajo" ? "low" : nombre == "medio" ? "medium" : nombre == "alto" ? "high" : personalizado() ? "custom" : nombre;
    }
    // Lo que significa el nivel, para mostrarlo.
    std::string explicar() const {
        if (!activo()) return "answers directly";
        if (xmax()) return "no limit, reasons deeply and reviews before answering";
        if (personalizado()) {
            if (entrada <= 0 || salida <= 0) return "custom: --input N and --output N are missing";
            return std::to_string(entrada) + " input tokens and " + std::to_string(salida) + " output (reasons up to " +
                   std::to_string(presupuesto()) + ")";
        }
        return "reasons up to " + std::to_string(presupuesto()) + " tokens";
    }
    // 👋 Un «hola» que abre la conversación se contesta sin razonar: con «max» o «xmax» un modelo grande pensaba miles de
    // tokens (minutos) antes de saludar.  Con más mensajes no se toca: cambiar el nivel haría leer otra vez la conversación.
    static bool es_saludo(const std::string & texto) {
        std::string t;
        for (const unsigned char c : minus(texto)) {
            if (c < 128 && !std::isalnum(c)) { if (!t.empty() && t.back() != ' ') t += ' '; }
            else t += (char) c;
            if (t.size() > 60) return false;
        }
        for (const auto & [de, a] : {std::pair<const char *, const char *>{"á", "a"}, {"é", "e"}, {"í", "i"}, {"ó", "o"}, {"ú", "u"}, {"¡", ""}, {"¿", ""},
                                     {"Á", "a"}, {"É", "e"}, {"Í", "i"}, {"Ó", "o"}, {"Ú", "u"}})
            for (size_t i; (i = t.find(de)) != std::string::npos;) t.replace(i, std::strlen(de), a);
        while (!t.empty() && t.back() == ' ') t.pop_back();
        while (!t.empty() && t.front() == ' ') t.erase(0, 1);
        static const std::regex saludo(
            "(h+o+l+a+s*|buen[oa]s?( (dias?|tardes?|noches?))?|hey+|hi+|hello+|yo|ey|good (morning|afternoon|evening)|salut|bonjour|ciao|oi|ola|hallo)"
            "( (cece|ia|ai|there|amig[oa]|que tal( estas)?|como (estas|va|vas)|how are you))*|que tal( estas)?|como estas|how are you|test|prueba");
        return !t.empty() && std::regex_match(t, saludo);
    }
    static constexpr const char * kInstruccionXmax =
        "Think deeply and step by step before answering. Consider several approaches, check every step, look for "
        "mistakes and edge cases, and verify the final answer before you give it.";
    static constexpr const char * kRepaso = "\n\nWait, let me think about this more carefully and double-check my reasoning.\n";
};

// Cambia el cierre del razonamiento por un repaso (solo con xmax).
struct Repaso {
    std::vector<llama_token> cierres;  // tokens que cierran el razonamiento (</think> y parecidos)
    std::vector<llama_token> seguir;   // "Wait, let me think…" ya tokenizado
    int quedan = 0, hechos = 0;
    std::function<bool()> pensando;    // ¿estamos dentro del razonamiento ahora mismo?
    std::function<bool()> hay_sitio;   // ¿cabe otro repaso sin quitar sitio a la respuesta?
    bool toca(llama_token t) const {
        return quedan > 0 && !seguir.empty() && pensando && pensando() && (!hay_sitio || hay_sitio()) &&
               std::find(cierres.begin(), cierres.end(), t) != cierres.end();
    }
};

class Motor {
  public:
    // 👁 Ve imágenes (capturas del modo agente) si el modelo trae su proyector (mmproj) y se cargó.
    bool ve_imagenes() const { return vis_ != nullptr; }
    // Tokens que ocupa una imagen (la última medida; antes de medir, una estimación).
    int tokens_por_imagen() const { return tok_img_ > 0 ? tok_img_ : 1200; }
    const std::string & aviso_vision() const { return aviso_vis_; }
    Muestreo muestreo;

    ~Motor() {
        if (vis_) mtmd_free(vis_);
        if (spec_) common_speculative_free(spec_);
        if (smpl_) common_sampler_free(smpl_);
        tmpls_.reset();
        lote_.reset();
        if (ctx_dft_) llama_free(ctx_dft_);
        hilos_.soltar();
        if (ctx_) llama_free(ctx_);
        if (model_dft_) llama_model_free(model_dft_);
        if (model_) llama_model_free(model_);
    }

    uint32_t contexto() const { return ctx_ ? llama_n_ctx(ctx_) : 0; }
    int tokens_de(const std::string & t) const { return vocab_ ? (int) common_tokenize(vocab_, t, false, true).size() : (int) t.size() / 4; }
    bool especulativa() const { return spec_ != nullptr; }
    const std::string & aviso_especulativa() const { return aviso_esp_; }

    bool cargar(const InfoModelo & m, Plan & p, std::string & err) {
        fijar(p);
        esfuerzos_ = m.esfuerzos;
        static int ultimo = -1;
        ultimo = -1;
        p.mp.progress_callback = [](float f, void *) {
            const int pct = (int) (f * 100);
            if (pct != ultimo && g_color) {  // solo en una terminal de verdad, y solo cuando cambia
                ultimo = pct;
                std::fprintf(stderr, "\r  %sLoading%s %s %3d%%", TENUE, RESET, barra(f).c_str(), pct);
            }
            return !hay_que_parar();
        };
        model_ = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p.mp);
        if (!model_ && p.mp.load_mode == LLAMA_LOAD_MODE_NONE && !hay_que_parar()) {
            // Sin memoria fijada suficiente (o el sistema no la da): se mapea, como siempre.
            p.mp.load_mode = LLAMA_LOAD_MODE_MMAP;
            model_ = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p.mp);
        }
        if (!model_ && p.mp.load_mtp && !hay_que_parar()) {  // la cabeza MTP no cabe: sin ella
            p.mp.load_mtp = false;
            p.mtp = false;
            quitar_tipo(p, COMMON_SPECULATIVE_TYPE_DRAFT_MTP);
            model_ = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p.mp);
        }
        // 🛟 Si la gráfica se queda corta, el modelo no se queda sin abrir: primero la memoria de la conversación en la RAM;
        // luego todo en la CPU; y al final, menos contexto.
        const bool habia_gpu = p.mp.n_gpu_layers != 0;
        const auto solo_cpu = [&]() {
            if (model_) { llama_model_free(model_); model_ = nullptr; }
            p.mp.n_gpu_layers = 0;
            p.mp.load_mode = LLAMA_LOAD_MODE_MMAP;
            p.cp.moe_cache_size = 0;
            p.cp.offload_kqv = p.cp.op_offload = false;
            p.overrides.clear();
            p.reparto.clear();
            p.dispositivos.assign(1, nullptr);  // (ninguna)
            p.gpu_pesos = p.gpu_kv = p.gpu_calculo = p.gpu_cache = 0;
            p.modo = "CPU only";
            fijar(p);
            model_ = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p.mp);
            return model_ != nullptr;
        };
        if (!model_ && habia_gpu && !hay_que_parar()) {
            if (g_color) std::fprintf(stderr, "\r%60s\r", "");
            std::printf("%s⚠ It doesn't fit in the graphics card: trying with the CPU%s\n", AMARILLO, RESET);
            std::fflush(stdout);
            solo_cpu();
        }
        if (g_color) std::fprintf(stderr, "\r%60s\r", "");
        if (!model_) { err = "llama.cpp couldn't load the model (not enough memory or an incomplete file?)"; return false; }

        recurrente_ = llama_model_is_recurrent(model_) || llama_model_is_hybrid(model_);
        if (p.mtp && recurrente_ && p.cp.n_rs_seq == 0) p.cp.n_rs_seq = (uint32_t) p.borrador;
        const char * falla = std::getenv("CECE_PRUEBA_SIN_CONTEXTO");  // (pruebas: cuántas veces no hay sitio)
        int fallos = falla ? std::atoi(falla) : 0;
        const auto crear = [&]() { ctx_ = fallos-- > 0 ? nullptr : llama_init_from_model(model_, p.cp); return ctx_ != nullptr; };
        const auto kv_k = p.cp.type_k, kv_v = p.cp.type_v;
        if (!crear() && p.cp.type_k != GGML_TYPE_F16) {  // algunos backends no admiten KV cuantizado
            p.cp.type_k = p.cp.type_v = GGML_TYPE_F16;
            crear();
        }
        if (!ctx_ && p.cp.moe_cache_size > 0) {
            p.cp.moe_cache_size = 0;
            p.gpu_cache = 0;
            crear();
        }
        if (!ctx_ && !hay_que_parar()) {
            p.cp.type_k = kv_k;
            p.cp.type_v = kv_v;
            if (habia_gpu && p.mp.n_gpu_layers != 0) {
                std::printf("%s⚠ The graphics card ran out of memory: the conversation's memory goes to the RAM%s\n", AMARILLO, RESET);
                std::fflush(stdout);
                p.cp.offload_kqv = false;
                p.gpu_kv = 0;
                if (!crear() && !hay_que_parar()) {
                    std::printf("%s⚠ It still doesn't fit: everything with the CPU%s\n", AMARILLO, RESET);
                    std::fflush(stdout);
                    if (!solo_cpu()) { err = "llama.cpp couldn't load the model (not enough memory?)"; return false; }
                    crear();
                }
            }
            while (!ctx_ && p.cp.n_ctx > 2048 && !hay_que_parar()) {
                p.cp.n_ctx = std::max<uint32_t>(2048, p.cp.n_ctx / 2);
                std::printf("%s⚠ Not enough memory: context %u%s\n", AMARILLO, p.cp.n_ctx, RESET);
                std::fflush(stdout);
                crear();
            }
        }
        if (!ctx_) { err = "couldn't create the context: there isn't enough free memory (close other programs or use --context 4096)"; return false; }
        hilos_.unir(ctx_, p.cp.n_threads, p.cp.n_threads_batch);
        vocab_ = llama_model_get_vocab(model_);
        try {
            tmpls_ = common_chat_templates_init(model_, "");
        } catch (const std::exception & e) {
            err = std::string("the model's chat template isn't valid: ") + e.what();
            return false;
        }
        lote_ = std::make_unique<common_batch>(ctx_);
        // 👁 Visión: el proyector de imágenes, si está junto al modelo.  (Con visión, sin escritura especulativa: el
        // borrador no sabe de imágenes.)
        if (!m.mmproj.empty() && !std::getenv("CECE_SIN_VISION")) {
            mtmd_context_params vp = mtmd_context_params_default();
            vp.use_gpu = p.mp.n_gpu_layers != 0;
            vp.n_threads = std::max(1, (int) p.cp.n_threads);
            vp.print_timings = false;
            vp.warmup = false;
            vis_ = mtmd_init_from_file(ruta_txt(m.mmproj).c_str(), model_, vp);
            if (vis_ && !mtmd_support_vision(vis_)) { mtmd_free(vis_); vis_ = nullptr; }
            if (!vis_) aviso_vis_ = "couldn't load vision (" + ruta_txt(m.mmproj.filename()) + ")";
        }
        if (!vis_) preparar_especulativa(p);
        // ¿Se puede borrar el final de la memoria?  (También sirve de calentamiento: decodifica 2 tokens.)
        rm_tgt_ = common_context_can_seq_rm(ctx_);
        llama_memory_clear(llama_get_memory(ctx_), true);
        if (ctx_dft_) llama_memory_clear(llama_get_memory(ctx_dft_), true);
        {
            char a[64] = {0};
            if (llama_model_meta_val_str(model_, "general.architecture", a, sizeof a) >= 0) muestreo_de_familia(muestreo, a);
        }
        leer_muestreo_recomendado();
        {   // huella del estado guardable: archivo(s), tamaño, fecha y parámetros que cambian el formato del KV
            std::error_code ec;
            std::string h = CECE_LLAMA_TAG;
            auto anadir = [&](const fs::path & f) {
                if (f.empty()) return;
                h += "|" + ruta_txt(fs::absolute(f, ec)) + ":" + std::to_string(fs::file_size(f, ec)) + ":" +
                     std::to_string((long long) fs::last_write_time(f, ec).time_since_epoch().count());
            };
            for (const auto & f : m.archivos) anadir(f);
            anadir(p.mtp_archivo);
            h += fmt("|%u|%d|%d|%u|%d|%d", llama_n_ctx(ctx_), (int) p.cp.type_k, (int) p.cp.type_v, p.cp.n_rs_seq,
                     ctx_dft_ != nullptr, (int) p.cp.flash_attn_type);
            uint64_t x = 1469598103934665603ull;
            for (unsigned char c : h) x = (x ^ c) * 1099511628211ull;
            huella_ = fmt("%016llx", (unsigned long long) x);
        }
        engram_.permitido = p.engram;
        if (p.engram) Engram::global().precargar();  // 📖 (el diccionario, listo para la primera respuesta)
        return true;
    }

    // Responde al historial (el último mensaje es del usuario) e imprime en directo.
    // `olvidar`: cuántos mensajes del principio se dejaron fuera la vez anterior (se guarda entre turnos del mismo chat).
    Respuesta responder(std::vector<Mensaje> historial, const std::string & sistema, const NivelPensar & nivel,
                        int max_tokens, int & olvidar) {
        Respuesta r;
        common_chat_params params;
        std::vector<llama_token> prompt;
        size_t fin_usuario = 0;
        const uint32_t n_ctx = contexto();
        // xmax deja medio contexto libre para pensar (los mensajes viejos se olvidan antes).
        const uint32_t reserva_base = nivel.xmax() ? n_ctx / 2
                                                   : (uint32_t) std::min<int>(max_tokens > 0 ? max_tokens : 2048, (int) n_ctx / 4);
        // Sitio para escribir: personalizado, su salida; si el modelo razona, el razonamiento entero y algo para
        // responder (los mensajes viejos se olvidan antes; como mucho la mitad del contexto).
        auto reserva_para = [&](bool razona) {
            if (nivel.personalizado() && nivel.salida > 0) return (uint32_t) std::min<int>(nivel.salida, (int) n_ctx - 256);
            if (razona && nivel.activo() && nivel.presupuesto() > 0 && max_tokens <= 0)
                return std::max(reserva_base, (uint32_t) std::min<int>(nivel.presupuesto() + 1024, (int) n_ctx / 2));
            return reserva_base;
        };
        std::string sistema_final = sistema;
        if (nivel.xmax()) sistema_final = sistema.empty() ? NivelPensar::kInstruccionXmax
                                                          : sistema + "\n\n" + NivelPensar::kInstruccionXmax;
        auto quitar_primero = [&]() {
            historial.erase(historial.begin());
            ++r.olvidados;
            // Muchas plantillas exigen que la conversación empiece por el usuario.
            while (historial.size() > 1 && historial.front().rol != "user") {
                historial.erase(historial.begin());
                ++r.olvidados;
            }
        };
        // Lo que ya se olvidó sigue olvidado: así el principio del prompt no cambia y se reutiliza lo leído.
        while (r.olvidados < olvidar && historial.size() > 1) quitar_primero();
        bool recortando = false;
        for (;;) {
            if (!renderizar(historial, sistema_final, nivel, params, r.error)) return r;
            prompt = tokenizar(params.prompt, fin_usuario);
            // 👁 Cada imagen ocupa en la memoria bastante más que su marca: se cuenta aparte (estimación prudente).
            size_t n_img = 0;
            if (vis_) for (const auto & m : historial) n_img += m.imagenes.size();
            const size_t extra_img = n_img * (size_t) tokens_por_imagen();
            const uint32_t reserva = reserva_para(params.supports_thinking) + (uint32_t) extra_img;
            // Cuando hay que olvidar, se olvida de sobra (hasta dejar el 60% del contexto): así se relee el chat una
            // vez cada muchos turnos y no en todos.
            const size_t meta = recortando ? (size_t) n_ctx * 6 / 10 : (size_t) n_ctx;
            if (prompt.size() + reserva <= meta) break;
            if (historial.size() <= 1) {
                if (prompt.size() + std::min(reserva, reserva_base) <= n_ctx) break;  // un solo mensaje: piensa lo que quepa
                r.error = fmt("the message doesn't fit in the context (%zu tokens of %u); use a larger --context", prompt.size(), n_ctx);
                return r;
            }
            recortando = true;
            quitar_primero();
        }
        olvidar = r.olvidados;
        if (prompt.empty()) { r.error = "the message is empty"; return r; }
        if (std::getenv("CECE_DEPURAR"))
            std::fprintf(stderr, "[plantilla] razona=%d inicio='%s' fines=%zu gen='%s'\n", (int) params.supports_thinking,
                         params.thinking_start_tag.c_str(), params.thinking_end_tags.size(), params.generation_prompt.c_str());
        // Sin presupuesto, el razonamiento puede seguir mientras quede sitio para responder: se cierra solo si el
        // contexto se va a acabar (si no, se cortaría a medias y sin respuesta).
        const int sitio = std::max(0, (int) n_ctx - (int) prompt.size() - std::max(256, (int) n_ctx / 8));
        preparar_muestreo(params, nivel, sitio);

        g_parar = false;
        g_generando = true;
        std::vector<std::string> imagenes;
        if (vis_) for (const auto & m : historial) imagenes.insert(imagenes.end(), m.imagenes.begin(), m.imagenes.end());
        if (!imagenes.empty() ? !leer_prompt_con_imagenes(params.prompt.str(), imagenes, r) : !leer_prompt(prompt, fin_usuario, r)) {
            g_generando = false;
            return r;
        }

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
        GuardaVigia vigia;
        auto emitir = [&](const std::string & s, bool razon) {
            if (s.empty()) return;
            vigiar(s, razon);
            const bool ver = !g_callado && !al_destino(s, razon);
            if (razon) {
                if (ver && !en_razon_mostrado) { std::printf("%s💭 ", TENUE); en_razon_mostrado = true; }
                if (ver) std::printf("%s%s", TENUE, s.c_str());
                r.razonamiento += s;
            } else {
                if (en_razon_mostrado) { std::printf("%s\n\n", RESET); en_razon_mostrado = false; }
                if (ver) std::printf("%s", s.c_str());
                r.texto += s;
            }
            if (ver) std::fflush(stdout);
        };
        Repaso repaso;
        if (nivel.repasos() > 0 && params.supports_thinking) {
            for (std::string f : params.thinking_end_tags) {
                f = recortar(f);
                const auto t = f.empty() ? std::vector<llama_token>{} : common_tokenize(vocab_, f, false, true);
                if (t.size() == 1) repaso.cierres.push_back(t[0]);  // cierre de un solo token (lo normal en Qwen, DeepSeek…)
            }
            repaso.seguir = common_tokenize(vocab_, NivelPensar::kRepaso, false, false);
            repaso.quedan = nivel.repasos();
            repaso.pensando = [&sep]() { return sep.pensando(); };
            // Un repaso solo si queda contexto para él y para la respuesta (el cierre por falta de sitio se respeta).
            repaso.hay_sitio = [&r, &repaso, sitio]() { return r.tokens_razon + (int) repaso.seguir.size() + 256 < sitio; };
        }
        generar(max_tokens > 0 ? max_tokens : (int) n_ctx, params.additional_stops, r, [&](const std::string & trozo) {
            if (sep.pensando()) ++r.tokens_razon;
            sep.meter(trozo, emitir);
        }, repaso.cierres.empty() ? nullptr : &repaso);
        r.repasos = repaso.hechos;
        const int tope = nivel.presupuesto() >= 0 ? std::min(nivel.presupuesto(), sitio) : sitio;
        if (nivel.activo() && r.tokens_razon >= tope) {
            if (nivel.presupuesto() >= 0 && nivel.presupuesto() <= sitio) r.razon_recortada = true;
            else r.razon_sin_sitio = true;
        }
        sep.terminar(emitir);
        if (en_razon_mostrado) std::printf("%s", RESET);
        g_generando = false;
        tras_vigia(vigia.v, r);
        r.texto = recortar(r.texto);
        r.razonamiento = recortar(r.razonamiento);
        return r;
    }

    // ⏱️ Banco de pruebas: lee `n_prompt` tokens y genera `n_gen` (sin parar en el fin de texto).
    Respuesta medir(int n_prompt, int n_gen, bool repetitivo) {
        Respuesta r;
        const std::string base = repetitivo
            ? "int suma(int a, int b) { return a + b; }\nint resta(int a, int b) { return a - b; }\n"
            : "La cocina de Cece tiene un cocinero, un ayudante, un pasaplatos y una despensa llena de especias. ";
        std::vector<llama_token> toks, trozo;
        const int n = -llama_tokenize(vocab_, base.c_str(), (int32_t) base.size(), nullptr, 0, false, false);
        trozo.resize((size_t) std::max(0, n));
        if (n > 0) llama_tokenize(vocab_, base.c_str(), (int32_t) base.size(), trozo.data(), n, false, false);
        if (trozo.empty()) trozo.push_back(0);
        while ((int) toks.size() < n_prompt) toks.insert(toks.end(), trozo.begin(), trozo.end());
        toks.resize((size_t) std::max(1, n_prompt));
        // Empieza de cero cada vez (sin reutilizar nada).
        llama_memory_clear(llama_get_memory(ctx_), true);
        if (ctx_dft_) llama_memory_clear(llama_get_memory(ctx_dft_), true);
        en_cache_.clear();
        ckpt_.clear();
        g_parar = false;
        if (!leer_prompt(toks, 0, r)) return r;
        generar(n_gen, {}, r, [](const std::string &) {});
        return r;
    }

    void rehacer_muestreo() { construir_muestreo(nullptr, -1); }

    // ⚡ Guarda el contexto (KV y estado) para no volver a leer la conversación al continuar el chat.  🧠 Mientras el
    // programa está abierto va a un bloque de la RAM; al cerrar, ese mismo bloque se escribe en el disco.  Formato:
    // marca, huella, tokens y los datos de llama.cpp de la secuencia 0 (y los de la cabeza MTP si la hay).
    static constexpr char kMagiaLL[8] = {'C', 'E', 'C', 'E', 'L', 'L', '0', '1'};
    bool guardar_estado_ram(std::vector<uint8_t> & b, size_t max_bytes) {
        b.clear();
        if (!ctx_ || en_cache_.empty()) return false;
        // Memoria recurrente: el turno siguiente siempre se separa de lo guardado después del último mensaje del
        // usuario (la plantilla reescribe la respuesta), y esa memoria no se puede recortar.  Se guarda el estado del
        // checkpoint, que es justo lo que se podrá reutilizar.
        if (recurrente_ && !ckpt_.empty() && (size_t) ckpt_.n_tokens < en_cache_.size()) recortar_memoria((size_t) ckpt_.n_tokens);
        if (en_cache_.empty()) return false;
        const size_t t0 = llama_state_seq_get_size(ctx_, 0), t1 = ctx_dft_ ? llama_state_seq_get_size(ctx_dft_, 0) : 0;
        if (t0 == 0) return false;
        const size_t total = sizeof kMagiaLL + 4 + huella_.size() + 4 + en_cache_.size() * sizeof(llama_token) + 16 + t0 + t1;
        if (max_bytes > 0 && total > max_bytes) return false;
        b.resize(total);
        uint8_t * p = b.data();
        auto poner = [&](const void * d, size_t k) { std::memcpy(p, d, k); p += k; };
        const uint32_t lh = (uint32_t) huella_.size(), nt = (uint32_t) en_cache_.size();
        poner(kMagiaLL, sizeof kMagiaLL);
        poner(&lh, 4);
        poner(huella_.data(), lh);
        poner(&nt, 4);
        poner(en_cache_.data(), nt * sizeof(llama_token));
        // Detrás van los dos tamaños y los datos, que llama.cpp copia directamente en su sitio.
        const size_t datos = (size_t) (p - b.data()) + 16;
        const uint64_t k0 = llama_state_seq_get_data(ctx_, b.data() + datos, t0, 0);
        const uint64_t k1 = t1 ? llama_state_seq_get_data(ctx_dft_, b.data() + datos + t0, t1, 0) : 0;
        if (k0 == 0 || (t1 && k1 == 0)) { b.clear(); return false; }
        poner(&k0, 8);
        poner(&k1, 8);
        if (k0 < t0 && k1) std::memmove(b.data() + datos + k0, b.data() + datos + t0, (size_t) k1);
        b.resize(datos + (size_t) (k0 + k1));
        return true;
    }
    size_t cargar_estado_ram(const std::vector<uint8_t> & b) {
        if (!ctx_) return 0;
        const uint8_t * p = b.data(), * fin = b.data() + b.size();
        auto tomar = [&](void * d, size_t k) {
            if ((size_t) (fin - p) < k) return false;
            std::memcpy(d, p, k);
            p += k;
            return true;
        };
        char magia[8];
        uint32_t lh = 0, nt = 0;
        if (!tomar(magia, 8) || std::memcmp(magia, kMagiaLL, 8) != 0 || !tomar(&lh, 4) || lh != huella_.size()) return 0;
        std::string h(lh, '\0');
        if (!tomar(h.data(), lh) || h != huella_ || !tomar(&nt, 4) || nt == 0 || nt >= llama_n_ctx(ctx_)) return 0;
        std::vector<llama_token> t(nt);
        uint64_t k0 = 0, k1 = 0;
        if (!tomar(t.data(), nt * sizeof(llama_token)) || !tomar(&k0, 8) || !tomar(&k1, 8) || (uint64_t) (fin - p) < k0 + k1) return 0;
        if ((k1 > 0) != (ctx_dft_ != nullptr)) return 0;  // la cabeza MTP también tiene su KV: sin él adivinaría a ciegas
        llama_memory_clear(llama_get_memory(ctx_), true);
        if (ctx_dft_) llama_memory_clear(llama_get_memory(ctx_dft_), true);
        en_cache_.clear();
        ckpt_.clear();
        g_silenciar_llama = true;
        const bool ok = llama_state_seq_set_data(ctx_, p, (size_t) k0, 0) > 0 &&
                        (!ctx_dft_ || llama_state_seq_set_data(ctx_dft_, p + k0, (size_t) k1, 0) > 0);
        g_silenciar_llama = false;
        if (!ok) {
            llama_memory_clear(llama_get_memory(ctx_), true);
            if (ctx_dft_) llama_memory_clear(llama_get_memory(ctx_dft_), true);
            return 0;
        }
        en_cache_ = std::move(t);
        return en_cache_.size();
    }
    bool guardar_estado(const fs::path & archivo) {
        std::vector<uint8_t> b;
        return guardar_estado_ram(b, 0) && escribir_binario(archivo, b);
    }
    // Devuelve cuántos tokens se recuperaron (0 si no había nada válido).
    size_t cargar_estado(const fs::path & archivo) {
        std::vector<uint8_t> b;
        return leer_binario(archivo, b) ? cargar_estado_ram(b) : 0;
    }

    // Lo que identifica un estado guardado: si cambia el modelo o cómo se creó el contexto, no se reutiliza.
    const std::string & huella_estado() const { return huella_; }

  private:
    void construir_muestreo(const common_chat_params * cp, int presupuesto) {
        common_params_sampling s;
        const Muestreo e = muestreo_efectivo(muestreo, piensa_);
        s.temp = e.temp;
        s.top_k = e.top_k;
        s.top_p = e.top_p;
        s.min_p = e.min_p;
        s.penalty_repeat = e.repeticion;
        s.penalty_present = e.presencia;
        s.penalty_last_n = e.repeticion != 1.0f || e.presencia != 0.0f ? 256 : 0;
        s.seed = muestreo.semilla;
        s.ignore_eos = muestreo.ignorar_fin;
        s.no_perf = true;
        if (cp && presupuesto < 0 && std::getenv("CECE_PRUEBA_PRESUPUESTO"))  // solo para pruebas: fuerza un cierre
            presupuesto = std::atoi(std::getenv("CECE_PRUEBA_PRESUPUESTO"));
        if (cp && presupuesto >= 0 && cp->supports_thinking && !cp->thinking_start_tag.empty() && !cp->thinking_end_tags.empty()) {
            auto tok = [&](const std::string & t) { return common_tokenize(vocab_, t, false, true); };
            s.reasoning_budget_tokens = presupuesto;
            s.reasoning_budget_start = tok(cp->thinking_start_tag);
            for (const auto & f : cp->thinking_end_tags)
                if (!f.empty()) s.reasoning_budget_end.push_back(tok(f));
            if (!s.reasoning_budget_end.empty()) {
                s.reasoning_budget_forced = tok("\n\nI have thought about this enough; time to answer.\n");
                const auto & fin = s.reasoning_budget_end.front();
                s.reasoning_budget_forced.insert(s.reasoning_budget_forced.end(), fin.begin(), fin.end());
            }
            s.generation_prompt = cp->generation_prompt;  // por si la plantilla ya abrió el razonamiento
        }
        common_sampler * nuevo = common_sampler_init(model_, s);
        if (nuevo == nullptr && s.reasoning_budget_tokens >= 0) {  // sin presupuesto antes que sin muestreo
            s.reasoning_budget_tokens = -1;
            s.reasoning_budget_start.clear();
            s.reasoning_budget_end.clear();
            s.reasoning_budget_forced.clear();
            nuevo = common_sampler_init(model_, s);
        }
        if (nuevo == nullptr) return;
        if (smpl_) common_sampler_free(smpl_);
        smpl_ = nuevo;
    }

    // Muestreo de cada respuesta: el presupuesto de razonamiento depende de las etiquetas de la plantilla.
    // `sitio`: tokens que puede ocupar el razonamiento sin dejar la respuesta sin contexto.
    void preparar_muestreo(const common_chat_params & cp, const NivelPensar & nivel, int sitio) {
        const int p = nivel.presupuesto();
        piensa_ = nivel.activo();
        construir_muestreo(&cp, nivel.activo() ? (p >= 0 ? std::min(p, sitio) : sitio) : -1);
    }
    bool piensa_ = false;  // (el muestreo de Qwen cambia pensando)

    llama_model * model_ = nullptr, * model_dft_ = nullptr;
    llama_context * ctx_ = nullptr, * ctx_dft_ = nullptr;
    const llama_vocab * vocab_ = nullptr;
    common_chat_templates_ptr tmpls_;
    std::vector<std::string> esfuerzos_;  // los niveles de razonamiento que admite la plantilla (vacío: cualquiera)
    common_sampler * smpl_ = nullptr;
    common_speculative * spec_ = nullptr;
    mtmd_context * vis_ = nullptr;  // 👁 visión (mmproj)
    int tok_img_ = 0;               // 👁 tokens de la imagen más grande vista (para calcular si el chat cabe)
    std::string aviso_vis_;
    std::unique_ptr<common_batch> lote_;
    Hilos hilos_;
    std::string aviso_esp_;
    std::string huella_;
    Control control_;
    bool adaptar_ = false;  // "auto": la especulativa solo se usa mientras mida más rápida
    common_params_speculative sp_;  // para rehacerla sin la cabeza MTP
    int mtp_propuestos_ = 0, mtp_aceptados_ = 0;  // aciertos de la cabeza MTP (sus borradores son de ≤ 8 tokens)
    // 📖 ¿Proponer del diccionario Engram?  Si acierta menos de 1 de cada 4 tokens, solo se prueba 1 vez de cada 48.
    struct UsoEngram {
        int propuestos = 0, aceptados = 0, pausa = 0;
        bool permitido = true;
        bool usar() {
            if (!permitido || !Engram::global().activo()) return false;
            if (propuestos >= 32 && aceptados * 4 < propuestos && ++pausa % 48 != 0) return false;
            return true;
        }
        void anotar(int p, int a) {
            propuestos += p;
            aceptados += a;
            Engram::global().anotar(p, a);
            if (propuestos > 256) { propuestos /= 2; aceptados /= 2; }
        }
    } engram_;

    std::vector<llama_token> en_cache_;  // tokens cuyo KV está en el contexto (posiciones 0..n-1)
    llama_token siguiente_ = LLAMA_TOKEN_NULL;  // el próximo token que entra (aún no está en el KV)
    bool recurrente_ = false;
    common_context_seq_rm_type rm_tgt_ = COMMON_CONTEXT_SEQ_RM_TYPE_PART, rm_dft_ = COMMON_CONTEXT_SEQ_RM_TYPE_PART;
    common_prompt_checkpoint ckpt_;  // estado recurrente al final del último mensaje del usuario

    static std::string barra(float f) {
        std::string s;
        for (int i = 0; i < 20; ++i) s += i < (int) (f * 20) ? "█" : "░";
        return s;
    }

    static void quitar_tipo(Plan & p, common_speculative_type t) {
        p.tipos_esp.erase(std::remove(p.tipos_esp.begin(), p.tipos_esp.end(), t), p.tipos_esp.end());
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

    // ⚡ Cabeza MTP (contexto propio que lee los estados ocultos del modelo) y/o n-gramas.
    void preparar_especulativa(Plan & p) {
        if (p.tipos_esp.empty()) return;
        if (p.mtp) {
            if (!p.mtp_archivo.empty()) {
                llama_model_params mp = p.mp;
                mp.load_mtp = true;
                mp.progress_callback = nullptr;
                g_silenciar_llama = true;
                model_dft_ = llama_model_load_from_file(ruta_txt(p.mtp_archivo).c_str(), mp);
                g_silenciar_llama = false;
            }
            llama_context_params cp = p.cp;
            cp.ctx_type = LLAMA_CONTEXT_TYPE_MTP;
            cp.n_ctx = llama_n_ctx(ctx_);
            cp.n_rs_seq = 0;
            cp.ctx_other = ctx_;
            cp.moe_cache_size = 0;  // la caché de expertos ya la tiene el modelo grande
            cp.samplers = nullptr;
            cp.n_samplers = 0;
            llama_model * m = model_dft_ ? model_dft_ : model_;
            if (!p.mtp_archivo.empty() && model_dft_ == nullptr) m = nullptr;
            g_silenciar_llama = true;
            ctx_dft_ = m ? llama_init_from_model(m, cp) : nullptr;
            g_silenciar_llama = false;
            if (ctx_dft_ == nullptr) {
                aviso_esp_ = "the MTP head couldn't be prepared; going on without it";
                quitar_tipo(p, COMMON_SPECULATIVE_TYPE_DRAFT_MTP);
                p.mtp = false;
            }
        }
        if (p.tipos_esp.empty()) return;
        adaptar_ = p.adaptar;
        control_ = Control{};
        control_.puede_apagar = ctx_dft_ != nullptr;
        mtp_propuestos_ = mtp_aceptados_ = 0;
        sp_ = common_params_speculative{};
        sp_.types = p.tipos_esp;
        sp_.draft.ctx_tgt = ctx_;
        sp_.draft.ctx_dft = ctx_dft_;
        sp_.draft.n_max = p.borrador;
        sp_.draft.p_min = p.p_min;  // la cabeza deja de adivinar cuando duda: borradores largos solo si está segura
        sp_.ngram_mod.n_max = p.ngram_max;
        sp_.ngram_mod.n_min = p.ngram_min;
        iniciar_especulativa();
        if (ctx_dft_) rm_dft_ = common_context_can_seq_rm(ctx_dft_);
    }

    void iniciar_especulativa() {
        g_silenciar_llama = true;
        try {
            spec_ = common_speculative_init(sp_, 1);
        } catch (const std::exception & e) {
            spec_ = nullptr;
            aviso_esp_ = std::string("speculative decoding didn't start: ") + e.what();
        }
        g_silenciar_llama = false;
    }

    // La cabeza MTP no compensa en este equipo: se libera (también su memoria) y se sigue solo con n-gramas, que no
    // cuestan nada mientras no encuentran repeticiones.
    void quitar_mtp() {
        if (spec_) common_speculative_free(spec_);
        spec_ = nullptr;
        if (ctx_dft_) llama_free(ctx_dft_);
        ctx_dft_ = nullptr;
        if (model_dft_) llama_model_free(model_dft_);
        model_dft_ = nullptr;
        sp_.types.erase(std::remove(sp_.types.begin(), sp_.types.end(), COMMON_SPECULATIVE_TYPE_DRAFT_MTP), sp_.types.end());
        sp_.draft.ctx_dft = nullptr;
        control_ = Control{};
        control_.puede_apagar = false;
        if (sp_.types.empty()) return;
        iniciar_especulativa();
        if (spec_) common_speculative_begin(spec_, 0, en_cache_);
    }

    bool renderizar(const std::vector<Mensaje> & historial, const std::string & sistema, const NivelPensar & nivel,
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
            if (vis_ && !m.imagenes.empty()) {  // 👁 una marca por imagen, delante del texto
                std::string marcas;
                for (size_t i = 0; i < m.imagenes.size(); ++i) marcas += mtmd_default_marker();
                x.content = marcas + "\n" + m.texto;
            }
            if (m.rol == "assistant") x.reasoning_content = m.razonamiento;
            in.messages.push_back(x);
        }
        in.add_generation_prompt = true;
        in.enable_thinking = nivel.activo();
        if (nivel.esfuerzo()) in.chat_template_kwargs["reasoning_effort"] = "\"" + esfuerzo_admitido(esfuerzos_, nivel.esfuerzo()) + "\"";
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
                err = std::string("couldn't apply the chat template: ") + e1.what();
                return false;
            }
        }
    }

    // Tokeniza por partes (lo que escribe el usuario nunca se interpreta como tokens especiales) y devuelve en
    // `fin_usuario` dónde acaba el último texto del usuario: ahí se guarda el checkpoint de los modelos recurrentes,
    // porque todo lo anterior seguirá igual en el turno siguiente.
    std::vector<llama_token> tokenizar(const common_chat_prompt & prompt, size_t & fin_usuario) {
        std::vector<llama_token> r;
        fin_usuario = 0;
        const std::string todo = prompt.str();
        if (llama_vocab_get_add_bos(vocab_)) {
            const llama_token bos = llama_vocab_bos(vocab_);
            char b[128];
            const int n = llama_token_to_piece(vocab_, bos, b, sizeof b, 0, true);
            if (bos != LLAMA_TOKEN_NULL && !(n > 0 && empieza(todo, std::string(b, (size_t) n)))) r.push_back(bos);
        }
        for (const auto & parte : prompt.parts) {
            if (parte.text.empty()) continue;
            const bool especiales = !parte.is_input;
            int n = -llama_tokenize(vocab_, parte.text.c_str(), (int32_t) parte.text.size(), nullptr, 0, false, especiales);
            std::vector<llama_token> t((size_t) std::max(0, n));
            if (n > 0) llama_tokenize(vocab_, parte.text.c_str(), (int32_t) parte.text.size(), t.data(), n, false, especiales);
            r.insert(r.end(), t.begin(), t.end());
            if (parte.is_input) fin_usuario = r.size();
        }
        return r;
    }

    // Deja la memoria con solo los primeros `n` tokens de en_cache_.  Si no se puede (memoria recurrente), vuelve
    // al checkpoint o, como último recurso, la vacía.  Devuelve cuántos tokens quedan.
    size_t recortar_memoria(size_t n) {
        llama_memory_t mem = llama_get_memory(ctx_);
        if (n >= en_cache_.size()) {
            // Puede quedar KV de un borrador aceptado más allá del fin: se quita (si no se puede, ver abajo).
            const llama_pos maxp = llama_memory_seq_pos_max(mem, 0);
            if (maxp < (llama_pos) en_cache_.size()) return en_cache_.size();
            n = en_cache_.size();
        }
        if (llama_memory_seq_rm(mem, 0, (llama_pos) n, -1)) {
            if (ctx_dft_) llama_memory_seq_rm(llama_get_memory(ctx_dft_), 0, (llama_pos) n, -1);
            en_cache_.resize(n);
            return n;
        }
        if (!ckpt_.empty() && (size_t) ckpt_.n_tokens <= n && (size_t) ckpt_.n_tokens <= en_cache_.size() &&
            ckpt_.load_tgt(ctx_, 0, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY)) {
            llama_memory_seq_rm(mem, 0, ckpt_.pos_max + 1, -1);
            if (ctx_dft_) {
                if (rm_dft_ == COMMON_CONTEXT_SEQ_RM_TYPE_FULL) ckpt_.load_dft(ctx_dft_, 0, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
                llama_memory_seq_rm(llama_get_memory(ctx_dft_), 0, ckpt_.pos_max + 1, -1);
            }
            en_cache_.resize((size_t) ckpt_.n_tokens);
            return en_cache_.size();
        }
        llama_memory_clear(mem, true);
        if (ctx_dft_) llama_memory_clear(llama_get_memory(ctx_dft_), true);
        en_cache_.clear();
        ckpt_.clear();
        return 0;
    }

    bool decodificar_lote(std::string & err) {
        const int rc = llama_process(ctx_, LLAMA_PROCESS_TYPE_DECODE, lote_->get());
        if (rc != 0) {
            err = rc == 1 ? "no room left in the context" : fmt("decoding error (%d)", rc);
            return false;
        }
        if (spec_ && !common_speculative_process(spec_, *lote_)) {
            // El borrador se queda sin datos: se sigue sin especulativa (el texto no cambia).
            common_speculative_free(spec_);
            spec_ = nullptr;
            aviso_esp_ = "speculative decoding failed and was turned off";
        }
        return true;
    }

    // Lee el prompt reutilizando lo que ya está en memoria; deja el último token aparte (entra con el borrador).
    bool leer_prompt(const std::vector<llama_token> & prompt, size_t fin_usuario, Respuesta & r) {
        const size_t n = prompt.size();
        size_t comun = 0;
        while (comun < en_cache_.size() && comun < n && en_cache_[comun] == prompt[comun]) ++comun;
        comun = std::min(comun, n - 1);
        comun = recortar_memoria(comun);
        r.reutilizados = (int) comun;

        const auto t0 = std::chrono::steady_clock::now();
        const size_t n_lote = std::max<uint32_t>(1, llama_n_batch(ctx_));
        // Checkpoint al final del mensaje del usuario (solo memoria recurrente y si aún no existe ahí).
        const bool con_ckpt = recurrente_ && fin_usuario > comun && fin_usuario < n &&
                              (ckpt_.empty() || (size_t) ckpt_.n_tokens != fin_usuario);
        size_t i = comun;
        while (i < n - 1) {
            if (hay_que_parar()) {
                r.error = "reading interrupted";
                recortar_memoria(0);
                return false;
            }
            size_t fin = std::min(n - 1, i + n_lote);
            if (con_ckpt && i < fin_usuario && fin > fin_usuario) fin = fin_usuario;
            lote_->clear();
            for (size_t k = i; k < fin; ++k) lote_->add(prompt[k], (llama_pos) k, 0, false);
            if (!decodificar_lote(r.error)) {
                recortar_memoria(0);
                return false;
            }
            en_cache_.insert(en_cache_.end(), prompt.begin() + (long) i, prompt.begin() + (long) fin);
            i = fin;
            if (con_ckpt && i == fin_usuario) {
                llama_memory_t mem = llama_get_memory(ctx_);
                ckpt_.clear();
                ckpt_.update_pos((int64_t) i, llama_memory_seq_pos_min(mem, 0), llama_memory_seq_pos_max(mem, 0));
                ckpt_.update_tgt(ctx_, 0, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
                if (ctx_dft_ && rm_dft_ == COMMON_CONTEXT_SEQ_RM_TYPE_FULL)
                    ckpt_.update_dft(ctx_dft_, 0, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
            }
        }
        siguiente_ = prompt[n - 1];
        r.leidos = (int) (n - 1 - comun);
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        r.lectura_tok_s = t > 0 && r.leidos > 0 ? r.leidos / t : 0;
        if (spec_) common_speculative_begin(spec_, 0, en_cache_);
        return true;
    }

    // 👁 Lee un prompt con imágenes (mtmd).  Las imágenes ocupan en en_cache_ tantas posiciones como usan en la memoria,
    // con un «token» negativo que depende de la imagen: así lo leído se reutiliza igual que con texto (también las
    // imágenes que no han cambiado) y las posiciones de lo que se escribe después salen bien.
    bool leer_prompt_con_imagenes(const std::string & texto, const std::vector<std::string> & imagenes, Respuesta & r) {
        std::vector<mtmd_bitmap *> bms;
        auto soltar = [&]() { for (auto * b : bms) mtmd_bitmap_free(b); };
        std::vector<int32_t> ids;
        std::vector<size_t> fallidas;  // imágenes que no se pudieron leer: su marca se quita (la que les toca, no otra)
        for (size_t k = 0; k < imagenes.size(); ++k) {
            const std::string & f = imagenes[k];
            std::string datos;
            if (!adjuntos::leer_imagen(f, datos)) { fallidas.push_back(k); continue; }  // (una captura que ya no está: sin ella)
            const mtmd_helper_bitmap_wrapper w = mtmd_helper_bitmap_init_from_buf(vis_, (const unsigned char *) datos.data(), datos.size(),
                                                                                   false, mtmd_helper_init_opt_default());
            if (w.video_ctx) mtmd_helper_video_free(w.video_ctx);
            mtmd_bitmap * b = w.bitmap;
            if (!b) { fallidas.push_back(k); continue; }
            uint32_t h = 2166136261u;
            for (unsigned char c : datos) h = (h ^ c) * 16777619u;
            mtmd_bitmap_set_id(b, fmt("%08x", h).c_str());
            ids.push_back((int32_t) (h & 0x3FFFFFFF));
            bms.push_back(b);
        }
        // Si falta alguna imagen, sobra su marca: se quita justo la suya (la k-ésima), para que las demás no se corran.
        std::string t = texto;
        const std::string marca = mtmd_default_marker();
        std::vector<size_t> pos;
        for (size_t i = t.find(marca); i != std::string::npos; i = t.find(marca, i + marca.size())) pos.push_back(i);
        for (auto k = fallidas.rbegin(); k != fallidas.rend(); ++k)
            if (*k < pos.size()) t.erase(pos[*k], marca.size());
        if (pos.size() > imagenes.size())  // (marcas escritas a mano en el texto: también fuera)
            for (size_t i = pos.size(); i-- > imagenes.size();) t.erase(pos[i], marca.size());
        const llama_token bos = llama_vocab_bos(vocab_);
        bool con_bos = llama_vocab_get_add_bos(vocab_);
        if (con_bos && bos != LLAMA_TOKEN_NULL) {
            char b[128];
            const int n = llama_token_to_piece(vocab_, bos, b, sizeof b, 0, true);
            if (n > 0 && empieza(t, std::string(b, (size_t) n))) con_bos = false;
        }
        mtmd_input_text entrada{t.c_str(), t.size(), con_bos, true};
        mtmd_input_chunks * trozos = mtmd_input_chunks_init();
        std::vector<const mtmd_bitmap *> cbms(bms.begin(), bms.end());
        const int32_t rc = mtmd_tokenize(vis_, trozos, &entrada, cbms.data(), cbms.size());
        if (rc != 0) {
            mtmd_input_chunks_free(trozos);
            soltar();
            r.error = "couldn't prepare the images for the model";
            return false;
        }
        // El prompt «visto» posición a posición, y dónde empieza cada trozo.
        std::vector<llama_token> v;
        std::vector<size_t> ini;
        size_t img = 0;
        const size_t n_trozos = mtmd_input_chunks_size(trozos);
        for (size_t c = 0; c < n_trozos; ++c) {
            const mtmd_input_chunk * k = mtmd_input_chunks_get(trozos, c);
            ini.push_back(v.size());
            if (mtmd_input_chunk_get_type(k) == MTMD_INPUT_CHUNK_TYPE_TEXT) {
                size_t n = 0;
                const llama_token * tk = mtmd_input_chunk_get_tokens_text(k, &n);
                v.insert(v.end(), tk, tk + n);
            } else {
                const int32_t id = img < ids.size() ? ids[img] : (int32_t) img;
                ++img;
                const llama_pos np = mtmd_input_chunk_get_n_pos(k);
                for (llama_pos q = 0; q < np; ++q) v.push_back(-1 - (int32_t) ((id + q) & 0x3FFFFFFF));
                tok_img_ = std::max(tok_img_, (int) mtmd_input_chunk_get_n_tokens(k));
            }
        }
        ini.push_back(v.size());
        const size_t n = v.size();
        if (n == 0 || v[n - 1] < 0) {
            mtmd_input_chunks_free(trozos);
            soltar();
            r.error = "empty prompt";
            return false;
        }
        size_t comun = 0;
        while (comun < en_cache_.size() && comun < n && en_cache_[comun] == v[comun]) ++comun;
        comun = std::min(comun, n - 1);
        // A mitad de una imagen: desde su principio.  (Con memoria recurrente, recortar puede volver más atrás, a su
        // punto guardado o al principio: si cae dentro de una imagen, otra vez desde su principio.)
        for (int vueltas = 0; vueltas < 4; ++vueltas) {
            for (size_t c = 0; c < n_trozos; ++c)
                if (mtmd_input_chunk_get_type(mtmd_input_chunks_get(trozos, c)) != MTMD_INPUT_CHUNK_TYPE_TEXT && comun > ini[c] && comun < ini[c + 1])
                    comun = ini[c];
            const size_t quedan = recortar_memoria(comun);
            if (quedan == comun) break;
            comun = quedan;
        }
        r.reutilizados = (int) comun;
        const auto t0 = std::chrono::steady_clock::now();
        const size_t n_lote = std::max<uint32_t>(1, llama_n_batch(ctx_));
        bool ok = true;
        for (size_t c = 0; c < n_trozos && ok; ++c) {
            const size_t a = ini[c], b = std::min(ini[c + 1], n - 1);  // (el último token lo lee la escritura)
            if (b <= comun || a >= b) continue;
            if (hay_que_parar()) { r.error = "reading interrupted"; ok = false; break; }
            const mtmd_input_chunk * k = mtmd_input_chunks_get(trozos, c);
            if (mtmd_input_chunk_get_type(k) == MTMD_INPUT_CHUNK_TYPE_TEXT) {
                for (size_t i = std::max(a, comun); i < b && ok;) {
                    const size_t fin = std::min(b, i + n_lote);
                    lote_->clear();
                    for (size_t q = i; q < fin; ++q) lote_->add(v[q], (llama_pos) q, 0, false);
                    ok = decodificar_lote(r.error);
                    if (ok) en_cache_.insert(en_cache_.end(), v.begin() + (long) i, v.begin() + (long) fin);
                    i = fin;
                }
            } else {
                llama_pos nuevo = 0;
                if (mtmd_helper_eval_chunk_single(vis_, ctx_, k, (llama_pos) a, 0, (int32_t) n_lote, false, &nuevo) != 0) {
                    r.error = "the model couldn't read the image";
                    ok = false;
                } else {
                    en_cache_.insert(en_cache_.end(), v.begin() + (long) a, v.begin() + (long) ini[c + 1]);
                }
            }
        }
        mtmd_input_chunks_free(trozos);
        soltar();
        if (!ok) {
            recortar_memoria(0);
            return false;
        }
        siguiente_ = v[n - 1];
        r.leidos = (int) (n - 1 - comun);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        r.lectura_tok_s = s > 0 && r.leidos > 0 ? r.leidos / s : 0;
        return true;
    }

    // ¿Hace falta guardar el estado para deshacer un borrador de `n` tokens?
    bool necesita_ckpt(common_context_seq_rm_type t, size_t n, const llama_context * c) const {
        return t == COMMON_CONTEXT_SEQ_RM_TYPE_FULL ||
               (t == COMMON_CONTEXT_SEQ_RM_TYPE_RS && n > llama_n_rs_seq(c));
    }

    // Pasa al texto los tokens aceptados.  Con xmax, si uno cierra el razonamiento y quedan repasos, se cambia por el
    // texto del repaso (el cierre nunca llega a la memoria: el último token aceptado aún no se ha evaluado) y lo que
    // venía detrás en el borrador se descarta.  Devuelve false si hay que parar.
    template <typename F>
    bool emitir_ids(const std::vector<llama_token> & ids, const std::vector<std::string> & stops, std::string & crudo,
                    bool & fin, Respuesta & r, int limite, F && salida, Repaso * repaso, std::vector<llama_token> & forzados) {
        for (llama_token id : ids) {
            en_cache_.push_back(siguiente_);
            if (repaso && repaso->toca(id)) {
                --repaso->quedan;
                ++repaso->hechos;
                id = repaso->seguir.front();
                forzados.assign(repaso->seguir.begin() + 1, repaso->seguir.end());
            }
            siguiente_ = id;
            if (!muestreo.ignorar_fin && llama_vocab_is_eog(vocab_, id)) { fin = true; break; }
            r.huella = (r.huella ^ (uint32_t) id) * 1099511628211ull;
            char buf[512];
            const int n = llama_token_to_piece(vocab_, id, buf, sizeof buf, 0, true);
            std::string trozo = n > 0 ? std::string(buf, (size_t) n) : std::string();
            crudo += trozo;
            for (const auto & stop : stops) {
                if (stop.empty()) continue;
                const size_t desde = crudo.size() > trozo.size() + stop.size() ? crudo.size() - trozo.size() - stop.size() : 0;
                const size_t p = crudo.find(stop, desde);
                if (p != std::string::npos) {
                    const size_t corte = crudo.size() - trozo.size();
                    trozo = p > corte ? trozo.substr(0, p - corte) : std::string();
                    fin = true;
                    break;
                }
            }
            salida(trozo);
            ++r.tokens;
            if (fin || r.tokens >= limite) break;
            if (!forzados.empty()) break;  // tras un repaso, lo que quedaba del borrador ya no vale
        }
        return !fin && r.tokens < limite;
    }

    // Genera hasta `limite` tokens.  Cada paso evalúa [siguiente, borrador…] de una vez y acepta lo que coincide con
    // lo que el modelo habría elegido.
    template <typename F>
    void generar(int limite, const std::vector<std::string> & stops, Respuesta & r, F && salida, Repaso * repaso = nullptr) {
        const uint32_t n_ctx = contexto();
        llama_memory_t mem = llama_get_memory(ctx_);
        llama_tokens borrador;
        std::vector<llama_token> forzados;  // tokens que entran sin muestrear (el texto del repaso)
        common_prompt_checkpoint ck;
        bool ck_tgt = false, repeticion = false, de_engram = false;
        std::string crudo;
        bool fin = false;
        const auto t1 = std::chrono::steady_clock::now();
        while (r.tokens < limite && !fin) {
            if (hay_que_parar()) { r.parada = true; break; }
            const size_t n_past = en_cache_.size();
            if (n_past + 2 >= n_ctx) { r.cortada = true; break; }

            const auto t_paso = std::chrono::steady_clock::now();
            if (spec_ && adaptar_ && control_.apagar_del_todo && borrador.empty()) quitar_mtp();
            const bool forzando = !forzados.empty();
            const bool adivinar = spec_ && (!adaptar_ || control_.on) && !forzando;
            // 📖 El diccionario Engram propone cuando la especulativa no tiene nada (no con la cabeza MTP: su estado va
            // con sus propios borradores).  Si apenas acierta, se deja y se vuelve a probar de vez en cuando.
            const bool con_engram = !forzando && !repeticion && ctx_dft_ == nullptr && engram_.usar() && (!spec_ || !adaptar_ || control_.on);
            if (borrador.empty() && (adivinar || con_engram)) {
                ck.update_pos((int64_t) n_past, llama_memory_seq_pos_min(mem, 0), llama_memory_seq_pos_max(mem, 0));
                int n_max = std::min<int>((int) n_ctx - (int) n_past - 2, limite - r.tokens - 1);
                if (adivinar) {
                    common_speculative_get_draft_params(spec_, 0) = {
                        /* .drafting = */ true,
                        /* .n_max    = */ std::max(0, n_max),
                        /* .pos0     = */ (llama_pos) n_past,
                        /* .id_last  = */ siguiente_,
                        /* .prompt   = */ &en_cache_,
                        /* .result   = */ &borrador,
                    };
                    common_speculative_draft(spec_);
                }
                de_engram = false;
                if (borrador.empty() && con_engram && n_max > 0) {
                    borrador = engram_borrador(en_cache_, siguiente_, std::min(n_max, kBorradorEngram),
                                               [&](int32_t t) {  // (las posiciones de una imagen no son tokens)
                                                   return t >= 0 && t < llama_vocab_n_tokens(vocab_) ? common_token_to_piece(ctx_, t, false)
                                                                                                      : std::string();
                                               },
                                               [&](const std::string & x) { return common_tokenize(vocab_, x, false, false); });
                    de_engram = !borrador.empty();
                }
                ck_tgt = !borrador.empty() && necesita_ckpt(rm_tgt_, borrador.size(), ctx_);
                if (ck_tgt) ck.update_tgt(ctx_, 0, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
                if (ctx_dft_) llama_memory_seq_rm(llama_get_memory(ctx_dft_), 0, (llama_pos) n_past, -1);
            }

            lote_->clear();
            lote_->add(siguiente_, (llama_pos) n_past, 0, true);
            for (size_t k = 0; k < borrador.size(); ++k) lote_->add(borrador[k], (llama_pos) (n_past + 1 + k), 0, true);
            if (!decodificar_lote(r.error)) { recortar_memoria(0); break; }

            if (forzando) {  // el siguiente token ya está decidido: entra tal cual
                const llama_token t = forzados.front();
                forzados.erase(forzados.begin());
                common_sampler_accept(smpl_, t, true);
                if (spec_) common_speculative_accept(spec_, 0, 0);
                if (!emitir_ids({t}, stops, crudo, fin, r, limite, salida, nullptr, forzados)) break;
                recortar_memoria(en_cache_.size());
                continue;
            }

            common_sampler * guardado = ck_tgt ? common_sampler_clone(smpl_) : nullptr;
            const size_t n_borr = borrador.size();
            std::vector<llama_token> ids = common_sampler_sample_and_accept_n(smpl_, ctx_, borrador);
            if (ids.empty()) { r.error = "sampling returned nothing"; if (guardado) common_sampler_free(guardado); break; }

            const bool era_repeticion = repeticion;
            if (!repeticion) {
                r.propuestos += (int) n_borr;
                r.aceptados += (int) (ids.size() - 1);
            }
            if (ck_tgt && ids.size() - 1 < n_borr) {
                // Aceptación parcial y memoria que no se puede recortar: se vuelve al estado anterior al borrador y se
                // repite con lo aceptado (es determinista: el muestreador también vuelve atrás).
                ck.load_tgt(ctx_, 0, LLAMA_STATE_SEQ_FLAGS_PARTIAL_ONLY);
                llama_memory_seq_rm(mem, 0, ck.pos_max + 1, -1);
                if (ctx_dft_) llama_memory_seq_rm(llama_get_memory(ctx_dft_), 0, ck.pos_max + 1, -1);
                common_sampler_free(smpl_);
                smpl_ = guardado;
                borrador = std::move(ids);
                ck_tgt = false;  // el reintento se acepta entero
                repeticion = true;
                continue;
            }
            repeticion = false;
            if (guardado) common_sampler_free(guardado);
            // (un borrador del diccionario no es de ninguna de las de llama.cpp: para ellas, nada aceptado)
            if (spec_) common_speculative_accept(spec_, 0, de_engram ? 0 : (uint16_t) (ids.size() - 1));
            if (de_engram && !era_repeticion) engram_.anotar((int) n_borr, (int) (ids.size() - 1));
            if (spec_ && adaptar_)
                control_.anotar((int) ids.size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t_paso).count());
            // Una cabeza MTP buena acierta el 60-80% de sus tokens; si esta no llega ni al 25% (cabeza de otro modelo,
            // muy mal cuantizada...) solo gasta tiempo: fuera, aunque los n-gramas estén ganando por su cuenta.
            if (ctx_dft_ && !era_repeticion && n_borr > 0 && n_borr <= (size_t) sp_.draft.n_max) {
                mtp_propuestos_ += (int) n_borr;
                mtp_aceptados_ += (int) (ids.size() - 1);
                if (adaptar_ && mtp_propuestos_ >= 60 && mtp_aceptados_ * 4 < mtp_propuestos_) control_.apagar_del_todo = true;
            }

            emitir_ids(ids, stops, crudo, fin, r, limite, salida, repaso, forzados);
            borrador.clear();
            // Quita el KV de lo rechazado o de lo que va tras el fin.  Si la memoria no lo permite se vuelve a un
            // estado coherente (checkpoint o vacía) y, si aún quedaba por generar, se para.
            const size_t antes = en_cache_.size();
            if (recortar_memoria(antes) < antes && !fin) {
                r.error = "couldn't undo the draft; the next answer will reread the context";
                break;
            }
        }
        r.segundos = std::chrono::duration<double>(std::chrono::steady_clock::now() - t1).count();
        r.tok_s = r.segundos > 0 ? r.tokens / r.segundos : 0;
    }
};

}  // namespace cece
