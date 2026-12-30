// servidor.hpp - 🌐 «cece servir»: entorno de ejecución de IA local.
//
//   · API compatible con OpenAI (/v1/chat/completions, /v1/responses, /v1/models) y con Anthropic (/v1/messages), con
//     streaming de tokens y llamadas a herramientas: sirve para VS Code, OpenCode, Codex, Claude Code…
//   · Panel web en / para controlarlo todo: monitor, chat, modelos y descargas, historial, ajustes, memoria, agentes
//     y documentos.
//   · Los modelos se cargan al pedirlos (locales con el motor propio, llama.cpp o el externo; o por API key) y se
//     descargan solos cuando hace falta sitio.
//   · 🧠 Caché de contexto por conversación: el contexto (K/V y estado recurrente) de cada conversación espera en la
//     RAM mientras se atiende a otra, y al volver no se relee el prompt.
//
// Se incluye al final de cece-local-ai-run.cpp: usa sus funciones para abrir modelos.
#pragma once

#include "agente_equipo.hpp"
#include "agentes.hpp"
#include "api_ia.hpp"
#include "claves_api.hpp"
#include "continuar.hpp"
#include "mcp.hpp"
#include "mcp_cliente.hpp"
#include "integrar.hpp"
#include "internet.hpp"
#include "al_dia.hpp"
#include "monitor.hpp"
#include "hechos.hpp"
#include "movil.hpp"
#include "notas.hpp"
#include "optimizar.hpp"
#include "panel_web.hpp"
#include "titulos.hpp"
#include "repos_poner.hpp"
#include "tunel.hpp"
#include "voz.hpp"

#include <cpp-httplib/httplib.h>

#include <condition_variable>
#include <list>
#include <regex>

namespace cece {

// ------------------------------------------------------------------ los motores, con una sola forma
class MotorServidor {
  public:
    virtual ~MotorServidor() = default;
    virtual Respuesta responder(const std::vector<Mensaje> & m, const std::string & sistema, const NivelPensar & n, int max_tokens,
                                int & olvidados) = 0;
    virtual std::string descripcion() const = 0;
    virtual std::string estadisticas() const { return ""; }
    virtual jsonv metricas() const { return jsonv::object(); }
    virtual uint32_t contexto() const = 0;
    virtual int tokens_de(const std::string & t) const = 0;
    virtual bool guardar_ram(std::vector<uint8_t> & b, size_t max_bytes) = 0;
    virtual size_t cargar_ram(const std::vector<uint8_t> & b) = 0;
    virtual void muestreo(double temp, double top_p) = 0;  // < 0: el de siempre
    virtual const char * tipo() const = 0;                 // "cece", "llama", "externo", "api"
    virtual bool concurrente() const { return false; }     // 🚦 atiende varias peticiones a la vez (lote continuo)
    virtual bool ve_imagenes() const { return false; }     // 🖼 entiende capturas de pantalla (modo agente)
    virtual void olvidar_charla(const std::string &) {}    // 📌 lo que guardara leído de ella
    virtual jsonv lote() const { return jsonv(); }
    virtual long limite_peticion() const { return 0; }     // ☁️ los tokens por petición que deja el plan de la empresa (0: no se sabe)
    bool local() const { return std::string(tipo()) != "api"; }
};

template <class M> class Adaptador : public MotorServidor {
  public:
    Adaptador(const char * tipo) : tipo_(tipo) {}
    M m;
    std::string desc;
    void fijar_base() { base_ = m.muestreo; }

    Respuesta responder(const std::vector<Mensaje> & v, const std::string & s, const NivelPensar & n, int max_tokens, int & olv) override {
        if constexpr (std::is_same_v<M, MotorRemoto>) {
            // ☁️ Por API no hay por qué esperar turno: cada petición va con su copia (el título de un chat no para al siguiente mensaje).
            M mio;
            {
                std::lock_guard<std::mutex> l(mu_api_);
                mio = m;
            }
            if (g_temp_hilo >= 0) { mio.muestreo.temp = (float) g_temp_hilo; mio.muestreo.temp_usuario = true; mio.rehacer_muestreo(); }
            if (g_top_p_hilo >= 0) mio.muestreo.top_p = (float) g_top_p_hilo;
            const Respuesta r = mio.responder(v, s, n, max_tokens, olv);
            std::lock_guard<std::mutex> l(mu_api_);
            if (m.destino().modelo.empty() && !mio.destino().modelo.empty() && g_temp_hilo < 0 && g_top_p_hilo < 0) m = mio;  // (ya sabe cuál es el mejor de los que ve tu clave)
            return r;
        }
        const Respuesta r = m.responder(v, s, n, max_tokens, olv);
        if constexpr (std::is_same_v<M, MotorCece>) if (r.error.empty() && !m.en_lote()) velocidad::apuntar(clave_vel, "cece", r.tok_s, r.tokens);
        return r;
    }
    std::string clave_vel;  // (📈 para apuntar a cuánto escribe el motor propio con este modelo; los que van aparte se lo apuntan ellos)
    std::string descripcion() const override { return desc; }
    std::string estadisticas() const override {
        if constexpr (std::is_same_v<M, MotorCece>) return m.estadisticas();
        return "";
    }
    jsonv metricas() const override {
        if constexpr (std::is_same_v<M, MotorCece>) return m.metricas_json();
        return jsonv::object();
    }
    void olvidar_charla(const std::string & c) override {
        if constexpr (std::is_same_v<M, MotorFast>) m.olvidar(c);
        else (void) c;
    }
    uint32_t contexto() const override { return m.contexto(); }
    int tokens_de(const std::string & t) const override { return m.tokens_de(t); }
    bool guardar_ram(std::vector<uint8_t> & b, size_t max_bytes) override { return m.guardar_estado_ram(b, max_bytes); }
    size_t cargar_ram(const std::vector<uint8_t> & b) override { return m.cargar_estado_ram(b); }
    void muestreo(double temp, double top_p) override {
        Muestreo x = base_;
        if (temp >= 0) { x.temp = (float) temp; x.temp_usuario = true; }
        if (top_p >= 0) x.top_p = (float) top_p;
        if (x.temp == m.muestreo.temp && x.top_p == m.muestreo.top_p && x.temp_usuario == m.muestreo.temp_usuario) return;
        m.muestreo = x;
        m.rehacer_muestreo();
    }
    const char * tipo() const override { return tipo_; }
    bool ve_imagenes() const override { return m.ve_imagenes(); }
    long limite_peticion() const override {
        if constexpr (std::is_same_v<M, MotorRemoto>) return m.limite_peticion();
        return 0;
    }
    bool concurrente() const override {
        if constexpr (std::is_same_v<M, MotorCece>) return m.en_lote();
        return std::is_same_v<M, MotorRemoto>;
    }
    jsonv lote() const override {
        if constexpr (std::is_same_v<M, MotorCece>) {
            if (!m.en_lote()) return jsonv();
            const auto e = m.estadisticas_lote();
            return {{"huecos", e.huecos}, {"activos", e.activos}, {"esperando", e.esperando}, {"pasos", e.pasos}, {"tokens", e.tokens},
                    {"juntos_medio", std::round(e.juntos_medio() * 100) / 100}, {"max_juntos", e.max_juntos},
                    {"reutilizados", e.reutilizados}, {"compartidos", e.compartidos}, {"leidos", e.tokens_leidos}};
        }
        return jsonv();
    }

  private:
    const char * tipo_;
    Muestreo base_;
    std::mutex mu_api_;
};

// ------------------------------------------------------------------ un modelo cargado
struct RanuraKV {
    std::vector<uint8_t> datos;
    uint64_t uso = 0;
    std::string titulo;
};

struct ModeloCargado {
    std::string id;
    uint64_t version = 0;  // con qué ajustes del motor se abrió (ver recargar_ajustes)
    std::unique_ptr<MotorServidor> motor;
    std::mutex mu;  // una petición a la vez en cada motor (salvo los concurrentes)
    std::mutex mu_met;  // las métricas
    // 🧠 Caché de contexto: qué conversación está ahora en el motor, y las demás en la RAM.
    uint64_t conv = 0;
    std::string titulo_conv;
    std::map<uint64_t, RanuraKV> ranuras;
    uint64_t reloj = 0;
    std::atomic<int> en_cola{0}, por_empezar{0};  // en marcha o esperando su turno · admitidas que aún no han llegado ahí
    bool ocupado() const { return en_cola.load() + por_empezar.load() > 0; }
    std::chrono::steady_clock::time_point ultimo_uso = std::chrono::steady_clock::now();
    // métricas
    uint64_t peticiones = 0, tok_salida = 0, tok_entrada = 0, tok_reutilizados = 0, kv_ram = 0, kv_cambios = 0;
    double segundos = 0, ultimo_tok_s = 0, ultima_lectura = 0;

    size_t bytes_ranuras() const {
        size_t s = 0;
        for (const auto & [k, r] : ranuras) s += r.datos.size();
        return s;
    }
};

// Huella de una conversación: sus instrucciones y su primer mensaje (los clientes reenvían la historia entera).
inline uint64_t huella_conversacion(const std::string & modelo, const PeticionIA & p) {
    uint64_t h = 1469598103934665603ull;
    auto mezclar = [&](const std::string & s) {
        for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
        h = (h ^ 0x1f) * 1099511628211ull;
    };
    mezclar(modelo);
    mezclar(p.usuario);
    mezclar(p.charla);
    mezclar(p.sistema.substr(0, 4096));
    mezclar(p.cambia.substr(0, 4096));
    for (const auto & m : p.mensajes)
        if (m.rol == "user") { mezclar(m.texto.substr(0, 4096)); break; }
    return h;
}

// Quien recibe lo que se genera (cada API lo escribe a su manera).
struct Emisor {
    virtual ~Emisor() = default;
    virtual void razon(const std::string &) {}
    virtual void texto(const std::string &) {}
    virtual bool vivo() { return true; }
};

// Escribe eventos SSE (text/event-stream) al cliente.
struct EmisorSSE : Emisor {
    httplib::DataSink * sink = nullptr;
    std::atomic<bool> ok{true};
    std::mutex mu_envio;  // (el chat del panel escribe también desde el hilo del latido)
    std::atomic<int64_t> ultimo{0};
    void enviar(const std::string & datos) {
        std::lock_guard<std::mutex> l(mu_envio);
        if (!ok) return;
        ok = sink->write(datos.data(), datos.size());
        ultimo = segundos_unix();
    }
    void evento(const char * nombre, const jsonv & d) {
        enviar(std::string("event: ") + nombre + "\ndata: " + d.dump(-1, ' ', false, jsonv::error_handler_t::replace) + "\n\n");
    }
    virtual void dato(const jsonv & d) { enviar("data: " + d.dump(-1, ' ', false, jsonv::error_handler_t::replace) + "\n\n"); }
    bool vivo() override { return ok && sink->is_writable(); }
};

// El chat del panel y del móvil.  📡 Si se corta la conexión (el móvil se bloquea, cambias de Wi-Fi, cierras la pestaña), la
// respuesta sigue aquí hasta acabar y se guarda en el chat: al volver, está entera.  La para el botón de parar, otro mensaje
// nuevo o 20 minutos sin nadie.  Un agente que maneja el ordenador, no: sin nadie delante, se para.
struct CorridaChat {
    std::atomic<bool> parar{false};
    uint64_t numero = 0;
    // 🗣 Lo que le dices mientras trabaja: deja lo que estaba escribiendo, lo lee y sigue con eso.
    std::atomic<bool> interrumpir{false};
    std::mutex mu;
    std::string dicho;
    void decir(const std::string & t) {
        std::lock_guard<std::mutex> l(mu);
        dicho += (dicho.empty() ? "" : "\n") + t;
        interrumpir = true;
    }
    std::string tomar() {
        std::lock_guard<std::mutex> l(mu);
        interrumpir = false;
        std::string t;
        t.swap(dicho);
        return t;
    }
};
struct EmisorPanel : EmisorSSE {
    std::shared_ptr<CorridaChat> corrida;
    const std::atomic<uint64_t> * ultima = nullptr;  // el número del último mensaje que llegó al panel
    bool seguir = false;                              // puede acabar sin nadie al otro lado
    std::atomic<bool> con_estado{false}, fin{false};
    std::atomic<int64_t> pensando{0};                 // desde cuándo se espera el primer token
    std::atomic<int64_t> espera_api{0};               // ☁️ hasta cuándo ha pedido esperar la empresa (límite por minuto)
    int64_t sin_nadie = 0;
    std::thread latido;

    void quitar_estado() {
        pensando = 0;
        if (con_estado.exchange(false)) dato({{"tipo", "estado"}, {"texto", ""}});
    }
    void razon(const std::string & s) override { quitar_estado(); dato({{"tipo", "razon"}, {"texto", s}}); }
    void texto(const std::string & s) override { quitar_estado(); dato({{"tipo", "texto"}, {"texto", s}}); }
    bool vivo() override {
        if (corrida && (corrida->parar || corrida->interrumpir)) return false;
        if (EmisorSSE::vivo()) return true;
        ok = false;
        if (!seguir) return false;
        const int64_t ya = segundos_unix();
        if (sin_nadie == 0) {
            sin_nadie = ya;
            std::printf("%s📡 The panel went away: the answer goes on, and it will be in the chat.%s\n", TENUE, RESET);
        }
        return ya - sin_nadie < 20 * 60 && !(ultima && corrida && ultima->load() != corrida->numero);
    }
    // 💓 Cada pocos segundos: que se vea que trabaja (leer un mensaje largo puede tardar) y que la conexión no se duerma.
    void latir() {
        ultimo = segundos_unix();
        latido = std::thread([this] {
            for (int i = 0; !fin; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                if (i % 8 != 0 || fin) continue;
                const int64_t ya = segundos_unix(), desde = pensando;
                if (const int64_t hasta = espera_api; hasta > ya) {
                    con_estado = true;
                    dato({{"tipo", "estado"}, {"texto", "⏳ Your plan's limit per minute was reached: going on in " + std::to_string(hasta - ya) + " s"}});
                } else if (desde > 0 && ya - desde >= 4) {
                    con_estado = true;
                    dato({{"tipo", "estado"}, {"texto", "⏳ Reading the conversation… " + std::to_string(ya - desde) + " s"}});
                    if (pensando == 0) quitar_estado();
                } else if (ya - ultimo >= 15) enviar(": ping\n\n");
            }
        });
    }
    void acabar() {
        fin = true;
        if (latido.joinable()) latido.join();
    }
    ~EmisorPanel() override { acabar(); }
};


// ------------------------------------------------------------------ descargas en segundo plano
struct Descarga {
    int id = 0;
    bool mudanza = false;                              // 💽 no baja nada: lleva el modelo a otro disco
    std::atomic<bool> parar{false};
    std::string modelo, cuant, estado = "en marcha";  // en marcha | hecha | error
    std::string registro;                              // la salida de «instalar» (lo último)
    double progreso = 0;                               // 0..100 (si se sabe)
    std::string empezada;
};

inline bool nombre_seguro(const std::string & s, size_t max = 200) {
    if (s.empty() || s.size() > max) return false;
    for (unsigned char c : s)
        if (!(std::isalnum(c) || c == '.' || c == '_' || c == '-' || c == ':' || c == '/' || c == '+' || c == '@')) return false;
    return s.find("..") == std::string::npos;
}

inline std::string comillas_shell(const std::string & x) {
#if defined(_WIN32)
    return "\"" + x + "\"";  // (solo se usa con nombres seguros: sin comillas ni espacios)
#else
    std::string r = "'";
    for (char c : x) r += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return r + "'";
#endif
}

// ------------------------------------------------------------------ el servidor
struct OpcionesServidor {
    std::string host = "127.0.0.1";
    int puerto = 8080;
    std::string clave;          // API key que deben mandar los clientes (vacía: ninguna; obligatoria fuera de localhost)
    std::string modelo;         // el de por defecto
    int max_locales = 1;        // modelos locales cargados a la vez
    size_t ram_ranuras = 0;     // bytes para la caché de contexto (0: un tercio de la RAM libre)
    int max_ranuras = 16;
    int paralelo = 1;           // 🚦 conversaciones a la vez con el motor propio (lote continuo); 1: de una en una
    int max_cola = 32;          // peticiones en marcha o esperando por modelo; más: 503 «ocupado» (con Retry-After)
    bool abrir_panel = false;
    bool como_app = false;      // 🪟 el panel en una ventana propia (Chrome/Chromium/Edge en modo app), sin barras
};

class Servidor {
  public:
    Servidor(const Args & a, const Equipo & e, OpcionesServidor o) : a_(a), e_(e), o_(std::move(o)), monitor_(e) {
        token_panel_ = id_aleatorio("", 32);
        // 🪟 La app de Windows (cece-app.exe) arranca el servidor con su token: con él le pide que pare de forma ordenada.
        if (const std::string t = entorno("CECE_PANEL_TOKEN"); t.size() >= 16) token_panel_ = t;
        agentes_.cargar();
    }

    int correr() {
        if (!es_local(o_.host) && o_.clave.empty() && !ClavesApi::una().hay()) {
            std::printf("%s✗ To listen beyond this computer (%s) you need an API key: create one with «cece-local-ai-run api-keys create NAME» "
                        "(or in the panel: Settings → API keys), or pass --clave TEXT%s\n", ROJO, o_.host.c_str(), RESET);
            return 1;
        }
        rutas();
        srv_.set_read_timeout(600, 0);
        srv_.set_write_timeout(600, 0);
        srv_.set_payload_max_length(64 * 1024 * 1024);
        if (!srv_.bind_to_port(o_.host, o_.puerto)) {
            std::printf("%s✗ I can't listen on %s:%d (is it in use? try --port 8081)%s\n", ROJO, o_.host.c_str(), o_.puerto, RESET);
            return 1;
        }
        const std::string base = "http://" + (o_.host == "0.0.0.0" ? std::string("127.0.0.1") : o_.host) + ":" + std::to_string(o_.puerto);
        std::printf("\n%s🌐 cece-local-ai-run %s serving%s\n", NEGRITA, kVersion, RESET);
        std::printf("   %sPanel%s          %s%s/%s\n", NEGRITA, RESET, CIAN, base.c_str(), RESET);
        std::printf("   %sOpenAI%s         %s%s/v1%s   (chat/completions, responses, models)\n", NEGRITA, RESET, CIAN, base.c_str(), RESET);
        std::printf("   %sAnthropic%s      %s%s%s      (v1/messages)\n", NEGRITA, RESET, CIAN, base.c_str(), RESET);
        std::printf("   %sModel%s          %s\n", NEGRITA, RESET, modelo_defecto().empty() ? "(none installed: install one from the panel)" : modelo_defecto().c_str());
        std::printf("   %sAPI key%s        %s\n", NEGRITA, RESET, o_.clave.empty() ? "none (this computer only)" : "required (Authorization: Bearer … or x-api-key)");
        // 📱 El móvil por la Wi-Fi (un servidor aparte, en la red de casa; sin vincular no deja hacer nada).
#if defined(_WIN32)
        // 🛡️ Abierto como administrador, el móvil no controla el PC (ver movil::sin_control).
        if (!a_.tiene("--sin-movil") && movil::sin_control())
            std::printf("   %s🛡️  Cece runs as administrator: from the phone, the library and the chat work, but not the console, the apps or the "
                        "agents (they would be administrator too).%s\n", AMARILLO, RESET);
#endif
        if (!a_.tiene("--sin-movil")) {
            movil::ServidorMovil::Opciones mo;
            mo.puerto = (int) a_.num("--movil-puerto", 8090);
            mo.puerto_panel = o_.puerto;
            mo.token_panel = token_panel_;
            mo.biblioteca = a_.str("--biblioteca", "").empty() ? carpeta_usuario() / "biblioteca" : ruta(a_.str("--biblioteca"));
            mo.version = kVersion;
            mo.vida = vida_;
            mo.usar = [] { optimizar::despierto(); };
            auto m = std::make_unique<movil::ServidorMovil>();
            std::string err;
            if (m->arrancar(mo, err)) {
                movil_ = std::move(m);
                std::printf("   %sPhone%s          %s%s%s   (code %s; the QR code is in the panel: 📱 Phone)\n", NEGRITA, RESET, CIAN, movil_->url().c_str(), RESET,
                            movil_->vinculos().codigo().c_str());
            } else {
                std::printf("   %sPhone%s          %s(%s)%s\n", NEGRITA, RESET, TENUE, err.c_str(), RESET);
            }
        }
        std::printf("   %sConnect tools:%s cece-local-ai-run integrate --auto (Claude Code, Codex, OpenCode, VS Code, Aider)\n", TENUE, RESET);
        std::printf("   %sCtrl+C to stop.%s\n\n", TENUE, RESET);
        std::fflush(stdout);
        g_servidor_activo = this;
        if (o_.abrir_panel) { if (o_.como_app) abrir_como_app(base + "/"); else abrir_navegador(base + "/"); }
        // Vigía de la parada ordenada (el manejador de la señal solo marca; aquí se para de verdad).
        std::atomic<bool> fin{false};
        std::thread vigia([&] {
            unsigned vueltas = 0;
            while (!fin.load()) {
                if (g_salir_servidor.load()) {
                    std::printf("\n%s⏹  Stopping: no more requests, cutting the running ones (Ctrl+C again: quit right away)…%s\n", AMARILLO, RESET);
                    std::fflush(stdout);
                    parando_ = true;
                    g_parar = true;
                    srv_.stop();
                    break;
                }
                // 🔄 ¿Hay versión nueva?  A los tres minutos y luego cada media hora (de verdad se mira cada seis), si no hay nadie esperando nada.
                if (vueltas % 12000 == 1200 && monitor_.activas == 0) al_dia::quizas(minus(ajustes().str("--actualizar", "auto")));
                if (++vueltas % 200 == 0) { oido_.soltar(std::chrono::minutes(10)); habla_.soltar(std::chrono::minutes(10)); }  // 🎤 la memoria de la voz, si no se usa
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
            }
        });
        srv_.listen_after_bind();
        fin = true;
        vigia.join();
        ClienteMCP::uno().parar();
        for (auto & t : tuneles_) t.cerrar();
        if (movil_) movil_->parar();
        for (auto & d : descargas_) d->parar = true;
        for (auto & h : mudanzas_) h.join();
        { std::lock_guard<std::mutex> l(mu_adelanta_); if (adelanta_.joinable()) adelanta_.join(); }
        {
            std::lock_guard<std::mutex> l(mu_pool_);
            cargados_.clear();  // (los motores se cierran en orden: lote, gráfica, memoria)
        }
        g_servidor_activo = nullptr;
        if (parando_) std::printf("%s✓ Stopped.%s\n", VERDE, RESET);
        return 0;
    }
    void parar() { srv_.stop(); }

    static inline Servidor * g_servidor_activo = nullptr;

  private:
    // ⚙️ Los ajustes y las gráficas de ahora: cambian desde el panel con Cece abierto (se leen con ajustes() y equipo_de_ahora()).
    mutable std::mutex mu_aj_;
    Args a_;
    Equipo e_;
    std::atomic<uint64_t> version_motor_{1}, version_equipo_{1};
    std::string cargando_, avance_;  // el modelo que se está abriendo y por dónde va
    int64_t cargando_desde_ = 0;
    Args ajustes() const { std::lock_guard<std::mutex> l(mu_aj_); return a_; }
    Equipo equipo_de_ahora() const { std::lock_guard<std::mutex> l(mu_aj_); return e_; }

    std::mutex mu_carga_;       // abrir un modelo de este equipo: de uno en uno.  Lo de aquí debajo es suyo.
    Equipo e_ahora_ = e_;       // con la memoria libre de cuando se abrió el último modelo
    uint64_t version_vista_ = 1;
    std::chrono::steady_clock::time_point optimizado_ = std::chrono::steady_clock::now();  // (al arrancar ya se hizo)
    OpcionesServidor o_;
    std::atomic<bool> parando_{false};
    std::atomic<uint64_t> rechazadas_{0}, errores_{0}, peticiones_{0};
    httplib::Server srv_;
    tunel::Tunel tuneles_[2];        // 🌍 [0] casa, [1] Internet
    std::unique_ptr<movil::ServidorMovil> movil_;  // 📱 el del móvil (si está encendido)
    Monitor monitor_;
    std::string token_panel_;
    Agentes agentes_;
    Rag rag_;

    std::mutex mu_paradas_;     // 🚫 las gráficas que no van (ver paradas_json)
    jsonv paradas_;
    std::chrono::steady_clock::time_point paradas_de_{};

    std::mutex mu_pool_;        // la lista de modelos abiertos (nunca mientras se abre uno: el panel la mira cada segundo)
    std::map<std::string, std::shared_ptr<ModeloCargado>> cargados_;
    std::set<std::string> mudando_;   // 💽 archivos que se están llevando a otro disco
    enum class Ojos { Quedarse, Mirar };  // (abierto con su visión para contestar, o solo para mirar una imagen y volver)
    std::map<std::string, Ojos> ver_;  // 👁 modelos que hay que abrir con su visión (llegó una imagen)
    std::set<std::string> sin_ojos_;  // los que no pudieron (no se intenta con cada mensaje)
    std::mutex mu_corridas_;
    std::map<std::string, std::shared_ptr<CorridaChat>> corridas_;  // 📡 respuestas del panel en marcha, por chat
    std::atomic<uint64_t> ultima_corrida_{0};
    std::string error_carga_;

    std::mutex mu_desc_;
    std::vector<std::shared_ptr<Descarga>> descargas_;
    movil::Medios medios_;  // 🎬 los vídeos y los archivos, en el panel
    movil::Veces veces_;
    const std::string vida_ = id_aleatorio("", 12), token_medios_ = id_aleatorio("", 40);
    voz::Escucha oido_;  // 🎤
    voz::Habla habla_;   // 🔊
    std::mutex mu_mudanza_;
    std::vector<std::thread> mudanzas_;  // 💽 (al parar Cece se cortan: lo copiado a medias se quita)

    // 🔐 Permisos pendientes (el panel contesta con /api/permiso).
    struct Permiso {
        int estado = 0;  // 0 esperando, 1 sí, 2 no
        bool siempre = false;
    };
    std::mutex mu_perm_;
    std::condition_variable cv_perm_;
    std::map<std::string, Permiso> permisos_;

    // ❓ Preguntas del agente que controla el equipo (el panel contesta con /api/respuesta).
    std::map<std::string, std::pair<bool, std::string>> preguntas_;

    std::string preguntar_usuario(const std::string & q, EmisorSSE * em) {
        if (!em) return "(there's nobody to ask: decide what's most reasonable)";
        const std::string id = id_aleatorio("preg_", 16);
        {
            std::lock_guard<std::mutex> l(mu_perm_);
            preguntas_[id] = {false, ""};
        }
        em->dato({{"tipo", "pregunta"}, {"id", id}, {"texto", q}});
        std::unique_lock<std::mutex> l(mu_perm_);
        const auto fin = std::chrono::steady_clock::now() + std::chrono::minutes(30);
        while (!preguntas_[id].first && std::chrono::steady_clock::now() < fin) {
            cv_perm_.wait_for(l, std::chrono::milliseconds(500));
            if (!em->vivo() || parando_) break;
        }
        const auto r = preguntas_[id];
        preguntas_.erase(id);
        return r.first ? r.second : "(the user didn't answer: decide what's most reasonable)";
    }

    // 🎁 Lo que ha creado (una imagen, un vídeo, un .zip, una página) sale en el chat, para verlo y descargarlo.
    static void contar_hecho(const fs::path & p, const ConversacionAgente & conv, EmisorSSE & em) {
        const nlohmann::json h = hechos::apuntar(p, conv.chat);
        if (!h.is_object()) return;
        jsonv ev = jsonv::parse(h.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
        ev["tipo"] = "hecho";
        ev["clase"] = movil::tipo_de(p);
        em.dato(ev);
    }

    bool pedir_permiso(const std::string & nombre, const jsonv & args, ConversacionAgente & conv, bool admin = false) {
        if (!conv.emisor) return false;
        const std::string id = id_aleatorio("perm_", 16);
        {
            std::lock_guard<std::mutex> l(mu_perm_);
            if (!admin && conv.permisos && conv.permisos->count(nombre)) return true;  // «sí a todas» en esta conversación
            permisos_[id] = Permiso{};
        }
        conv.emisor->dato({{"tipo", "permiso"}, {"id", id}, {"nombre", nombre}, {"args", args}, {"admin", admin}});
        std::unique_lock<std::mutex> l(mu_perm_);
        const auto fin = std::chrono::steady_clock::now() + std::chrono::minutes(10);
        while (permisos_[id].estado == 0 && !(!admin && conv.permisos && conv.permisos->count(nombre)) && std::chrono::steady_clock::now() < fin) {
            cv_perm_.wait_for(l, std::chrono::milliseconds(500));
            if (!conv.emisor->vivo() || parando_) break;
        }
        Permiso p = permisos_[id];
        permisos_.erase(id);
        if (p.estado == 0 && !admin && conv.permisos && conv.permisos->count(nombre)) p.estado = 1;  // (dijiste «sí a todas» a otro ayudante)
        if (p.estado == 1 && p.siempre && !admin && conv.permisos) conv.permisos->insert(nombre);
        return p.estado == 1;
    }

    // ---------------------------------------------------------------- utilidades
    static bool es_local(const std::string & h) { return h == "127.0.0.1" || h == "localhost" || h == "::1"; }

  public:
    static void abrir_navegador(const std::string & url) {
#if defined(_WIN32)
        ::cece::ejecutar({"cmd", "/c", "start", "", url});
#elif defined(__APPLE__)
        ::cece::ejecutar({"open", url});
#else
        ::cece::ejecutar({"xdg-open", url});
#endif
    }

  private:
    // 🪟 El panel en una ventana propia, sin barras ni pestañas: Chrome, Chromium o Edge con --app (si no hay, el navegador).
    static void abrir_como_app(const std::string & url) {
#if defined(_WIN32)
        ::cece::ejecutar({"cmd", "/c", "start", "", "msedge", "--app=" + url});
#elif defined(__APPLE__)
        for (const char * n : {"Google Chrome", "Microsoft Edge", "Chromium", "Brave Browser"}) {
            std::error_code ec;
            if (fs::exists(fs::path("/Applications") / (std::string(n) + ".app"), ec)) {
                ::cece::ejecutar({"open", "-na", n, "--args", "--app=" + url});
                return;
            }
        }
        abrir_navegador(url);
#else
        for (const char * n : {"google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "microsoft-edge", "brave-browser"})
            if (equipo::hay_programa(n)) {
                // (en segundo plano: el navegador no vuelve hasta que se cierra su ventana)
                ::cece::ejecutar({"sh", "-c", std::string(n) + " --app=\"$1\" >/dev/null 2>&1 &", "sh", url});
                return;
            }
        abrir_navegador(url);
#endif
    }

    std::string modelo_defecto() const {
        if (!o_.modelo.empty()) return o_.modelo;
        fs::path f;
        std::string id;
        bool en_cat = false;
        const std::string c = cargar_config().value("modelo", "");
        Destino d;
        if (!c.empty() && destino_de_texto(c, d)) return c;
        if (resolver_modelo(c, f, id, en_cat)) return id;
        return "";
    }

    // ¿Viene de este equipo (o de quien tenga la clave)?  Contra páginas web que intenten usar el servidor desde el
    // navegador: se comprueba el Host (rebinding de DNS) y, en la API del panel, un token que solo tiene el panel.
    bool host_valido(const httplib::Request & q) const {
        if (!es_local(o_.host) && (!o_.clave.empty() || ClavesApi::una().hay())) return true;
        std::string h = q.get_header_value("Host");
        const size_t dp = h.rfind(':');
        if (dp != std::string::npos && h.find(']') == std::string::npos) h = h.substr(0, dp);
        else if (!h.empty() && h[0] == '[') h = h.substr(1, h.find(']') - 1);
        return h.empty() || es_local(h) || h == o_.host;
    }
    // 🔑 The API: with --clave, that key; with keys made in the panel (or `api-keys create`), any of them.  From this
    // computer (loopback) no key is needed unless --clave was given (as before: it only listened here).
    static bool es_loopback(const std::string & ip) {
        return ip == "127.0.0.1" || ip == "::1" || ip == "::ffff:127.0.0.1" || empieza(ip, "127.");
    }
    bool clave_valida(const httplib::Request & q) const {
        std::string a = q.get_header_value("Authorization");
        if (empieza(a, "Bearer ")) a = a.substr(7);
        if (a.empty()) a = q.get_header_value("x-api-key");
        if (!o_.clave.empty() && iguales_seguro(a, o_.clave)) return true;
        if (!a.empty() && ClavesApi::una().valida(a)) return true;
        return o_.clave.empty() && es_loopback(q.remote_addr);
    }
    // The panel (and the phone server, which forwards from 127.0.0.1) only works from this computer: its token is
    // never handed to another device, even when the API listens on the network with keys.
    bool panel_valido(const httplib::Request & q) const {
        return es_loopback(q.remote_addr) && iguales_seguro(q.get_header_value("X-Cece-Token"), token_panel_);
    }

    static void responder_json(httplib::Response & r, const jsonv & j, int estado = 200) {
        r.status = estado;
        r.set_content(j.dump(-1, ' ', false, jsonv::error_handler_t::replace), "application/json; charset=utf-8");
    }
    static void error_openai(httplib::Response & r, int estado, const std::string & msg, const char * tipo = "invalid_request_error") {
        responder_json(r, {{"error", {{"message", msg}, {"type", tipo}}}}, estado);
    }
    static void error_anthropic(httplib::Response & r, int estado, const std::string & msg, const char * tipo = "invalid_request_error") {
        responder_json(r, {{"type", "error"}, {"error", {{"type", tipo}, {"message", msg}}}}, estado);
    }
    static bool leer_cuerpo(const httplib::Request & q, jsonv & j) {
        j = jsonv::parse(q.body, nullptr, false);
        if (j.is_discarded() || !j.is_object()) return false;
        // Un campo a null es como no mandarlo (muchos clientes mandan "max_tokens": null, "stream": null…).
        for (auto it = j.begin(); it != j.end();) it = it->is_null() ? j.erase(it) : std::next(it);
        return true;
    }

    // ---------------------------------------------------------------- modelos
    // El nombre que pide un cliente → el modelo de verdad.  "auto" lo elige el router; un nombre que no hay (p. ej.
    // «claude-sonnet-…» de Claude Code o «gpt-5» de Codex) usa el de por defecto.
    std::string resolver(const std::string & pedido, const PeticionIA * p, std::string * nota = nullptr) {
        std::string q = recortar(pedido);
        if (empieza(q, "agente:")) q = agentes_.modelo_de(q.substr(7), modelo_defecto());
        if (q.empty() || minus(q) == "auto" || minus(q) == "cece" || minus(q) == "default") {
            const std::string r = p ? router_elegir(*p) : "";
            if (!r.empty()) {
                if (nota) *nota = "picked by the router";
                return r;
            }
            return modelo_defecto();
        }
        Destino d;
        if (destino_de_texto(q, d)) return d.id();
        fs::path f;
        std::string id;
        bool en_cat = false;
        if (resolver_modelo(q, f, id, en_cat)) return q;
        if (nota) *nota = "«" + q + "» isn't there: using the default one";
        return modelo_defecto();
    }

    // Router: elige el modelo según la tarea (reglas de agentes.json; si no hay reglas, el de por defecto).
    std::string router_elegir(const PeticionIA & p) {
        std::string ultimo;
        for (auto it = p.mensajes.rbegin(); it != p.mensajes.rend(); ++it)
            if (it->rol == "user") { ultimo = it->texto; break; }
        const std::string elegido = agentes_.enrutar(ultimo, !p.herramientas.empty());
        if (elegido.empty()) return "";
        fs::path f;
        std::string id;
        bool en_cat = false;
        Destino d;
        if (destino_de_texto(elegido, d) || resolver_modelo(elegido, f, id, en_cat)) return elegido;
        return "";
    }

    std::unique_ptr<MotorServidor> abrir(const std::string & nombre, std::string & err) {
        Args a = ajustes();
        a.sueltos = {nombre};
        Destino d;
        if (destino_de_texto(nombre, d)) {  // ☁️ por API key
            std::string origen;
            const std::string clave = clave_de(*d.prov, &origen);
            if (!empresa_lista(*d.prov)) {
                err = es_nube_auto(d.prov) ? "Cloud Auto needs an API key: add one in «API keys» (Groq, Google, Cerebras, Mistral and OpenRouter have free ones)"
                                           : std::string("missing the API key of ") + d.prov->nombre + " (add it in «API keys», or: cece-local-ai-run keys set " + d.prov->id + ")";
                return nullptr;
            }
            auto x = std::make_unique<Adaptador<MotorRemoto>>("api");
            x->m.configurar(d, clave, a.str("--url"), 0);
            x->desc = x->m.descripcion();
            x->fijar_base();
            return x;
        }
        fs::path archivo;
        std::string id;
        bool en_cat = false;
        if (!resolver_modelo(nombre, archivo, id, en_cat)) {
            err = disco_que_falta(nombre);
            if (err.empty()) err = "«" + nombre + "» isn't installed";
            return nullptr;
        }
        bool con_ojos = false, solo_mirar = false;
        {
            std::lock_guard<std::mutex> l(mu_pool_);
            if (const auto it = ver_.find(nombre); it != ver_.end()) { con_ojos = true; solo_mirar = it->second == Ojos::Mirar; }
            if (mudando_.count(ruta_txt(archivo))) { err = "it's being moved to another disk: try again when it's done (Models → Downloads)"; return nullptr; }
        }
        if (con_ojos) {  // 👁 hay una imagen que mirar: con un motor que ve (el propio aún no)
            a.v["--vision"] = "siempre";
            const std::string m = minus(a.str("--motor", "auto"));
            if (solo_mirar || m == "cece" || m == "mixto" || m == "gigant-fast") a.v["--motor"] = "ik";
            if (solo_mirar) {  // (la imagen y su descripción: con poco contexto y sin adivinos, se abre antes y deja sitio a los pesos)
                a.v["--contexto"] = "8192";
                a.v["--especulativa"] = "no";
            }
        }
        // 🧹 La memoria de ahora, no la de cuando se abrió Cece: el reparto del modelo cuenta con ella.
        if (!a.tiene("--sin-optimizar")) {
            const auto t = std::chrono::steady_clock::now();
            if (t - optimizado_ > std::chrono::minutes(3)) {
                optimizar::contar(optimizar::hacer("", false), false);
                optimizado_ = std::chrono::steady_clock::now();
            }
        }
        if (version_vista_ != version_equipo_) {  // 🎮 se eligieron otras gráficas en el panel
            version_vista_ = version_equipo_;
            e_ahora_ = equipo_de_ahora();
        }
        avisar_gpus(e_ahora_, true);
        if (!g_perfil) {
            refrescar_memoria(e_ahora_);
            medir_sitio_otra_vez(e_ahora_);
        }
        const InfoModelo m = leer_gguf(archivo);
        if (!m.ok) { err = m.error; return nullptr; }
        // 👁 Con «vision si», un modelo con su proyector de imágenes lo calcula un motor que ve; ver agente_con_vision.
        std::string e_arch;
        if (!abrible(a, m, e_arch)) { err = e_arch; return nullptr; }
        Opciones opc = opciones_motor(a);
        bool sin_medir = false;
        Plan plan = planificar_para(a, m, e_ahora_, opc, sin_medir);
        if (usar_motor_externo(a, m)) {
            auto x = std::make_unique<Adaptador<MotorExterno>>("externo");
            if (x->m.cargar(m, plan, err, opciones_externo(a))) {
                x->desc = x->m.descripcion();
                x->fijar_base();
                return x;
            }
        }
        if (usar_motor_fast(a, m) && (o_.paralelo <= 1 || pide_fast(a))) {  // 🏁 MoE que no cabe entero en la gráfica
            auto y = std::make_unique<Adaptador<MotorFast>>("fast");
            if (cargar_fast(y->m, a, m, e_ahora_, plan)) { y->desc = y->m.descripcion(); y->fijar_base(); return y; }
            sin_fast(a);
        }
        if (pide_fast(a)) { err = solo_fast(m); return nullptr; }
        if (magnitude_por_sitio(a, m, true)) {  // 🌋 no cabe en la gráfica y la RAM
            auto y = std::make_unique<Adaptador<MotorMagnitude>>("magnitude");
            if (cargar_magnitude(y->m, a, m, e_ahora_, plan)) { y->desc = y->m.descripcion(); y->fijar_base(); return y; }
            a.v["--magnitude"] = "no";
        } else if (no_cabe_ni_con_magnitude(a, m)) a.v["--magnitude"] = "no";
        if (usar_motor_cece(a, m)) {
            auto x = std::make_unique<Adaptador<MotorCece>>("cece");
            if (x->m.cargar(m, plan, err, opciones_cece(a, &m, &e_ahora_))) {
                x->desc = x->m.descripcion() + x->m.resumen_lectura();
                x->clave_vel = velocidad::clave(m);
                if (!x->m.aviso_lectura().empty()) std::printf("%s⚠ %s%s\n", AMARILLO, x->m.aviso_lectura().c_str(), RESET);
                std::string aviso;
                if (o_.paralelo > 1 && x->m.activar_lote(o_.paralelo, aviso))
                    x->desc += fmt(" · 🚦 continuous batching: %d chats at once", o_.paralelo) + (aviso.empty() ? "" : " (" + aviso + ")");
                x->fijar_base();
                return x;
            }
            std::printf("%s⚠ %s → going on with %s%s\n", AMARILLO, err.c_str(), nombre_motor_local(a, m), RESET);
            err.clear();
            if (magnitude_disponible() && magnitude_sabe(m.arch) && minus(a.str("--magnitude", "auto")) != "no") {
                auto y = std::make_unique<Adaptador<MotorMagnitude>>("magnitude");
                if (cargar_magnitude(y->m, a, m, e_ahora_, plan)) { y->desc = y->m.descripcion(); y->fijar_base(); return y; }
            }
            if (ik_servidor_disponible()) {
                auto y = std::make_unique<Adaptador<MotorIk>>("ik");
                if (cargar_ik(y->m, a, m, e_ahora_, plan)) { y->desc = y->m.descripcion(); y->fijar_base(); return y; }
            }
        } else {
            bool probar_ik = usar_motor_ik(a, m);
            if (usar_motor_magnitude(a, m)) {
                auto y = std::make_unique<Adaptador<MotorMagnitude>>("magnitude");
                if (cargar_magnitude(y->m, a, m, e_ahora_, plan)) { y->desc = y->m.descripcion(); y->fijar_base(); return y; }
                probar_ik = ik_tras_magnitude(a, m);
            }
            if (probar_ik) {
                auto y = std::make_unique<Adaptador<MotorIk>>("ik");
                if (cargar_ik(y->m, a, m, e_ahora_, plan)) { y->desc = y->m.descripcion(); y->fijar_base(); return y; }
            }
        }
        if (sin_medir) plan = planificar(m, e_ahora_, opc);
        auto x = std::make_unique<Adaptador<Motor>>("llama");
        if (!x->m.cargar(m, plan, err)) return nullptr;
        x->desc = "llama.cpp " + std::string(CECE_LLAMA_TAG) + " · " + m.arch + " · " + m.tipo_principal + " · context " + std::to_string(x->m.contexto());
        x->fijar_base();
        return x;
    }

    // El modelo ya abierto (con los ajustes de ahora), o nada.  Uno abierto antes de cambiar un ajuste del motor ya no vale: se vuelve
    // a abrir, salvo que esté respondiendo.  (Con mu_pool_ cogido.)
    std::shared_ptr<ModeloCargado> abierto(const std::string & nombre) {
        const auto it = cargados_.find(nombre);
        if (it == cargados_.end()) return nullptr;
        const auto & mc = it->second;
        return !mc->motor->local() || mc->version == version_motor_ || mc->ocupado() ? mc : nullptr;
    }

    std::shared_ptr<ModeloCargado> obtener(const std::string & nombre, std::string & err) {
        {
            std::lock_guard<std::mutex> l(mu_pool_);
            if (auto mc = abierto(nombre)) return mc;
        }
        Destino d;
        const bool remoto = destino_de_texto(nombre, d);
        // Abrir uno grande puede tardar minutos: mientras, los demás esperan aquí, pero el panel y los modelos por API siguen.
        std::unique_lock<std::mutex> carga(mu_carga_, std::defer_lock);
        if (!remoto) {
            if (!carga.try_lock()) {
                if (g_al_cargar) g_al_cargar("⏳ Getting the model ready…");
                carga.lock();
            }
            std::vector<std::shared_ptr<ModeloCargado>> fuera;  // (se cierran al salir de aquí, sin parar la lista)
            {
                std::lock_guard<std::mutex> l(mu_pool_);
                if (auto mc = abierto(nombre)) return mc;  // (lo abrió otro mientras se esperaba)
                if (const auto it = cargados_.find(nombre); it != cargados_.end()) {
                    std::printf("%s⚙️  The settings changed: opening %s again%s\n", TENUE, nombre.c_str(), RESET);
                    fuera.push_back(it->second);
                    cargados_.erase(it);
                }
                // Sitio: si ya hay tantos locales como se permite, fuera el que lleve más tiempo sin usarse (y libre).
                for (;;) {
                    int locales = 0;
                    std::string viejo;
                    auto t = std::chrono::steady_clock::time_point::max();
                    for (auto & [k, mc] : cargados_) {
                        if (!mc->motor->local()) continue;
                        ++locales;
                        if (!mc->ocupado() && mc->ultimo_uso < t) { t = mc->ultimo_uso; viejo = k; }
                    }
                    if (locales < std::max(1, o_.max_locales) || viejo.empty()) break;
                    std::printf("%s⏏  Unloading %s from memory to load %s%s\n", TENUE, viejo.c_str(), nombre.c_str(), RESET);
                    fuera.push_back(cargados_[viejo]);
                    cargados_.erase(viejo);
                }
            }
        }
        std::printf("%s⏳ Loading %s…%s\n", TENUE, nombre.c_str(), RESET);
        std::fflush(stdout);
        auto mc = std::make_shared<ModeloCargado>();
        mc->id = nombre;
        mc->version = version_motor_;
        const auto contar = [this](const std::string & id, const std::string & t) {
            std::lock_guard<std::mutex> l(mu_aj_);
            if (id != cargando_) cargando_desde_ = segundos_unix();
            cargando_ = id;
            avance_ = t;
        };
        {
            struct AlSalir { std::function<void()> f; ~AlSalir() { if (f) f(); } } fin;  // (también si algo falla por el camino)
            if (!remoto) {
                contar(nombre, "");
                g_avance_carga = [&](const std::string & t) { contar(nombre, t); };
                fin.f = [&] { g_avance_carga = nullptr; contar("", ""); };
            }
            mc->motor = abrir(nombre, err);
        }
        std::lock_guard<std::mutex> l(mu_pool_);
        if (!mc->motor) {
            error_carga_ = err;
            std::printf("%s✗ %s: %s%s\n", ROJO, nombre.c_str(), err.c_str(), RESET);
            return nullptr;
        }
        std::printf("%s✓ %s: %s%s\n", VERDE, nombre.c_str(), mc->motor->descripcion().c_str(), RESET);
        cargados_[nombre] = mc;
        return mc;
    }

    // Lo saca de la memoria.  (Cerrarlo puede tardar: se hace después de soltar la lista.)
    bool soltar(const std::string & nombre) {
        std::shared_ptr<ModeloCargado> mc;
        std::lock_guard<std::mutex> l(mu_pool_);
        const auto it = cargados_.find(nombre);
        if (it == cargados_.end()) return false;
        mc = it->second;
        cargados_.erase(it);
        return true;
    }

    // ⚙️ Un ajuste cambiado en el panel vale desde ya, sin reiniciar Cece: los argumentos se rehacen (en lo demás, lo que se
    // escribió al arrancar sigue mandando), las gráficas se vuelven a mirar y, si es del motor, el modelo se vuelve a abrir con el siguiente mensaje.
    void recargar_ajustes(const std::string & clave) {
        static const std::set<std::string> del_motor = {"motor", "magnitude", "fast-motor", "leer", "vision", "precision", "contexto", "hilos", "adivino", "adivino-extra", "expertos-gpu", "expertos-ram",
                                                        "ram-expertos", "vram", "gpu", "cpu", "backend", "kv", "especulativa", "dflash", "borrador", "lote", "carga", "perfil"};
        const bool graficas = clave == "gpu" || clave == "cpu" || clave == "backend";
        Args a;
        {
            std::lock_guard<std::mutex> l(mu_aj_);
            if (const Ajuste * x = buscar_ajuste(clave)) { g_args_escritos.v.erase(x->bandera); g_args_escritos.v.erase("--" + clave); }  // (lo último que se elige manda)
            if (graficas) g_args_escritos.v.erase("--cpu");
            a = g_args_escritos;
        }
        aplicar_config(a);
        const Args antes = ajustes();
        a.orden = antes.orden;
        a.sueltos = antes.sueltos;
        if (g_perfil && !a.tiene("--contexto")) a.v["--contexto"] = std::to_string(g_perfil->contexto);
        Equipo e;
        if (graficas) {
            e = detectar_equipo(preferencias_gpu(a, false));
            if (e.gpus_a_mano || e.gpus.size() > 1) identificar_gpus(e);
            if (g_perfil) limitar_equipo(e, *g_perfil);
            medir_equipo(e, false, false);
            monitor_.graficas(e.gpus);
        }
        {
            std::lock_guard<std::mutex> l(mu_aj_);
            a_ = a;
            if (graficas) { e_ = e; ++version_equipo_; }
        }
        if (clave == "engram") Engram::global().activar(!a.tiene("--sin-engram") && minus(a.str("--engram", "si")) != "no");
        if (del_motor.count(clave)) {
            ++version_motor_;
            std::lock_guard<std::mutex> l(mu_corridas_);
            sin_ojos_.clear();  // (con otro motor puede que sí vea)
        }
    }

    size_t ram_ranuras() const {
        if (o_.ram_ranuras) return o_.ram_ranuras;
        uint64_t total = 0, libre = 0;
        leer_ram(total, libre);
        return (size_t) (libre / 3);
    }

    // 🧠 Pone en el motor el contexto de esta conversación: el que había se guarda en la RAM (si cabe) y, si esta ya
    // estuvo, se recupera.  Así varios clientes (o varios chats) no se pisan la memoria K/V.
    void cambiar_conversacion(ModeloCargado & mc, uint64_t h, const std::string & titulo) {
        if (mc.conv == h || !mc.motor->local()) { mc.conv = h; return; }
        if (mc.conv != 0) {
            RanuraKV r;
            const size_t libre = ram_ranuras() > mc.bytes_ranuras() ? ram_ranuras() - mc.bytes_ranuras() : 0;
            if (mc.motor->guardar_ram(r.datos, libre) && !r.datos.empty()) {
                r.uso = ++mc.reloj;
                r.titulo = mc.titulo_conv;
                mc.ranuras[mc.conv] = std::move(r);
            }
            // Fuera las más antiguas si se pasa de sitio o de número.
            while (!mc.ranuras.empty() && ((int) mc.ranuras.size() > o_.max_ranuras || mc.bytes_ranuras() > ram_ranuras())) {
                auto v = mc.ranuras.begin();
                for (auto x = mc.ranuras.begin(); x != mc.ranuras.end(); ++x) if (x->second.uso < v->second.uso) v = x;
                mc.ranuras.erase(v);
            }
        }
        auto it = mc.ranuras.find(h);
        if (it != mc.ranuras.end()) {
            if (mc.motor->cargar_ram(it->second.datos) > 0) ++mc.kv_ram;
            mc.ranuras.erase(it);
        }
        ++mc.kv_cambios;
        mc.conv = h;
        mc.titulo_conv = titulo;
    }

    // ---------------------------------------------------------------- generar
    ResultadoIA ejecutar(ModeloCargado & mc, PeticionIA & p, Emisor & em) {
        ResultadoIA x;
        optimizar::despierto();
        preparar_imagenes(p.mensajes, mc.motor->ve_imagenes());  // 👁 si no ve imágenes, una nota en su lugar
        const bool con_herr = !p.herramientas.empty() && !p.sin_herramientas;
        struct Espera { ~Espera() { g_espera_api = nullptr; g_aviso_api = nullptr; } } espera;
        if (auto * ep = dynamic_cast<EmisorPanel *>(&em)) { ep->pensando = segundos_unix(); g_espera_api = &ep->espera_api; }
        std::function<void(const std::string &)> aviso_api = [&em](const std::string & t) {
            if (auto * ep = dynamic_cast<EmisorPanel *>(&em)) ep->dato({{"tipo", "aviso"}, {"texto", t}});
        };
        g_aviso_api = &aviso_api;
        // 🧰 Las herramientas ocupan lo justo: enteras si hay sitio de sobra; más cortas si lo lee este equipo (cada mil tokens de
        // instrucciones son segundos de espera), si el contexto es pequeño o si el plan de la empresa deja poco por minuto.
        // ☁️ A los modelos por API les llegan aparte, que es como saben usarlas (herramientas_nube.hpp).
        HerramientasNube aparte;
        struct SinAparte { ~SinAparte() { g_herramientas_nube = nullptr; } } sin_aparte;
        // 📌 Primero lo que no cambia nunca (las instrucciones y las herramientas) y después lo de esta charla: un modelo de este equipo lo primero
        // lo lee una vez y lo guarda (motor_remoto.hpp: YaLeido; cmake/fast/cece_leido.rs).
        YaLeido ya;
        struct SinYa { ~SinYa() { g_ya_leido = nullptr; } } sin_ya;
        const auto con_instrucciones = [&](long plan) {
            std::string s = p.sistema;
            const auto y_lo_suyo = [&](std::string t) {
                ya.fijas = t.size();
                return p.cambia.empty() ? t : t.empty() ? p.cambia : t + "\n\n" + p.cambia;
            };
            g_herramientas_nube = nullptr;
            if (!con_herr) return y_lo_suyo(s);
            const long ctx = (long) mc.motor->contexto();
            long sitio = mc.motor->local() ? std::clamp(ctx / 12, 1000L, 1500L) : std::max(6000L, ctx / 6);  // (en tokens)
            if (plan > 0) sitio = std::max(400L, std::min(sitio, plan * 22 / 100));  // (cada paso las vuelve a mandar)
            if (p.api != "" && p.api != "panel" && plan == 0) sitio = 1000000;  // (las de otro programa van como él las manda)
            const std::string b = bloque_a_medida(p.herramientas, (size_t) sitio * 7 / 2);
            if (!mc.motor->local()) {
                aparte.hs = herramientas_a_medida(p.herramientas, (size_t) sitio * 7 / 2, p.pedidas);
                aparte.en_texto = b;
                aparte.letras = 0;
                for (const auto & h : aparte.hs) aparte.letras += letras_de(h);
                g_herramientas_nube = &aparte;
                return y_lo_suyo(s);
            }
            return y_lo_suyo(s + (s.empty() ? "" : "\n\n") + b);
        };
        long plan = mc.motor->limite_peticion();
        std::string sistema = con_instrucciones(plan);
        NivelPensar nivel;
        nivel.nombre = !p.nivel.empty() ? p.nivel : cargar_config().value("opciones", jsonv::object()).value("pensar", std::string("medio"));
        if (!NivelPensar::es_numero(nivel.nombre) && std::string(" no bajo medio alto extra max xmax ").find(" " + nivel.nombre + " ") == std::string::npos)
            nivel.nombre = "medio";
        if (!mc.motor->local() && p.nivel.empty()) nivel = nivel_nube(cargar_config().value("opciones", jsonv::object()).value("pensar-nube", std::string("auto")));
        ya.charla = p.charla;
        ya.recado = p.recado;
        ya.nivel = !p.nivel_charla.empty() ? p.nivel_charla : nivel.nombre;
        if (mc.motor->local()) g_ya_leido = &ya;
        // 👋 «hola» desde el panel o el móvil: se contesta ya (los demás programas reciben el nivel que pidan)
        if (mc.motor->local() && p.api == "panel" && p.mensajes.size() == 1 && p.mensajes[0].imagenes.empty() && NivelPensar::es_saludo(p.mensajes[0].texto.substr(0, p.mensajes[0].texto.find("\n\n[Notice from the app")))) nivel.nombre = "no";
        FiltroSalida filtro(con_herr, p.paradas);
        bool parado_por_parada = false;
        // 📈 tok/s en vivo para el monitor (cada trozo es más o menos un token).
        int trozos = 0;
        std::chrono::steady_clock::time_point t_primero, t_aviso;
        auto contar = [&]() {
            const auto ya = std::chrono::steady_clock::now();
            if (trozos++ == 0) t_primero = t_aviso = ya;
            else if (ya - t_aviso > std::chrono::milliseconds(500)) {
                t_aviso = ya;
                monitor_.apuntar_tok_s(trozos / std::max(1e-3, std::chrono::duration<double>(ya - t_primero).count()));
            }
        };
        DestinoTrozo destino = [&](const std::string & s, bool razon) -> bool {
            if (s.empty()) return em.vivo();  // (el lote pregunta así si el cliente sigue ahí)
            contar();
            if (razon) { if (p.con_razon) em.razon(s); return em.vivo(); }
            if (!filtro.meter(s, [&](const std::string & t) { if (!t.empty()) em.texto(t); })) { parado_por_parada = true; return false; }
            return em.vivo();
        };
        ++mc.en_cola;
        p.sitio.reset();  // (su sitio ya es ese)
        monitor_.activas++;
        {
            // 🚦 Un motor concurrente (lote continuo) atiende a la vez: cada petición lleva su conversación y su
            // muestreo en el hilo; si no, de una en una y con la caché de contexto por conversación.
            const bool conc = mc.motor->concurrente();
            std::unique_lock<std::mutex> l(mc.mu, std::defer_lock);
            const uint64_t h = huella_conversacion(mc.id, p);
            if (!conc) {
                l.lock();
                mc.ultimo_uso = std::chrono::steady_clock::now();
                std::string titulo;
                for (const auto & m : p.mensajes) if (m.rol == "user") { titulo = cortar(m.texto, 60); break; }
                cambiar_conversacion(mc, h, titulo);
                mc.motor->muestreo(p.temp, p.top_p);
            } else {
                g_conversacion = h;
                g_temp_hilo = p.temp;
                g_top_p_hilo = p.top_p;
            }
            g_destino = &destino;
            g_parar_hilo = false;
            g_programando = con_herr && !p.solo_web;  // 🧑‍💻 con herramientas (agente, VS Code, Claude Code…): muestreo de código
            int olvidados = 0;
            g_puede_encoger = con_herr && plan == 0;
            x.r = responder_entero(*mc.motor, p.mensajes, sistema, nivel, p.max_tokens, olvidados);
            if (g_puede_encoger && x.r.no_cupo > 0 && x.r.texto.empty() && !x.r.parada) {  // ✂️ no le cabía a su plan: con las herramientas en corto
                plan = x.r.no_cupo;
                sistema = con_instrucciones(plan);
                g_puede_encoger = false;
                x.r = responder_entero(*mc.motor, p.mensajes, sistema, nivel, p.max_tokens, olvidados);
            }
            g_puede_encoger = false;
            g_programando = false;
            // 📖 Lo último que escribiste y lo que respondió, al diccionario Engram (para todos los modelos).
            for (size_t i = p.mensajes.size(); i-- > 0;)
                if (p.mensajes[i].rol == "user") { Engram::global().aprender(p.mensajes[i].texto); break; }
            if (x.r.error.empty()) Engram::global().aprender(x.r.texto);
            g_destino = nullptr;
            g_parar_hilo = false;
            g_conversacion = 0;
            g_temp_hilo = g_top_p_hilo = -1;
            if (!conc) mc.motor->muestreo(-1, -1);
            std::lock_guard<std::mutex> lm(mc.mu_met);
            ++mc.peticiones;
            mc.tok_salida += x.r.tokens;
            mc.tok_entrada += x.r.leidos;
            mc.tok_reutilizados += x.r.reutilizados;
            mc.segundos += x.r.segundos;
            if (x.r.tok_s > 0) mc.ultimo_tok_s = x.r.tok_s;
            if (x.r.lectura_tok_s > 0) mc.ultima_lectura = x.r.lectura_tok_s;
            mc.ultimo_uso = std::chrono::steady_clock::now();
            if (x.r.tok_s > 0) monitor_.apuntar_tok_s(x.r.tok_s);
            if (mc.motor->local()) apuntar_rendimiento(mc.id, x.r);
        }
        monitor_.activas--;
        --mc.en_cola;
        if (auto * ep = dynamic_cast<EmisorPanel *>(&em)) ep->quitar_estado();
        filtro.terminar([&](const std::string & t) { if (!t.empty()) em.texto(t); });
        std::string texto = x.r.texto;
        if (cortar_en_paradas(texto, p.paradas) || parado_por_parada) x.parada = filtro.parada();
        x.llamadas = con_herr ? extraer_llamadas(texto, x.texto, p.herramientas) : std::vector<LlamadaAPI>{};
        if (!con_herr) x.texto = texto;
        x.tok_entrada = x.r.leidos + x.r.reutilizados;
        if (x.tok_entrada == 0) {
            int t = mc.motor->tokens_de(sistema);
            for (const auto & m : p.mensajes) t += mc.motor->tokens_de(m.texto) + 4;
            x.tok_entrada = t;
        }
        if (!x.llamadas.empty()) x.fin = "tool_calls";
        else if (p.max_tokens > 0 && x.r.tokens >= p.max_tokens) x.fin = "length";
        return x;
    }

    // 📊 Perfil de rendimiento de este equipo: lo último medido con cada modelo (lo usa el router y lo enseña el panel).
    void apuntar_rendimiento(const std::string & id, const Respuesta & r) {
        static std::mutex mu;
        std::lock_guard<std::mutex> l(mu);
        const fs::path f = carpeta_usuario() / "rendimiento.json";
        std::string t;
        jsonv j = leer_archivo(f, t) ? jsonv::parse(t, nullptr, false) : jsonv::object();
        if (!j.is_object()) j = jsonv::object();
        j["equipo"] = firma_equipo(equipo_de_ahora());
        if (!j["modelos"].is_object()) j["modelos"] = jsonv::object();
        jsonv & m = j["modelos"][id];
        if (!m.is_object()) m = jsonv::object();
        auto media = [&](const char * k, double v) {
            if (v <= 0) return;
            const double a = m.value(k, 0.0);
            m[k] = std::round((a > 0 ? 0.8 * a + 0.2 * v : v) * 10) / 10;
        };
        media("escribe_tok_s", r.tok_s);
        if (r.leidos >= 64) media("lee_tok_s", r.lectura_tok_s);
        m["peticiones"] = m.value("peticiones", 0) + 1;
        m["ultima"] = ahora();
        escribir_archivo(f, j.dump(2));
    }

    // ---------------------------------------------------------------- SSE
    template <class F> void sse(httplib::Response & res, F && f) {
        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");
        res.set_chunked_content_provider("text/event-stream", [f = std::forward<F>(f)](size_t, httplib::DataSink & sink) mutable {
            try {
                f(sink);
            } catch (const std::exception & e) {
                std::printf("%s✗ %s%s\n", ROJO, e.what(), RESET);
                const std::string d = "event: error\ndata: " + jsonv({{"type", "error"}, {"error", {{"type", "api_error"}, {"message", e.what()}}}}).dump() + "\n\n";
                sink.write(d.data(), d.size());
            }
            sink.done();
            return true;
        });
    }

    // ---------------------------------------------------------------- 👁 imágenes para cualquier modelo
    bool tiene_ojos(const std::string & modelo) {
        if (const Args a = ajustes(); a.tiene("--sin-vision") || minus(a.str("--vision", "auto")) == "no") return false;  // (la apagaste tú)
        fs::path archivo;
        std::string id;
        bool en_cat = false;
        if (!resolver_modelo(modelo, archivo, id, en_cat)) return false;
        InfoModelo m;
        m.archivos = {archivo};
        return !buscar_mmproj(m).empty();
    }
    std::shared_ptr<ModeloCargado> abrir_con_vision(const std::string & modelo, std::string & err, Ojos para = Ojos::Quedarse) {
        {
            std::shared_ptr<ModeloCargado> fuera;  // (se cierra después de soltar la lista)
            std::lock_guard<std::mutex> l(mu_pool_);
            if (const auto [v, nuevo] = ver_.insert({modelo, para}); nuevo || v->second != para) {
                v->second = para;
                if (const auto it = cargados_.find(modelo); it != cargados_.end()) { fuera = it->second; cargados_.erase(it); }
            }
        }
        auto mc = obtener(modelo, err);
        if (mc && mc->motor->ve_imagenes()) return mc;
        std::lock_guard<std::mutex> l(mu_pool_);
        ver_.erase(modelo);
        return mc;
    }

    static inline thread_local std::function<bool()> sigue_ahi_;  // ⏹ (¿sigue queriendo la respuesta quien la pidió?)
    // Lo último de un texto, en una línea (sin partir una letra).
    static std::string cola_de(const std::string & t, size_t n) {
        size_t i = t.size() > n ? t.size() - n : 0;
        while (i > 0 && i < t.size() && ((unsigned char) t[i] & 0xC0) == 0x80) ++i;
        std::string r = (i ? "…" : "") + t.substr(i);
        std::replace(r.begin(), r.end(), '\n', ' ');
        return r;
    }
    // Ya miró: se cierra, y la próxima vez que haga falta se abre como siempre.
    void cerrar_ojos(const std::string & modelo) {
        std::shared_ptr<ModeloCargado> fuera;
        std::lock_guard<std::mutex> l(mu_pool_);
        ver_.erase(modelo);
        if (const auto it = cargados_.find(modelo); it != cargados_.end()) { fuera = it->second; cargados_.erase(it); }
    }

    // Llega una imagen y el motor abierto no ve.  Por este orden: 1) el mismo modelo, abierto otra vez con su visión (si el que lo
    // llevaba escribe mucho más deprisa, solo para que mire: luego vuelve él y contesta con lo que vio); 2) otro modelo instalado que
    // sí ve se la describe; 3) el texto que se lee en ella (OCR).  La descripción se guarda junto a la imagen: no se repite.
    void asegurar_vision(std::shared_ptr<ModeloCargado> & mc, const std::string & modelo, PeticionIA & p, std::string & err) {
        bool hay = false;
        for (const auto & m : p.mensajes) hay = hay || !m.imagenes.empty();
        if (!hay || !mc || mc->motor->ve_imagenes()) return;
        const auto nota = [](const std::string & f) { return ruta(f + ".txt"); };
        const bool rapido = std::string(mc->motor->tipo()) == "fast";  // 🏁 (varias veces más que el que ve)
        // Lo que se pregunta ahora, y las imágenes que vienen con ello: si ya se miraron, pero para otra pregunta, se vuelven a mirar.
        std::string pregunta;
        std::set<std::string> de_ahora;
        for (auto it = p.mensajes.rbegin(); it != p.mensajes.rend(); ++it)
            if (it->rol == "user") { pregunta = recortar(it->texto); de_ahora.insert(it->imagenes.begin(), it->imagenes.end()); break; }
        const std::string esta = fmt("%016llx", (unsigned long long) std::hash<std::string>{}(pregunta));
        const auto para_que = [](const std::string & f) { return ruta(f + ".para"); };
        const auto ya_mirada = [&](const std::string & f) {
            std::string t;
            return !de_ahora.count(f) || !leer_archivo(para_que(f), t) || contiene(t, esta);  // (sin apuntar: la describió otro)
        };
        std::vector<std::string> faltan;
        for (const auto & m : p.mensajes)
            for (const auto & f : m.imagenes) {
                std::error_code ec;
                if (m.local && !mc->motor->local()) continue;  // 🔒
                if (fs::exists(ruta(f), ec) && (!fs::exists(nota(f), ec) || (rapido && !ya_mirada(f)))) faltan.push_back(f);
            }
        if (faltan.size() > 4) faltan.erase(faltan.begin(), faltan.end() - 4);
        if (!faltan.empty()) {
            const auto probado = [&](bool apuntar) {
                std::lock_guard<std::mutex> l(mu_corridas_);
                return apuntar ? !sin_ojos_.insert(modelo).second : sin_ojos_.count(modelo) > 0;
            };
            const char * const pide = "Describe this image in detail for someone who can't see it: what there is, where, colors, people's actions, and every text "
                                      "in it copied exactly. If it's a grid of frames of a video, tell what happens from the first to the last. Just the description.";
            if (rapido && tiene_ojos(modelo) && !probado(false)) {
                std::printf("%s👁 There's an image: %s looks at it with its vision, and then the fast engine answers%s\n", TENUE, modelo.c_str(), RESET);
                const auto seguir = [] { return !g_parar.load() && (!sigue_ahi_ || sigue_ahi_()); };
                const std::string motivo = pregunta.empty() ? std::string() : " It's needed for this request, so give every detail that helps with it (don't answer it): «" + cortar(pregunta, 700) + "»";
                mc.reset();
                std::string e2;
                size_t vistas = 0;
                if (auto o = abrir_con_vision(modelo, e2, Ojos::Mirar); o && o->motor->ve_imagenes()) {
                    std::lock_guard<std::mutex> l(o->mu);
                    for (size_t i = 0; i < faltan.size() && seguir(); ++i) {
                        const std::string cual = faltan.size() > 1 ? fmt(" %zu of %zu", i + 1, faltan.size()) : std::string();
                        if (g_al_cargar) g_al_cargar("👁 Looking at the image" + cual + "…");
                        Mensaje q;
                        q.rol = "user";
                        q.texto = pide + motivo;
                        q.imagenes = {faltan[i]};
                        NivelPensar no;
                        no.nombre = "no";
                        int olv = 0;
                        std::string va;
                        DestinoTrozo contar = [&](const std::string & t, bool) {
                            va += t;
                            if (g_al_cargar) g_al_cargar("👁 Looking at the image" + cual + ": " + cola_de(va, 90));
                            return seguir();
                        };
                        g_destino = &contar;
                        const Respuesta r = o->motor->responder({q}, "", no, 900, olv);
                        g_destino = nullptr;
                        g_parar_hilo = false;
                        if (!seguir()) break;  // (a medias no se apunta)
                        if (recortar(r.texto).empty()) { if (e2.empty()) e2 = r.error; continue; }
                        std::string antes, preguntas;
                        (void) leer_archivo(nota(faltan[i]), antes);
                        (void) leer_archivo(para_que(faltan[i]), preguntas);
                        escribir_archivo(nota(faltan[i]), (antes.empty() ? "" : antes + "\n") + "[👁 What you see in the image: " + recortar(r.texto) + "]");
                        escribir_archivo(para_que(faltan[i]), preguntas + esta + "\n");
                        ++vistas;
                    }
                }
                cerrar_ojos(modelo);
                if (vistas < faltan.size() && seguir())
                    std::printf("%s👁 It couldn't look at it that way%s%s%s\n", TENUE, e2.empty() ? "" : ": ", cortar(e2, 200).c_str(), RESET);
                if (!(mc = obtener(modelo, err)) || !seguir()) return;
                std::error_code ec;
                faltan.erase(std::remove_if(faltan.begin(), faltan.end(), [&](const std::string & f) { return fs::exists(nota(f), ec); }), faltan.end());
            }
            if (!faltan.empty() && mc->motor->local() && tiene_ojos(modelo) && !probado(false)) {
                std::printf("%s👁 There's an image: opening %s again with its vision%s\n", TENUE, modelo.c_str(), RESET);
                mc.reset();
                mc = abrir_con_vision(modelo, err);
                if (mc && mc->motor->ve_imagenes()) return;
                probado(true);
                if (!mc && !(mc = obtener(modelo, err))) return;
            }
            const auto describir = [&](const std::string & quien, auto && preguntar) {
                for (const auto & f : faltan) {
                    std::error_code ec;
                    if (fs::exists(nota(f), ec)) continue;
                    Mensaje q;
                    q.rol = "user";
                    q.texto = pide;
                    q.imagenes = {f};
                    NivelPensar no;
                    no.nombre = "no";
                    int olv = 0;
                    DestinoTrozo callado = [](const std::string &, bool) { return true; };
                    g_destino = &callado;
                    const Respuesta r = preguntar(std::vector<Mensaje>{q}, no, olv);
                    g_destino = nullptr;
                    if (!r.texto.empty()) escribir_archivo(nota(f), "[👁 The image, described by " + (r.quien.empty() ? quien : r.quien) + ": " + r.texto + "]");
                }
            };
            // ☁️ Si contesta una IA por internet, la mira otra de las tuyas que sí ve: segundos, en vez de abrir aquí un modelo de varios GB.
            // (Con un modelo de este equipo no: tus imágenes no salen de él.)
            if (!mc->motor->local())
                if (const auto v = candidatos_ia(2500, true); !v.empty()) {
                    std::printf("%s👁 %s can't see: %s looks at the image for it%s\n", TENUE, modelo.c_str(), v[0].d.id().c_str(), RESET);
                    MotorRemoto o;
                    o.configurar({&proveedor_nube(), "auto"}, "", "", 0);
                    describir(v[0].d.id(), [&](const std::vector<Mensaje> & m, const NivelPensar & n, int & olv) { return o.responder(m, "", n, 900, olv); });
                    std::error_code ec;
                    faltan.erase(std::remove_if(faltan.begin(), faltan.end(), [&](const std::string & f) { return fs::exists(nota(f), ec); }), faltan.end());
                }
            std::string otro;  // (de los instalados, el más pequeño: el que antes se abre)
            uint64_t pesa = 0;
            const auto mirar_otro = [&](const std::string & id, uint64_t b) {
                if (id != modelo && (otro.empty() || b < pesa) && tiene_ojos(id)) { otro = id; pesa = b; }
            };
            const json cat = cargar_catalogo();
            for (const auto & m : cat["modelos"])
                if (m.contains("instalado")) mirar_otro(m.value("id", ""), m["instalado"].is_object() ? m["instalado"].value("bytes", (uint64_t) 0) : 0);
            for (const auto & f : modelos_sueltos(cat)) { std::error_code ec; mirar_otro(nombre_suelto(f), fs::file_size(f, ec)); }
            if (!otro.empty() && !faltan.empty()) {
                std::printf("%s👁 %s can't see: %s looks at the image for it%s\n", TENUE, modelo.c_str(), otro.c_str(), RESET);
                mc.reset();
                std::string e2;
                if (auto o = abrir_con_vision(otro, e2); o && o->motor->ve_imagenes()) {
                    std::lock_guard<std::mutex> l(o->mu);
                    describir(otro, [&](const std::vector<Mensaje> & m, const NivelPensar & n, int & olv) { return o->motor->responder(m, "", n, 900, olv); });
                }
                if (!(mc = obtener(modelo, err))) return;
            }
            for (const auto & f : faltan) {
                std::error_code ec;
                if (fs::exists(nota(f), ec)) continue;
                std::string e2, t;
                for (const auto & l : vista::ocr_png(ruta(f), e2)) t += l.texto + "\n";
                if (!recortar(t).empty()) escribir_archivo(nota(f), "[👁 This model can't see images. Text read in the image (OCR):\n" + cortar(t, 6000) + "]");
            }
        }
        for (auto & m : p.mensajes) {
            std::vector<std::string> quedan;
            for (const auto & f : m.imagenes) {
                std::string t;
                if (leer_archivo(nota(f), t)) m.texto += "\n" + t;
                else quedan.push_back(f);
            }
            m.imagenes = quedan;
        }
    }

    // ---------------------------------------------------------------- las API
    // Prepara una petición: modelo, motor cargado y agente (si se pidió uno).  false si ya respondió con un error.
    bool preparar(PeticionIA & p, std::shared_ptr<ModeloCargado> & mc, std::string & modelo_real, std::string & err) {
        if (empieza(p.modelo, "agente:")) agentes_.aplicar(p.modelo.substr(7), p, false);
        std::string nota;
        modelo_real = resolver(p.modelo, &p, &nota);
        if (modelo_real.empty()) { err = "no model is installed (install one from the panel or with: cece-local-ai-run install …)"; return false; }
        if (!nota.empty()) std::printf("%s   %s → %s (%s)%s\n", TENUE, p.modelo.c_str(), modelo_real.c_str(), nota.c_str(), RESET);
        mc = obtener(modelo_real, err);
        if (mc) asegurar_vision(mc, modelo_real, p, err);
        if (!mc) { ++errores_; return false; }
        ++peticiones_;
        // 🚥 Sobrecarga: si ya hay demasiadas en marcha o esperando con este modelo, mejor decirlo que hacer esperar
        // sin fin (el cliente reintenta tras Retry-After).
        // (Se cuenta y se apunta a la vez: si llegan doce juntas, no pasan las doce.)
        std::lock_guard<std::mutex> l(mu_pool_);
        if (const int hay = mc->en_cola.load() + mc->por_empezar.load(); hay >= o_.max_cola) {
            ++rechazadas_;
            err = "busy: " + std::to_string(hay) + " requests with this model (try again in a few seconds)";
            ocupado_ = true;
            mc.reset();
            return false;
        }
        ++mc->por_empezar;
        p.sitio = std::shared_ptr<void>(nullptr, [w = std::weak_ptr<ModeloCargado>(mc)](void *) { if (const auto m = w.lock()) --m->por_empezar; });
        return true;
    }
    // ⚡ Empiezas a escribir: se abre ya el modelo (si es de este equipo y no lo está), y sus complementos.  Al darle a enviar, ya está o le falta poco.
    std::mutex mu_adelanta_;
    std::thread adelanta_;
    std::atomic<bool> adelantando_{false};
    void adelantar(const std::string & pedido, const std::string & modo) {
        if (parando_ || minus(ajustes().str("--adelantar", "auto")) == "no" || adelantando_.exchange(true)) return;
        std::lock_guard<std::mutex> l(mu_adelanta_);
        if (adelanta_.joinable()) adelanta_.join();
        adelanta_ = std::thread([this, pedido, modo] {
            struct Fin { std::atomic<bool> & a; ~Fin() { a = false; } } fin{adelantando_};
            PeticionIA p;
            p.modelo = pedido;
            if (empieza(pedido, "agente:")) agentes_.aplicar(pedido.substr(7), p, false);
            const std::string m = resolver(p.modelo.empty() ? modelo_defecto() : p.modelo, nullptr);
            Destino d;
            if (m.empty() || destino_de_texto(m, d)) return;
            if (!modo.empty() || empieza(pedido, "agente:")) (void) ClienteMCP::uno().herramientas();
            std::string err;
            (void) obtener(m, err);  // (si no se puede, ya lo dirá al enviar)
        });
    }
    static inline thread_local bool ocupado_ = false;
    // Código y cabecera de un fallo al preparar: 503 + Retry-After si es por sobrecarga, 404 si no.
    int codigo_fallo(httplib::Response & res) {
        if (!ocupado_) return 404;
        ocupado_ = false;
        res.set_header("Retry-After", "5");
        return 503;
    }

    void chat_completions(const httplib::Request & q, httplib::Response & res) {
        jsonv j;
        if (!leer_cuerpo(q, j)) return error_openai(res, 400, "the body isn't JSON");
        auto p = std::make_shared<PeticionIA>(peticion_openai(j));
        std::shared_ptr<ModeloCargado> mc;
        std::string modelo, err;
        if (!preparar(*p, mc, modelo, err)) { const int c = codigo_fallo(res); return error_openai(res, c, err, c == 503 ? "server_overloaded" : "model_not_found"); }
        const std::string id = id_aleatorio("chatcmpl-"), nombre = p->modelo.empty() ? modelo : p->modelo;
        if (!p->stream) {
            Emisor nada;
            const ResultadoIA x = ejecutar(*mc, *p, nada);
            if (!x.r.error.empty() && x.r.texto.empty()) return error_openai(res, 500, x.r.error, "server_error");
            return responder_json(res, respuesta_openai(x, nombre, id));
        }
        sse(res, [this, p, mc, id, nombre](httplib::DataSink & sink) {
            struct E : EmisorSSE {
                std::string id, modelo;
                // (sin argumentos por defecto: MSVC no los admite en una clase local dentro de una lambda con «this»)
                jsonv trozo(const jsonv & delta, const jsonv & fin) {
                    return {{"id", id}, {"object", "chat.completion.chunk"}, {"created", segundos_unix()}, {"model", modelo},
                            {"choices", jsonv::array({{{"index", 0}, {"delta", delta}, {"finish_reason", fin}}})}};
                }
                jsonv trozo(const jsonv & delta) { return trozo(delta, jsonv()); }
                void razon(const std::string & s) override { dato(trozo({{"reasoning_content", s}})); }
                void texto(const std::string & s) override { dato(trozo({{"content", s}})); }
            } em;
            em.sink = &sink;
            em.id = id;
            em.modelo = nombre;
            em.dato(em.trozo({{"role", "assistant"}, {"content", ""}}));
            const ResultadoIA x = ejecutar(*mc, *p, em);
            if (!x.r.error.empty() && x.r.texto.empty() && x.llamadas.empty()) em.dato({{"error", {{"message", x.r.error}, {"type", "server_error"}}}});
            for (size_t i = 0; i < x.llamadas.size(); ++i) {
                const auto & ll = x.llamadas[i];
                em.dato(em.trozo({{"tool_calls", jsonv::array({{{"index", i}, {"id", ll.id}, {"type", "function"},
                                                                 {"function", {{"name", ll.nombre}, {"arguments", ll.args.dump()}}}}})}}));
            }
            em.dato(em.trozo(jsonv::object(), x.fin));
            if (p->con_uso) {
                jsonv u = em.trozo(jsonv::object());
                u["choices"] = jsonv::array();
                u["usage"] = uso_openai(x);
                em.dato(u);
            }
            em.enviar("data: [DONE]\n\n");
        });
    }

    void messages(const httplib::Request & q, httplib::Response & res) {
        jsonv j;
        if (!leer_cuerpo(q, j)) return error_anthropic(res, 400, "the body isn't JSON");
        auto p = std::make_shared<PeticionIA>(peticion_anthropic(j));
        std::shared_ptr<ModeloCargado> mc;
        std::string modelo, err;
        if (!preparar(*p, mc, modelo, err)) { const int c = codigo_fallo(res); return error_anthropic(res, c, err, c == 503 ? "overloaded_error" : "not_found_error"); }
        const std::string id = id_aleatorio("msg_"), nombre = p->modelo.empty() ? modelo : p->modelo;
        if (!p->stream) {
            Emisor nada;
            const ResultadoIA x = ejecutar(*mc, *p, nada);
            if (!x.r.error.empty() && x.r.texto.empty()) return error_anthropic(res, 500, x.r.error, "api_error");
            return responder_json(res, respuesta_anthropic(x, nombre, id, p->con_razon));
        }
        sse(res, [this, p, mc, id, nombre](httplib::DataSink & sink) {
            struct E : EmisorSSE {
                int bloque = -1;
                std::string tipo;  // el del bloque abierto
                void abrir(const std::string & t) {
                    if (tipo == t) return;
                    cerrar();
                    tipo = t;
                    ++bloque;
                    evento("content_block_start", {{"type", "content_block_start"}, {"index", bloque},
                                                   {"content_block", t == "thinking" ? jsonv{{"type", "thinking"}, {"thinking", ""}}
                                                                                    : jsonv{{"type", "text"}, {"text", ""}}}});
                }
                void cerrar() {
                    if (tipo.empty()) return;
                    if (tipo == "thinking")
                        evento("content_block_delta", {{"type", "content_block_delta"}, {"index", bloque}, {"delta", {{"type", "signature_delta"}, {"signature", ""}}}});
                    evento("content_block_stop", {{"type", "content_block_stop"}, {"index", bloque}});
                    tipo.clear();
                }
                void razon(const std::string & s) override {
                    abrir("thinking");
                    evento("content_block_delta", {{"type", "content_block_delta"}, {"index", bloque}, {"delta", {{"type", "thinking_delta"}, {"thinking", s}}}});
                }
                void texto(const std::string & s) override {
                    abrir("text");
                    evento("content_block_delta", {{"type", "content_block_delta"}, {"index", bloque}, {"delta", {{"type", "text_delta"}, {"text", s}}}});
                }
            } em;
            em.sink = &sink;
            em.evento("message_start", {{"type", "message_start"},
                                        {"message", {{"id", id}, {"type", "message"}, {"role", "assistant"}, {"model", nombre}, {"content", jsonv::array()},
                                                     {"stop_reason", nullptr}, {"stop_sequence", nullptr},
                                                     {"usage", {{"input_tokens", 0}, {"output_tokens", 0}}}}}});
            em.evento("ping", {{"type", "ping"}});
            const ResultadoIA x = ejecutar(*mc, *p, em);
            if (!x.r.error.empty() && x.r.texto.empty() && x.llamadas.empty()) {
                em.evento("error", {{"type", "error"}, {"error", {{"type", "api_error"}, {"message", x.r.error}}}});
                return;
            }
            if (em.bloque < 0 && x.llamadas.empty()) em.abrir("text");
            em.cerrar();
            for (const auto & ll : x.llamadas) {
                ++em.bloque;
                em.evento("content_block_start", {{"type", "content_block_start"}, {"index", em.bloque},
                                                  {"content_block", {{"type", "tool_use"}, {"id", "toolu_" + ll.id.substr(5)}, {"name", ll.nombre}, {"input", jsonv::object()}}}});
                em.evento("content_block_delta", {{"type", "content_block_delta"}, {"index", em.bloque},
                                                  {"delta", {{"type", "input_json_delta"}, {"partial_json", ll.args.dump()}}}});
                em.evento("content_block_stop", {{"type", "content_block_stop"}, {"index", em.bloque}});
            }
            em.evento("message_delta", {{"type", "message_delta"},
                                        {"delta", {{"stop_reason", fin_anthropic(x)}, {"stop_sequence", x.parada.empty() ? jsonv() : jsonv(x.parada)}}},
                                        {"usage", {{"input_tokens", x.tok_entrada}, {"output_tokens", x.r.tokens}}}});
            em.evento("message_stop", {{"type", "message_stop"}});
        });
    }

    void contar_tokens(const httplib::Request & q, httplib::Response & res) {
        jsonv j;
        if (!leer_cuerpo(q, j)) return error_anthropic(res, 400, "the body isn't JSON");
        PeticionIA p = peticion_anthropic(j);
        std::string modelo = resolver(p.modelo, &p), err;
        int n = 0;
        std::shared_ptr<ModeloCargado> mc;
        {
            std::lock_guard<std::mutex> l(mu_pool_);
            auto it = cargados_.find(modelo);
            if (it != cargados_.end()) mc = it->second;
        }
        auto contar = [&](const std::string & t) { return mc ? mc->motor->tokens_de(t) : (int) (t.size() + 3) / 4; };
        n += contar(p.sistema) + contar(bloque_herramientas(p.herramientas));
        for (const auto & m : p.mensajes) n += contar(m.texto) + 4;
        responder_json(res, {{"input_tokens", n}});
    }

    void responses(const httplib::Request & q, httplib::Response & res) {
        jsonv j;
        if (!leer_cuerpo(q, j)) return error_openai(res, 400, "the body isn't JSON");
        auto p = std::make_shared<PeticionIA>(peticion_responses(j));
        std::shared_ptr<ModeloCargado> mc;
        std::string modelo, err;
        if (!preparar(*p, mc, modelo, err)) { const int c = codigo_fallo(res); return error_openai(res, c, err, c == 503 ? "server_overloaded" : "model_not_found"); }
        const std::string id = id_aleatorio("resp_"), id_msg = id_aleatorio("msg_"), nombre = p->modelo.empty() ? modelo : p->modelo;
        if (!p->stream) {
            Emisor nada;
            const ResultadoIA x = ejecutar(*mc, *p, nada);
            if (!x.r.error.empty() && x.r.texto.empty()) return error_openai(res, 500, x.r.error, "server_error");
            jsonv r = respuesta_responses(x, nombre, id, id_msg);
            r["output_text"] = x.texto;
            return responder_json(res, r);
        }
        sse(res, [this, p, mc, id, id_msg, nombre](httplib::DataSink & sink) {
            struct E : EmisorSSE {
                int seq = 0, salida = -1;
                std::string id_msg, texto_total;
                bool msg_abierto = false;
                void ev(const char * t, jsonv d) {
                    d["type"] = t;
                    d["sequence_number"] = seq++;
                    evento(t, d);
                }
                void abrir_msg() {
                    if (msg_abierto) return;
                    msg_abierto = true;
                    ++salida;
                    ev("response.output_item.added", {{"output_index", salida},
                                                      {"item", {{"type", "message"}, {"id", id_msg}, {"status", "in_progress"}, {"role", "assistant"}, {"content", jsonv::array()}}}});
                    ev("response.content_part.added", {{"item_id", id_msg}, {"output_index", salida}, {"content_index", 0},
                                                       {"part", {{"type", "output_text"}, {"text", ""}, {"annotations", jsonv::array()}}}});
                }
                void texto(const std::string & s) override {
                    abrir_msg();
                    texto_total += s;
                    ev("response.output_text.delta", {{"item_id", id_msg}, {"output_index", salida}, {"content_index", 0}, {"delta", s}});
                }
            } em;
            em.sink = &sink;
            em.id_msg = id_msg;
            ResultadoIA vacio;
            em.ev("response.created", {{"response", respuesta_responses(vacio, nombre, id, id_msg, "in_progress")}});
            em.ev("response.in_progress", {{"response", respuesta_responses(vacio, nombre, id, id_msg, "in_progress")}});
            const ResultadoIA x = ejecutar(*mc, *p, em);
            if (!x.r.error.empty() && x.r.texto.empty() && x.llamadas.empty()) {
                jsonv r = respuesta_responses(vacio, nombre, id, id_msg, "failed");
                r["error"] = {{"code", "server_error"}, {"message", x.r.error}};
                em.ev("response.failed", {{"response", r}});
                return;
            }
            if (em.msg_abierto || x.llamadas.empty()) {
                em.abrir_msg();
                const jsonv parte = {{"type", "output_text"}, {"text", em.texto_total}, {"annotations", jsonv::array()}};
                em.ev("response.output_text.done", {{"item_id", id_msg}, {"output_index", em.salida}, {"content_index", 0}, {"text", em.texto_total}});
                em.ev("response.content_part.done", {{"item_id", id_msg}, {"output_index", em.salida}, {"content_index", 0}, {"part", parte}});
                em.ev("response.output_item.done", {{"output_index", em.salida},
                                                    {"item", {{"type", "message"}, {"id", id_msg}, {"status", "completed"}, {"role", "assistant"},
                                                              {"content", jsonv::array({parte})}}}});
            }
            for (const auto & ll : x.llamadas) {
                ++em.salida;
                if (ll.libre) {
                    const jsonv item = {{"type", "custom_tool_call"}, {"id", "ctc_" + ll.id.substr(5)}, {"call_id", ll.id}, {"name", ll.nombre},
                                        {"input", ll.args.value("input", std::string())}, {"status", "completed"}};
                    em.ev("response.output_item.added", {{"output_index", em.salida}, {"item", item}});
                    em.ev("response.output_item.done", {{"output_index", em.salida}, {"item", item}});
                    continue;
                }
                jsonv item = {{"type", "function_call"}, {"id", "fc_" + ll.id.substr(5)}, {"call_id", ll.id}, {"name", ll.nombre},
                              {"arguments", ""}, {"status", "in_progress"}};
                em.ev("response.output_item.added", {{"output_index", em.salida}, {"item", item}});
                em.ev("response.function_call_arguments.delta", {{"item_id", item["id"]}, {"output_index", em.salida}, {"delta", ll.args.dump()}});
                em.ev("response.function_call_arguments.done", {{"item_id", item["id"]}, {"output_index", em.salida}, {"arguments", ll.args.dump()}});
                item["arguments"] = ll.args.dump();
                item["status"] = "completed";
                em.ev("response.output_item.done", {{"output_index", em.salida}, {"item", item}});
            }
            ResultadoIA y = x;
            y.texto = em.texto_total.empty() ? x.texto : em.texto_total;
            em.ev("response.completed", {{"response", respuesta_responses(y, nombre, id, id_msg)}});
        });
    }

    jsonv lista_modelos_v1() {
        jsonv d = jsonv::array();
        auto anadir = [&](const std::string & id, const std::string & dueno) {
            d.push_back({{"id", id}, {"object", "model"}, {"created", segundos_unix()}, {"owned_by", dueno}, {"type", "model"}, {"display_name", id}});
        };
        anadir("auto", "cece");
        json cat = cargar_catalogo();
        if (adoptar_de_carpetas(cat)) guardar_catalogo(cat);
        for (const auto & m : cat["modelos"]) if (m.contains("instalado")) anadir(m.value("id", ""), "cece-local");
        for (const auto & f : modelos_sueltos(cat)) anadir(nombre_suelto(f), "cece-local");
        if (empresa_lista(proveedor_nube())) anadir("cloud:auto", "cece-cloud");
        for (const Proveedor * pv : todos_los_proveedores()) if (empresa_lista(*pv)) {
            const ModelosDe md = modelos_de(*pv);
            if (!md.modelo.empty()) anadir(std::string(pv->id) + ":" + md.modelo, pv->id);
            for (const auto & x : md.lista) if (x != md.modelo) anadir(std::string(pv->id) + ":" + x, pv->id);
        }
        for (const auto & ag : agentes_.lista()) anadir("agente:" + ag.nombre, "cece-agente");
        const std::string def = modelo_defecto();
        bool esta = def.empty();
        for (const auto & x : d) esta = esta || x["id"] == def;
        if (!esta) anadir(def, "cece-local");
        return d;
    }

    // ---------------------------------------------------------------- panel
    jsonv estado_json() {
        jsonv j;
        j["version"] = kVersion;
        j["programa"] = std::string("cece-local-ai-run ") + kVersion;
        const Equipo e = equipo_de_ahora();
        jsonv eq = {{"cpu", e.cpu}, {"nucleos", e.nucleos}, {"hilos", e.hilos}, {"ram_total", e.ram_total}, {"ram_gbs", e.ram_gbs},
                    {"backends", e.backends}, {"memoria_unificada", e.memoria_unificada}};
        eq["gpus"] = jsonv::array();
        for (const auto & g : e.gpus)
            eq["gpus"].push_back({{"nombre", g.descripcion.empty() ? g.nombre : g.descripcion}, {"backend", g.backend}, {"familia", g.familia},
                                  {"total", g.total}, {"libre", g.libre}, {"integrada", g.integrada}, {"ancho_banda", g.ancho_banda}, {"enlace", g.enlace}});
        eq["paradas"] = paradas_json();
        j["equipo"] = eq;
        j["monitor"] = monitor_.json(120);
        j["al_dia"] = al_dia::estado(kVersion);
        j["modelo_defecto"] = modelo_defecto();
        j["cargados"] = jsonv::array();
        {
            std::lock_guard<std::mutex> l(mu_aj_);
            if (!cargando_.empty()) j["cargando"] = {{"id", cargando_}, {"avance", avance_}, {"segundos", segundos_unix() - cargando_desde_}};
        }
        std::lock_guard<std::mutex> l(mu_pool_);
        for (auto & [k, mc] : cargados_) {
            jsonv m = {{"id", k}, {"tipo", mc->motor->tipo()}, {"descripcion", mc->motor->descripcion()}, {"contexto", mc->motor->contexto()},
                       {"en_cola", mc->en_cola.load()}, {"peticiones", mc->peticiones}, {"tok_salida", mc->tok_salida},
                       {"tok_entrada", mc->tok_entrada}, {"tok_reutilizados", mc->tok_reutilizados}, {"ultimo_tok_s", mc->ultimo_tok_s},
                       {"ultima_lectura", mc->ultima_lectura}, {"kv_ranuras", mc->ranuras.size()}, {"kv_bytes", mc->bytes_ranuras()},
                       {"kv_recuperados", mc->kv_ram}, {"kv_cambios", mc->kv_cambios}, {"lote", mc->motor->lote()}};
            if (mc->motor->concurrente() || mc->mu.try_lock()) {  // (si está generando de uno en uno, sus estadísticas esperan)
                m["estadisticas"] = mc->motor->estadisticas();
                m["metricas"] = mc->motor->metricas();
                if (!mc->motor->concurrente()) mc->mu.unlock();
            }
            j["cargados"].push_back(m);
        }
        return j;
    }

    jsonv modelos_json() {
        jsonv r;
        json cat = cargar_catalogo();
        if (adoptar_de_carpetas(cat)) guardar_catalogo(cat);
        r["defecto"] = modelo_defecto();
        r["catalogo"] = jsonv::array();
        // 💽 En qué disco está cada uno (y a cuáles se puede llevar), si hay más de uno.
        const std::vector<Disco> discos = listar_discos(false);
        r["discos"] = jsonv::array();
        for (const Disco & d : discos) r["discos"].push_back({{"id", d.id}, {"nombre", d.nombre}});
        const auto disco_id = [&](const fs::path & f) {
            const Disco * d = disco_de(discos, f);
            return d ? d->id : std::string();
        };
        for (const auto & m : cat["modelos"]) {
            jsonv x = {{"id", m.value("id", "")}, {"nombre", m.value("nombre", "")}, {"tipo", m.value("tipo", "")}, {"nota", m.value("nota", "")},
                       {"repo", m.value("repo", "")}};
            if (m.contains("instalado")) {
                const fs::path f = ruta(m["instalado"].value("archivo", ""));
                std::error_code ec;
                x["instalado"] = {{"cuant", m["instalado"].value("cuant", "")}, {"bytes", m["instalado"].value("bytes", 0ULL)}, {"disco", disco_id(f)},
                                  {"falta", fs::exists(f, ec) ? "" : disco_que_falta(m.value("id", "")).empty() ? "file" : "disk"}};
            }
            r["catalogo"].push_back(x);
        }
        r["sueltos"] = jsonv::array();
        for (const auto & f : modelos_sueltos(cat)) {
            const InfoModelo info = leer_gguf(f);
            r["sueltos"].push_back({{"id", nombre_suelto(f)}, {"bytes", info.ok ? info.bytes_total : 0}, {"cuant", info.ok ? info.tipo_principal : ""}, {"disco", disco_id(f)}});
        }
        r["api"] = jsonv::array();
        for (const Proveedor * pv : todos_los_proveedores()) {
            const ModelosDe md = modelos_de(*pv);
            const bool hay = empresa_lista(*pv);
            r["api"].push_back({{"id", std::string(pv->id) + ":" + md.modelo}, {"prov", pv->id}, {"proveedor", pv->nombre}, {"clave", hay},
                                {"modelos", hay ? jsonv(md.lista) : jsonv::array()}, {"vieja", hay && md.vieja()}});
        }
        r["nube"] = empresa_lista(proveedor_nube());
        std::string t;
        jsonv rend = leer_archivo(carpeta_usuario() / "rendimiento.json", t) ? jsonv::parse(t, nullptr, false) : jsonv::object();
        r["rendimiento"] = rend.is_object() ? rend.value("modelos", jsonv::object()) : jsonv::object();
        return r;
    }

    static jsonv claves_ia_json() {
        jsonv a = jsonv::array();
        const AjustesNube nube = ajustes_nube();
        for (const Proveedor * p : todos_los_proveedores()) {
            std::string origen;
            const std::string k = clave_de(*p, &origen);
            const ModelosDe md = modelos_de(*p);
            const bool lista = empresa_lista(*p);
            jsonv x = {{"id", p->id}, {"nombre", p->nombre}, {"modelo", md.modelo}, {"modelos", md.lista}, {"vieja", lista && md.vieja()}, {"hay", lista}, {"clave", k.empty() ? "" : enmascarar(k)},
                       {"variable", empieza(origen, "variable ") ? origen.substr(9) : ""}, {"guardada", !recortar(clave_guardada(*p)).empty()},
                       {"pago", p->pago}, {"consigue", p->consigue}, {"propio", p->propio}, {"usar", nube.usa(*p)}};
            if (p->propio) { x["url"] = p->url; x["forma"] = nombre_forma(p->forma); }
            if (lista && !md.modelo.empty()) x["uso"] = uso_json(std::string(p->id) + ":" + md.modelo);
            a.push_back(x);
        }
        return a;
    }
    // Lo gastado y lo que deja su plan, si se sabe.
    static jsonv uso_json(const std::string & id) {
        const CuentaIA c = UsoIA::una().cuenta(id);
        long tok_min = 0;
        for (const auto & x : c.minuto) tok_min += x.second;
        jsonv r = {{"tok_min", tok_min}, {"pet_min", c.minuto.size()}, {"pet_dia", c.pet_dia}, {"tok_dia", c.tok_dia}, {"tok_s", std::round(c.tok_s * 10) / 10}, {"bien", c.bien}, {"mal", c.mal},
                   {"limites", {{"tpm", c.lim.tpm}, {"tpd", c.lim.tpd}, {"rpm", c.lim.rpm}, {"rpd", c.lim.rpd}}}};
        if (const int64_t f = c.descansa - UsoIA::ya(); f > 0) { r["descansa"] = f; r["por"] = c.por; }
        return r;
    }
    // ☁️ Cloud Auto: cómo está puesto y a quién se le preguntaría ahora, por orden.
    static jsonv nube_json() {
        const AjustesNube a = ajustes_nube();
        jsonv r = {{"relevo", a.relevo}, {"orden", a.orden}, {"hay", empresa_lista(proveedor_nube())}, {"cola", jsonv::array()}};
        for (const auto & c : candidatos_ia(1500, false))
            r["cola"].push_back({{"id", c.d.id()}, {"proveedor", c.d.prov->nombre}, {"modelo", c.d.modelo}, {"espera", (int) std::ceil(c.espera)}, {"por", c.por}, {"uso", uso_json(c.d.id())}});
        return r;
    }

    // Pide la lista de modelos (de paso, comprueba la clave) y la guarda.  Devuelve qué pasó, o vacío si fue bien.
    static std::string mirar_modelos(const Proveedor & p, size_t & n) {
        const std::string k = clave_de(p);
        MotorRemoto m;
        m.configurar({&p, p.modelo}, k, "", 0);
        std::vector<std::string> ids;
        DatosModelos datos;
        std::string err;
        if (!m.listar_modelos(ids, err, &datos)) {
            for (size_t i; k.size() > 4 && (i = err.find(k)) != std::string::npos;) err.replace(i, k.size(), enmascarar(k));  // (por si la repite el error)
            return err;
        }
        guardar_modelos(p, ids, datos);
        n = ids.size();
        return "";
    }

    // ➕ Una IA que no está en la lista: su nombre, su dirección y, si la pide, su clave.  Se comprueba antes de quedarse.
    void anadir_ia(const jsonv & j, httplib::Response & r) {
        const auto t = [&](const char * k) { return j.contains(k) && j[k].is_string() ? recortar(j[k].get<std::string>()) : std::string(); };
        const std::string k = t("clave"), modelo = t("modelo"), forma = t("forma");
        bool vale = k.size() <= 500;
        for (unsigned char c : k) vale = vale && c > ' ' && c < 127 && c != '"' && c != '\\';
        if (!vale) return error_openai(r, 400, "that key isn't valid: copy it whole, without spaces");
        if (!modelo.empty() && !nombre_de_modelo_vale(modelo)) return error_openai(r, 400, "that isn't the name of a model");
        std::string url = limpiar_url_api(t("url")), err;
        if (url.empty()) return error_openai(r, 400, "that address isn't valid: paste the base URL, like https://api.example.com/v1");
        static std::mutex mu;
        std::lock_guard<std::mutex> l(mu);
        const Proveedor * p = nullptr;
        size_t n = 0;
        std::string primero;
        // (muchas páginas dan la dirección sin el «/v1»: si así no contesta, se prueba con él)
        for (const std::string & u : {url, url + "/v1"}) {
            if (p) quitar_propio(*p);
            p = anadir_propio(t("nombre"), u, forma, 0, err);
            if (!p) return error_openai(r, 400, err);
            auto c = leer_claves();
            if (k.empty()) c.erase(p->id); else c[p->id] = k;
            if (!escribir_claves(c)) { quitar_propio(*p); return error_openai(r, 500, "couldn't save it"); }
            cambiar_modelos_ia(*p, [&](nlohmann::ordered_json & x) { x.erase("lista"); x.erase("cuando"); x.erase("datos"); x.erase("modelo"); });
            UsoIA::una().olvidar(p->id);
            err = mirar_modelos(*p, n);
            if (err.empty() || forma == "google" || contiene(u.substr(u.size() > 4 ? u.size() - 4 : 0), "/v")) break;
            if (primero.empty()) primero = err;
        }
        if (!err.empty() && !primero.empty()) err = primero;
        if (!err.empty() && modelo.empty()) {  // (sin lista y sin saber el modelo, no serviría)
            auto c = leer_claves();
            c.erase(p->id);
            escribir_claves(c);
            quitar_propio(*p);
            return error_openai(r, 400, err + " · if it doesn't list its models, write the model's name too");
        }
        if (!modelo.empty()) elegir_modelo(*p, modelo);
        responder_json(r, {{"ok", true}, {"id", p->id}, {"modelos", n}, {"nota", err}, {"claves", claves_ia_json()}});
    }

    jsonv plugins_json(bool probar) {
        jsonv suyos = jsonv::array(), conocidos = jsonv::array();
        const auto apagados = plugins_apagados();
        for (const auto & h : cargar_plugins(true)) {
            if (h.nombre == "usar_skill" || repos::es_suya(h.carpeta)) continue;  // (aparte: de_github)
            if (suyos.empty() || suyos.back()["nombre"] != h.plugin)
                suyos.push_back({{"nombre", h.plugin}, {"activo", std::find(apagados.begin(), apagados.end(), h.plugin) == apagados.end()}, {"herramientas", jsonv::array()}});
            suyos.back()["herramientas"].push_back({{"nombre", h.nombre}, {"descripcion", h.descripcion}, {"falta", h.falta}});
        }
        const jsonv otros = jsonv::parse(ClienteMCP::uno().estado(probar).dump());
        for (const auto & p : plugins_conocidos()) {
            bool puesto = false;
            for (const auto & o : otros) puesto = puesto || o["nombre"] == p.id;
            if (!puesto) conocidos.push_back({{"id", p.id}, {"nombre", p.nombre}, {"descripcion", p.descripcion}, {"paquete", p.paquete}, {"de", p.de}, {"variable", p.variable}});
        }
        jsonv de_github = jsonv::array();
        for (const auto & p : repos::instalados()) {
            jsonv f = jsonv::parse(p.ficha.dump()), mcp = jsonv::array();
            const auto suyos_mcp = p.ficha.value("mcp", nlohmann::json::object());
            for (const auto & [n, x] : suyos_mcp.items()) {
                bool puesto = false;
                for (const auto & o : otros) puesto = puesto || o["nombre"] == n;
                mcp.push_back({{"nombre", n}, {"orden", repos::orden_mcp(x)}, {"puesto", puesto}});
            }
            f["mcp"] = mcp;
            f["cuenta"] = repos::cuenta(p.ficha);
            f["activo"] = std::find(apagados.begin(), apagados.end(), p.nombre) == apagados.end();
            f["permitido"] = repos::permitido(p);
            f["carpeta"] = ruta_txt(p.dir / "archivos");
            de_github.push_back(f);
        }
        return {{"de_cece", suyos}, {"de_otros", otros}, {"de_github", de_github}, {"github", repos::disponible()}, {"conocidos", conocidos}, {"npx", programa_en_path("npx")}};
    }

    jsonv tuneles_json() {
        jsonv s = jsonv::array();
        for (const auto & x : tunel::servicios()) s.push_back({{"id", x.id}, {"nombre", x.nombre}, {"nota", x.nota}});
#if defined(_WIN32)
        const bool windows = true;
#else
        const bool windows = false;
#endif
        return {{"casa", tuneles_[0].estado()}, {"internet", tuneles_[1].estado()}, {"servicios", s}, {"claves_api", ClavesApi::una().hay() || !o_.clave.empty()},
                {"codigo", movil_ ? movil_->vinculos().codigo() : ""}, {"windows", windows}};
    }

    // 🔗 Lo que se escribe para instalar: un nombre o un enlace tal como se copia («[Título · Hugging Face](https://…)», con ?…).
    static bool modelo_pegado(const std::string & escrito, std::string & m, std::string & err) {
        m = limpiar_pegado(escrito);
        if (const EnlaceHF enlace = leer_enlace_hf(m); enlace.es) {
            if (!enlace.error.empty()) { err = enlace.error; return false; }
            m = enlace.limpio();
        }
        if (nombre_seguro(m, 400)) return true;
        err = empieza(m, "http") ? "the panel can't take that link: use «cece install gguf:» in the terminal" : "invalid model name";
        return false;
    }

    jsonv cuants_json(const std::string & id) {
        json cat = cargar_catalogo();
        const EnlaceHF enlace = leer_enlace_hf(limpiar_pegado(id));  // 🔗 un enlace pegado
        const json * ent = enlace.es ? nullptr : buscar_entrada(cat, id);
        std::string repo = ent ? ent->value("repo", "") : enlace.repo;
        if (repo.empty() && empieza(id, "hf:")) repo = id.substr(3);
        jsonv r = {{"modelo", id}, {"repo", repo}, {"cuants", jsonv::array()}};
        if (!enlace.error.empty()) { r["error"] = enlace.error; return r; }
        if (repo.empty()) { r["error"] = "no known repo: paste its link or write hf:user/repo"; return r; }
        std::string err, original, motivo;
        const Equipo e = equipo_de_ahora();
        const uint64_t disco = disco_libre(carpeta_modelos());
        if (!ent && !a_sus_gguf(repo, e, disco, original, err, [](const std::string &) {})) { r["error"] = err; return r; }
        r["repo"] = repo;
        if (!original.empty()) r["original"] = original;
        const auto cs = archivos_de_repo(repo, err);
        if (!err.empty()) r["error"] = err;
        bool ssd = false;
        uint64_t tabla = 0;
        const Cuant * mejor = elegir_mirando(repo, cs, e, disco, "", ssd, motivo, tabla);
        const double sitio = sitio_para_modelos(e).pesos() + (double) tabla;
        if (mejor) r["motivo"] = motivo;
        for (const auto & c : cs)
            r["cuants"].push_back({{"nombre", c.nombre}, {"bytes", c.bytes}, {"cabe", c.bytes > 0 && (double) c.bytes <= sitio}, {"mejor", &c == mejor}});
        return r;
    }

    static constexpr const char * kVoz = "voice";  // 🎤 (las dos partes de la voz: src/voz.hpp)

    jsonv voz_json() {
        const std::string prueba = voz::prueba();
        jsonv r = {{"oir", !prueba.empty() || voz::instalada(voz::kOir)}, {"decir", !prueba.empty() || voz::instalada(voz::kDecir)}, {"mb", voz::mb_que_faltan()}, {"bajando", -1}};
        std::lock_guard<std::mutex> l(mu_desc_);
        for (const auto & d : descargas_) if (d->modelo == kVoz) { r["bajando"] = d->estado == "en marcha" ? voz::avance() : -1; r["registro"] = d->estado == "error" ? d->registro : ""; }
        return r;
    }

    void rutas_voz() {
        srv_.Get("/api/voz", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, voz_json()); });
        srv_.Post("/api/voz/instalar", [this](const httplib::Request &, httplib::Response & r) {
            jsonv x = voz_json();
            if (x["bajando"].get<double>() < 0 && !(x["oir"].get<bool>() && x["decir"].get<bool>())) descargar(kVoz, "", x);
            responder_json(r, voz_json());
        });
        // (al encender el micrófono: abrirlos ya, para que la primera frase no espere)
        srv_.Post("/api/voz/calentar", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::string e;
            const bool falsa = !voz::prueba().empty();
            const bool bien = falsa || (oido_.calentar(e) && (!j.value("decir", false) || habla_.calentar(e)));
            if (!bien) return error_openai(r, 409, e, "no_voice");
            responder_json(r, {{"ok", true}});
        });
        srv_.Post("/api/voz/escuchar", [this](const httplib::Request & q, httplib::Response & r) {
            if (q.body.size() < 100) return error_openai(r, 400, "there's no sound");
            voz::Oido o;
            if (const std::string prueba = voz::prueba(); !prueba.empty()) {  // (pruebas: lo que se «oye», por orden)
                static std::atomic<size_t> van{0};
                std::vector<std::string> dichos;
                std::istringstream in(prueba);
                for (std::string x; std::getline(in, x, '|');) dichos.push_back(x);
                o.texto = dichos[van++ % dichos.size()];
                o.idioma = "Spanish";
                o.dura = (double) q.body.size() / 32000;
            } else o = oido_.oir(q.body, "Cece", [this] { return !parando_.load(); });
            if (!o.error.empty()) return error_openai(r, voz::instalada(voz::kOir) ? 422 : 409, o.error, voz::instalada(voz::kOir) ? "voice_error" : "no_voice");
            responder_json(r, {{"texto", o.texto}, {"idioma", o.idioma}, {"dura", o.dura}, {"tardo", o.tardo}});
        });
        srv_.Post("/api/voz/decir", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            const std::string t = j.value("texto", "");
            if (recortar(t).empty() || t.size() > 4000) return error_openai(r, 400, "the text is missing, or it's too long");
            const std::string v = j.value("voz", "");
            if (!v.empty() && !nombre_seguro(v, 40)) return error_openai(r, 400, "invalid voice");
            voz::Dicho d;
            if (!voz::prueba().empty()) {  // (pruebas: un pitido tan largo como el texto)
                d.dura = 0.02 * (double) t.size();
                d.wav = voz::pitido(d.dura);
            } else d = habla_.decir(t, j.value("idioma", ""), v, j.value("ritmo", 1.0f));
            if (!d.error.empty()) {
                const bool hay = voz::instalada(voz::kDecir);
                return error_openai(r, d.no_se ? 409 : hay ? 500 : 409, d.error, d.no_se ? "other_language" : hay ? "voice_error" : "no_voice");
            }
            if (d.wav.empty()) { r.status = 204; return; }
            r.set_content(d.wav, "audio/wav");
        });
    }

    void descargar(const std::string & modelo, const std::string & cuant, jsonv & r) {
        auto d = std::make_shared<Descarga>();
        {
            std::lock_guard<std::mutex> l(mu_desc_);
            d->id = (int) descargas_.size() + 1;
            d->modelo = modelo;
            d->cuant = cuant;
            d->empezada = ahora();
            descargas_.push_back(d);
        }
        r = {{"id", d->id}};
        std::thread([this, d] {
            std::string orden = comillas_shell(ruta_txt(ruta_del_programa())) + (d->modelo == kVoz ? std::string(" voz instalar") : " instalar " + comillas_shell(d->modelo)) + " --si --sin-color --progreso";
            if (!d->cuant.empty()) orden += " --cuant " + comillas_shell(d->cuant);
#if defined(_WIN32)
            orden = "\"" + orden + " 2>&1\"";
#else
            orden += " 2>&1";
#endif
            FILE * f = abrir_proceso(orden, "r");
            if (!f) { std::lock_guard<std::mutex> l(mu_desc_); d->estado = "error"; d->registro = "couldn't start the download"; return; }
            char b[4096];
            std::string linea;
            int c;
            while ((c = std::fgetc(f)) != EOF) {
                if (c == '\r' || c == '\n') {
                    if (!linea.empty()) {
                        std::lock_guard<std::mutex> l(mu_desc_);
                        static const std::regex pct(R"((\d{1,3}(?:[.,]\d)?)\s?%)");
                        std::smatch mm;
                        if (std::regex_search(linea, mm, pct)) d->progreso = std::min(100.0, std::atof(mm[1].str().c_str()));
                        if (c == '\n') d->registro += linea + "\n";
                        if (d->registro.size() > 6000) d->registro = d->registro.substr(d->registro.size() - 4000);
                    }
                    linea.clear();
                } else linea += (char) c;
            }
            (void) b;
            const int rc = cerrar_proceso(f);
            std::lock_guard<std::mutex> l(mu_desc_);
            d->estado = rc == 0 ? "hecha" : "error";
            if (rc == 0) d->progreso = 100;
        }).detach();
    }

    // 💽 Lleva un modelo a otro disco en segundo plano: sale con las descargas, con su avance.
    bool mudar(const std::string & pedido, const std::string & disco, jsonv & r, std::string & err) {
        const std::vector<Disco> discos = listar_discos(false);
        fs::path destino, archivo;
        std::string id;
        bool en_cat = false;
        if (!elegir_disco(disco, discos, destino, err)) return false;
        if (destino.empty()) destino = carpeta_modelos_normal();
        if (!resolver_modelo(pedido, archivo, id, en_cat)) {
            err = disco_que_falta(pedido);
            if (err.empty()) err = "«" + pedido + "» isn't installed";
            return false;
        }
        const auto es_este = [&](const std::string & nombre) {
            fs::path f;
            std::string x;
            bool en = false;
            return resolver_modelo(nombre, f, x, en) && misma_ruta(f, archivo);
        };
        std::string abriendo;
        {
            std::lock_guard<std::mutex> l(mu_aj_);
            abriendo = cargando_;
        }
        if (!abriendo.empty() && es_este(abriendo)) { err = "it's opening right now: try again when it's done"; return false; }
        {   // Abierto no se puede mover: se cierra (y se vuelve a abrir con el siguiente mensaje).
            std::vector<std::shared_ptr<ModeloCargado>> fuera;
            std::lock_guard<std::mutex> l(mu_pool_);
            if (mudando_.count(ruta_txt(archivo))) { err = "it's already being moved"; return false; }
            for (auto it = cargados_.begin(); it != cargados_.end();) {
                if (!it->second->motor->local() || !es_este(it->first)) { ++it; continue; }
                if (it->second->ocupado()) { err = "it's answering right now: try again when it finishes"; return false; }
                fuera.push_back(it->second);
                it = cargados_.erase(it);
            }
            mudando_.insert(ruta_txt(archivo));
        }
        auto d = std::make_shared<Descarga>();
        std::lock_guard<std::mutex> l(mu_desc_);
        d->id = (int) descargas_.size() + 1;
        d->mudanza = true;
        d->modelo = id;
        const Disco * a = disco_de(discos, destino);
        d->cuant = "→ " + (a ? a->id : ruta_txt(destino));
        d->empezada = ahora();
        d->registro = "Moving it to " + ruta_txt(destino) + "\n";
        descargas_.push_back(d);
        r = {{"id", d->id}};
        mudanzas_.emplace_back([this, d, pedido, destino, archivo] {
            std::lock_guard<std::mutex> turno(mu_mudanza_);  // (de una en una: dos a la vez en los mismos discos van más lentas)
            Mudado m;
            std::string e = "stopped: everything is still where it was";
            const bool ok = !d->parar && !parando_ && mover_modelo(pedido, destino, false, [&](double pct, double) {
                std::lock_guard<std::mutex> l2(mu_desc_);
                d->progreso = pct;
            }, [&] { return !d->parar.load() && !parando_.load(); }, m, e);
            if (ok) recordar_carpeta(destino);
            {
                std::lock_guard<std::mutex> l2(mu_pool_);
                mudando_.erase(ruta_txt(archivo));
            }
            std::lock_guard<std::mutex> l2(mu_desc_);
            d->estado = ok ? "hecha" : "error";
            if (ok) d->progreso = 100;
            d->registro += !ok ? "✗ " + e + "\n" : m.ya ? std::string("✓ It was already there.\n") : "✓ " + std::string(m.copiado ? "Copied " : "Moved ") + gb(m.bytes) + "\n";
            for (const auto & f : m.sin_borrar) d->registro += "⚠ The old copy couldn't be deleted: " + ruta_txt(f) + "\n";
        });
        return true;
    }

    // 🚫 Las gráficas que no van, miradas ahora (cada 10 s): la que vuelve a ir no se puede usar hasta abrir Cece otra vez.
    jsonv paradas_json() {
        std::lock_guard<std::mutex> l(mu_paradas_);
        const auto t = std::chrono::steady_clock::now();
        if (!paradas_.is_null() && t - paradas_de_ < std::chrono::seconds(10)) return paradas_;
        const Equipo e = equipo_de_ahora();
        const std::vector<GpuParada> ahora = gpus_paradas(e.vistas, true);
        paradas_ = jsonv::array();
        for (const GpuParada & p : ahora) paradas_.push_back({{"nombre", p.nombre}, {"por_que", p.por_que}, {"avisar", p.avisar}});
        for (const GpuParada & p : e.paradas)
            if (p.avisar && std::none_of(ahora.begin(), ahora.end(), [&](const GpuParada & x) { return x.nombre == p.nombre; }))
                paradas_.push_back({{"nombre", p.nombre}, {"por_que", "it works again. Close Cece and open it to use it."}, {"avisar", true}});
        paradas_de_ = t;
        return paradas_;
    }

    // 🎮 Las gráficas del equipo y cuáles usa la IA.
    jsonv graficas_json() {
        const Equipo e = equipo_de_ahora();
        const jsonv op = cargar_config().value("opciones", jsonv::object());
        const Args a = ajustes();
        jsonv r = {{"elegido", op.value("gpu", std::string())}, {"a_mano", e.gpus_a_mano}, {"solo_cpu", a.tiene("--cpu") || minus(a.str("--backend")) == "cpu"}, {"usa", nombres_gpus(e.gpus)}, {"faltan", e.gpus_que_faltan}, {"paradas", paradas_json()}, {"notas", notas_gpus(e)},
                   {"gpus", jsonv::array()}};
        for (const Gpu & g : e.vistas) {
            jsonv b = jsonv::array();
            for (const auto & x : g.nombres) b.push_back(x.first);
            r["gpus"].push_back({{"n", g.n}, {"nombre", clave_gpu(e.vistas, (size_t) g.n)}, {"total", g.total}, {"integrada", g.integrada}, {"backends", b},
                                 {"usada", std::any_of(e.gpus.begin(), e.gpus.end(), [&](const Gpu & x) { return x.n == g.n; })}});
        }
        return r;
    }

    // 💽 Los discos, qué modelos hay en cada uno y dónde se instalan los nuevos.
    jsonv discos_json() {
        const std::vector<Disco> discos = listar_discos();
        const auto modelos = modelos_y_discos();
        const Disco * elegido = disco_de(discos, carpeta_modelos());
        jsonv r = {{"carpeta", ruta_txt(carpeta_modelos())}, {"falta", ruta_txt(carpeta_modelos_que_falta())}, {"discos", jsonv::array()}};
        for (const Disco & d : discos) {
            jsonv m = jsonv::array();
            for (const auto & x : modelos)
                if (!x.falta && disco_de(discos, x.archivo) == &d) m.push_back({{"id", x.id}, {"bytes", x.bytes}, {"de_cece", !carpeta_modelos_de(x.archivo).empty()}});
            r["discos"].push_back({{"id", d.id}, {"nombre", d.nombre}, {"tipo", d.tipo}, {"libre", d.libre}, {"total", d.total}, {"elegido", &d == elegido}, {"lento", d.lento},
                                   {"fat32", d.archivos_4gb}, {"modelos", m}});
        }
        return r;
    }

    jsonv descargas_json() {
        std::lock_guard<std::mutex> l(mu_desc_);
        jsonv r = jsonv::array();
        for (auto it = descargas_.rbegin(); it != descargas_.rend(); ++it) {
            const auto & d = **it;
            r.push_back({{"id", d.id}, {"modelo", d.modelo}, {"cuant", d.cuant}, {"estado", d.estado}, {"progreso", d.progreso},
                         {"registro", d.registro}, {"empezada", d.empezada}, {"mudanza", d.mudanza}});
        }
        return r;
    }

    jsonv config_json() {
        const json c = cargar_config();
        const jsonv op = c.value("opciones", jsonv::object());
        jsonv r = jsonv::array();
        for (const Ajuste & x : kAjustes)
            r.push_back({{"clave", x.clave}, {"valores", x.valores}, {"que", x.ayuda}, {"valor", op.value(x.clave, std::string())}});
        return r;
    }

    bool poner_ajuste(const std::string & clave, const std::string & valor, std::string & err) {
        const Ajuste * x = buscar_ajuste(clave);
        if (!x) { err = "I don't know the setting «" + clave + "»"; return false; }
        const std::string k = x->clave;
        if (k == "gpu") { if (!guardar_gpus(valor, equipo_de_ahora(), err)) return false; }  // 🎮💽 (se comprueban con lo que hay en el equipo)
        else if (k == "disco") { if (!guardar_disco(valor, listar_discos(false), err)) return false; }
        else {
            json c = cargar_config();
            if (valor.empty()) {
                if (c.contains("opciones")) c["opciones"].erase(k);
            } else {
                const std::string v = valor_ajuste(*x, valor, err);
                if (!err.empty()) return false;
                c["opciones"][k] = v;
            }
            guardar_config(c);
        }
        recargar_ajustes(k);
        return true;
    }

    // Chat del panel: como el de la terminal (se guarda en el historial, con la memoria a largo plazo y, si se elige,
    // un agente con sus herramientas), pero escribiendo al navegador.
    void chat_panel(const httplib::Request & q, httplib::Response & res) {
        jsonv j;
        if (!leer_cuerpo(q, j)) return error_openai(res, 400, "the body isn't JSON");
        std::string texto = j.value("mensaje", "");
        // 📎 Lo que se adjunta desde el panel: imágenes (data URL), archivos (base64, con su nombre) y la pantalla.
        std::vector<std::string> imagenes;
        std::string adjunto, aviso_adj, de_skill;
        if (j.contains("imagenes") && j["imagenes"].is_array())
            for (const auto & x : j["imagenes"])
                if (x.is_string()) {
                    const std::string f = adjuntos::imagen_de_api(x.get<std::string>());
                    if (!f.empty()) imagenes.push_back(f);
                    else aviso_adj += "an image couldn't be read (PNG, JPG, GIF, BMP or WebP). ";
                }
        if (j.contains("archivos") && j["archivos"].is_array())
            for (const auto & x : j["archivos"]) {
                if (!x.is_object()) continue;
                std::string nombre = ruta_txt(ruta(x.value("nombre", std::string("archivo"))).filename());
                if (nombre.empty() || nombre == "." || nombre == "..") nombre = "archivo";
                const std::string datos = adjuntos::desde_base64(x.value("datos", std::string()));
                if (datos.empty()) continue;
                std::error_code ec;
                const fs::path dir = adjuntos::carpeta() / ("panel-" + id_aleatorio("", 8));
                fs::create_directories(dir, ec);
                const fs::path f = dir / ruta(nombre);
                if (!escribir_archivo(f, datos)) continue;
                const adjuntos::Adjunto a = adjuntos::leer(f);
                if (!a.ok) { aviso_adj += a.error + ". "; continue; }
                imagenes.insert(imagenes.end(), a.imagenes.begin(), a.imagenes.end());
                if (!a.texto.empty()) adjunto += (adjunto.empty() ? "" : "\n\n") + a.texto;
            }
        std::vector<std::string> laminas;  // (las de los vídeos van delante: su texto las cuenta desde la primera)
        if (j.contains("subidos") && j["subidos"].is_array())  // 🎬 lo que ya se subió en trozos
            for (const auto & x : j["subidos"]) {
                const std::string id = x.is_string() ? x.get<std::string>() : "";
                std::string t;
                if (!std::regex_match(id, std::regex("[A-Za-z0-9]{20}")) || !leer_archivo(adjuntos::carpeta() / ("subido-" + id + ".json"), t)) { aviso_adj += "an attachment got lost: attach it again. "; continue; }
                const jsonv a = jsonv::parse(t, nullptr, false);
                if (!a.is_object()) continue;
                for (const auto & f : a.value("imagenes", std::vector<std::string>{})) laminas.push_back(f);
                if (const std::string y = a.value("texto", std::string()); !y.empty()) adjunto += (adjunto.empty() ? "" : "\n\n") + y;
                std::error_code ec;
                fs::remove(adjuntos::carpeta() / ("subido-" + id + ".json"), ec);
            }
        imagenes.insert(imagenes.begin(), laminas.begin(), laminas.end());
        const bool con_pantalla = j.value("pantalla", false);
        if (recortar(texto).empty() && imagenes.empty() && adjunto.empty() && !con_pantalla) return error_openai(res, 400, "the message is missing");
        if (recortar(texto).empty()) texto = "What do you see?";
        // 📚 «/nombre lo que quieras»: las instrucciones de esa skill van delante, como algo adjunto.
        if (texto[0] == '/')
            if (const std::string ins = repos::con_barra(texto, de_skill); !ins.empty()) adjunto = ins + (adjunto.empty() ? "" : "\n\n" + adjunto);
        auto chat = std::make_shared<Chat>();
        const std::string cid = j.value("chat", "");
        if (!cid.empty() && (!std::regex_match(cid, std::regex("[A-Za-z0-9._-]{1,120}")) || !cargar_chat(cid, *chat)))
            return error_openai(res, 404, "I can't find that chat");
        const std::string agente = j.value("agente", "");
        const std::string pedido = j.value("modelo", chat->modelo);
        const std::string nivel = j.value("nivel", "");
        const bool con_memoria = j.value("memoria", true);
        const bool con_docs = j.value("documentos", false);
        const bool web = j.value("web", true), vivo = j.value("vivo", false), por_voz = j.value("voz", false);
        // 🧭 El modo, la carpeta y el permiso de esta sesión (sin decirlos, los que tenía).
        if (j.contains("modo")) {
            const std::string m = j.value("modo", "");
            if (!m.empty() && m != "chat" && m != "estandar" && m != "plan") return error_openai(res, 400, "unknown mode");
            chat->modo = m == "chat" ? "" : m;
        }
        if (j.contains("acceso")) {
            const std::string m = j.value("acceso", "");
            if (!m.empty() && m != "leer" && m != "preguntar" && m != "libre") return error_openai(res, 400, "unknown access");
            chat->acceso = m;
        }
        if (j.contains("carpeta")) {
            const std::string c = recortar(j.value("carpeta", ""));
            std::error_code ec;
            if (!c.empty() && (!ruta(c).is_absolute() || !fs::is_directory(ruta(c), ec))) return error_openai(res, 400, "that folder doesn't exist: " + c);
            chat->carpeta = c;
        }
        const bool sin_herramientas = j.value("sin_herramientas", false);
        sse(res, [this, chat, sin_herramientas, texto, agente, pedido, nivel, con_memoria, con_docs, web, vivo, por_voz, imagenes, adjunto, aviso_adj, de_skill, con_pantalla](httplib::DataSink & sink) {
            EmisorPanel em;
            em.sink = &sink;
            em.corrida = std::make_shared<CorridaChat>();
            em.corrida->numero = ++ultima_corrida_;
            em.ultima = &ultima_corrida_;
            em.seguir = agente.empty() && chat->modo.empty() && !vivo;
            em.latir();
            if (!aviso_adj.empty()) em.dato({{"tipo", "aviso"}, {"texto", "⚠ " + aviso_adj}});
            if (!de_skill.empty()) em.dato({{"tipo", "aviso"}, {"texto", "📚 With «" + de_skill + "»"}});
            Mensaje u;
            u.rol = "user";
            u.texto = adjunto.empty() ? texto : adjunto + "\n\n" + texto;
            u.adjunto = adjunto.empty() ? 0 : adjunto.size() + 2;
            u.imagenes = imagenes;
            if (con_pantalla) {  // 🖥 la pantalla de este equipo, ahora (las capturas anteriores dejan de ir al modelo)
                std::string err;
                const std::string f = adjuntos::captura(1280, err);
                if (f.empty()) em.dato({{"tipo", "aviso"}, {"texto", "⚠ " + err}});
                else {
                    quitar_capturas(chat->mensajes);
                    u.imagenes.push_back(f);
                    em.dato({{"tipo", "aviso"}, {"texto", "🖥 With a screenshot"}, {"imagen", ruta_txt(ruta(f).filename())}});
                }
            }
            u.hora = ahora();
            chat->mensajes.push_back(u);
            // 🧠 memoria: «recuerda que…» / «olvida que…»
            std::vector<DatoMemoria> memoria;
            if (con_memoria) {
                std::lock_guard<std::recursive_mutex> l(mu_memoria());
                memoria = cargar_memoria();
                std::string dato;
                const int que = memoria_pedida(texto, dato);
                Destino d;
                const bool nube = destino_de_texto(resolver(pedido, nullptr), d);
                if (que > 0 && memoria_anadir(memoria, dato, nube) && guardar_memoria(memoria)) em.dato({{"tipo", "aviso"}, {"texto", "🧠 Noted in memory"}});
                else if (que < 0 && memoria_quitar_texto(memoria, dato) > 0 && guardar_memoria(memoria)) em.dato({{"tipo", "aviso"}, {"texto", "🧠 Forgotten"}});
                if (que != 0) olvidar_bloques();
            }
            // Se guarda ya: si algo falla o te vas, la pregunta no se pierde.
            guardar_chat(*chat);
            const std::string cid = chat->id;
            {
                std::lock_guard<std::mutex> l(mu_corridas_);
                corridas_[cid] = em.corrida;
            }
            em.dato({{"tipo", "inicio"}, {"chat", cid}});
            ConversacionAgente conv;
            conv.web = web;
            conv.sin_manos = sin_herramientas;  // (lo pone movil.hpp a lo que llega de fuera, o si el programa va de administrador)
            conv.vivo = vivo;
            conv.por_voz = por_voz;
            conv.permisos = std::make_shared<std::set<std::string>>();
            conv.agente = vivo && agente.empty() ? "operador" : agente;  // (en directo, además de ver, actúa)
            const bool con_manos = !conv.agente.empty() || (chat->modo == "estandar" && !sin_herramientas);
            std::unique_ptr<ProyectoNuevo> proyecto;  // 📁 sin carpeta elegida, la de su proyecto
            if (con_manos && chat->carpeta.empty() && carpeta_espacio() == fs::weakly_canonical(carpeta_proyectos()))
                proyecto = std::make_unique<ProyectoNuevo>(chat->mensajes.size() > 1 && !chat->titulo.empty() && recortar(texto).size() < 25 ? chat->titulo : texto);
            const EnCarpeta en_carpeta(proyecto ? ruta_txt(proyecto->p) : chat->carpeta);
            const bool con_modo = conv.agente.empty() && !chat->modo.empty() && !sin_herramientas;
            if (con_modo) conv.agente = chat->modo;
            conv.acceso = chat->modo == "plan" ? "leer" : chat->acceso;
            conv.tareas = std::make_shared<nlohmann::ordered_json>(chat->tareas);
            conv.modelo = con_modo && (pedido.empty() || empieza(pedido, "agente:")) ? modelo_defecto() : pedido;
            conv.nivel = nivel;
            conv.sistema = chat->sistema;
            conv.memoria = memoria;
            conv.chat = cid;
            if (con_docs) {
                const std::string ctx = rag_.contexto(texto, 6);
                if (!ctx.empty()) {
                    conv.sistema += (conv.sistema.empty() ? "" : "\n\n") + ctx;
                    em.dato({{"tipo", "aviso"}, {"texto", "📚 With pieces of your documents"}});
                }
            }
            if (con_modo) {
                conv.sistema += instrucciones_carpeta(chat->tareas);
                const auto primero = std::find_if(chat->mensajes.begin(), chat->mensajes.end(), [](const Mensaje & m) { return m.rol == "user"; });
                if (const std::string sk = repos::bloque(primero == chat->mensajes.end() ? texto : primero->texto.substr(std::min(primero->adjunto, primero->texto.size()))); !sk.empty()) conv.sistema += "\n\n" + sk;
            }
            const std::string modelo_usado = correr_agente(conv, chat->mensajes, em);
            if (conv.tareas) chat->tareas = *conv.tareas;
            if (proyecto && proyecto->usado()) chat->carpeta = ruta_txt(proyecto->p);
            chat->modelo = agente.empty() ? modelo_usado : "agente:" + agente;
            if (chat->mensajes.empty()) { borrar_chat(cid); chat->id.clear(); }  // (era nuevo y no se pudo ni empezar)
            guardar_chat(*chat);
            {
                std::lock_guard<std::mutex> l(mu_corridas_);
                if (const auto it = corridas_.find(cid); it != corridas_.end() && it->second == em.corrida) corridas_.erase(it);
            }
            jsonv fin = {{"tipo", "fin"}, {"chat", chat->id}, {"modelo", conv.quien.empty() ? modelo_usado : empieza(modelo_usado, "cloud:") ? "☁️ " + conv.quien : conv.quien + " (for " + modelo_usado + ")"}, {"tok_s", conv.tok_s}, {"tokens", conv.tokens}, {"contexto", conv.contexto}, {"usados", conv.usados}, {"pasos", conv.pasos}, {"carpeta", chat->carpeta}};
            // (le hablaste justo cuando acababa: que no se pierda; el panel lo manda como un mensaje más)
            if (const std::string resto = em.corrida ? recortar(em.corrida->tomar()) : std::string(); !resto.empty()) fin["sin_leer"] = resto;
            em.dato(fin);
            titular(*chat, conv, modelo_usado, em);
            if (con_memoria) anotar(*chat, conv, modelo_usado, em);
        });
    }

    // 🧠 La memoria que va en las instrucciones de un chat es la misma mientras dure: si cambiara con cada nota, un modelo de este equipo
    // tendría que volver a leer la conversación entera (lo nuevo ya lo tiene en ella).  Al borrar algo, se rehace.
    std::mutex mu_bloques_;
    std::map<std::string, std::vector<DatoMemoria>> bloques_;
    void olvidar_bloques() {
        { std::lock_guard<std::mutex> l(mu_bloques_); bloques_.clear(); }
        olvidar_leido_todos("*");  // (lo que olvida, tampoco en lo ya leído)
    }
    // 📌 Lo que el motor rápido guarda de una charla (o de todas, «*»), fuera: del disco y del que esté abierto.
    void olvidar_leido_todos(const std::string & charla) {
        std::vector<std::shared_ptr<ModeloCargado>> v;
        {
            std::lock_guard<std::mutex> l(mu_pool_);
            for (const auto & [k, mc] : cargados_) if (mc && mc->motor) v.push_back(mc);
        }
        for (const auto & mc : v) mc->motor->olvidar_charla(charla);
        olvidar_leido(charla);
    }
    std::string con_su_memoria(const std::string & sistema, const ConversacionAgente & conv, bool nube, uint32_t ctx) {
        if (conv.memoria.empty()) return sistema;
        std::string texto;
        std::vector<DatoMemoria> va;
        const std::string k = conv.chat + (nube ? "|n" : "|l");
        std::lock_guard<std::mutex> l(mu_bloques_);
        if (const auto it = bloques_.find(k); it != bloques_.end() && !conv.chat.empty()) va = it->second;
        else {
            va = memoria_que_va(conv.memoria, nube, conv.pregunta, std::clamp<size_t>((size_t) ctx / 8, 600, 5000));
            if (bloques_.size() > 200) bloques_.clear();
            if (!conv.chat.empty()) bloques_[k] = va;
        }
        return sistema_con_memoria(sistema, va);
    }

    // 📁 Lo que el agente sabe de su carpeta: dónde está, sus instrucciones (AGENTS.md o CLAUDE.md) y su lista de antes.
    static std::string instrucciones_carpeta(const nlohmann::ordered_json & tareas) {
        const fs::path c = carpeta_espacio();
        std::string s = "\n\nWork folder: " + ruta_txt(c) + " (paths are relative to it). Today: " + ahora("%Y-%m-%d") + ".";
        std::error_code ec;
        if (c.parent_path() == fs::weakly_canonical(carpeta_proyectos(), ec)) s += " It's the folder of this project alone: put its files right in it.";
        for (const char * n : {"AGENTS.md", "CLAUDE.md"}) {
            std::string t;
            if (!leer_archivo(c / n, t) || recortar(t).empty()) continue;
            s += std::string("\n\n[") + n + ", the instructions of this folder]\n" + cortar(t, 12000);
            break;
        }
        if (tareas.is_array() && !tareas.empty()) s += "\n\nYour list from before: " + tareas.dump();
        return s;
    }

    // 🤖 Una vuelta de agente: el modelo responde y, si pide herramientas, se ejecutan (con permiso) y sigue.  Los
    // mensajes nuevos se añaden a `mensajes`.  Devuelve el modelo que respondió.
    std::string correr_agente(ConversacionAgente & conv, std::vector<Mensaje> & mensajes, EmisorSSE & em) {
        PeticionIA p;
        p.api = "panel";
        p.modelo = conv.modelo;
        p.nivel = conv.nivel;
        p.con_razon = true;
        p.mensajes = mensajes;
        p.charla = conv.chat;
        p.cambia = recortar(conv.sistema);  // (lo fijo, en p.sistema: ver con_instrucciones)
        // 🎤 (con el mensaje y no en las instrucciones: así no hay que volver a leer la conversación al cambiar de voz a teclado)
        if (conv.por_voz && !p.mensajes.empty())
            p.mensajes.back().texto += "\n\n[Notice from the app: the user said this out loud (a transcription: it may have mistakes) and hears your answer. Answer the way people "
                                       "talk: a few short sentences, in the language they spoke, no lists, tables, headings, emojis or links; code and long texts go in files.]";
        if (!conv.agente.empty()) agentes_.aplicar(conv.agente, p, true);
        // 🔒 Un ayudante de un modelo de este equipo, también en este equipo (aunque su agente tenga puesto uno por API).
        if (Destino d; conv.solo_local && destino_de_texto(p.modelo, d)) p.modelo = conv.modelo;
        std::shared_ptr<ModeloCargado> mc;
        std::string modelo, err;
        // (abrir un modelo grande puede tardar minutos: el panel va contando cómo va)
        const auto contando = [&em](const std::function<void()> & abrir) {
            g_al_cargar = [&em](const std::string & t) { em.dato({{"tipo", "estado"}, {"texto", t}}); };
            sigue_ahi_ = [&em] { return em.vivo(); };
            abrir();
            sigue_ahi_ = nullptr;
            g_al_cargar = nullptr;
            em.dato({{"tipo", "estado"}, {"texto", ""}});
        };
        bool listo = false;
        contando([&] { listo = preparar(p, mc, modelo, err); });
        if (listo && !mc->motor->local()) {
            // 🔒 Pediste uno de este equipo y ya no está: no se manda a una empresa por su cuenta.
            Destino d;
            const std::string q = minus(recortar(conv.modelo));
            const bool a_mano = !q.empty() && q != "auto" && q != "cece" && q != "default" && !empieza(q, "agente:") && !destino_de_texto(conv.modelo, d);
            if (conv.solo_local || (a_mano && conv.agente.empty())) {
                listo = false;
                err = "«" + conv.modelo + "» isn't on this computer any more: choose another model (I haven't sent this to any company)";
            }
        }
        if (!listo) {
            em.dato({{"tipo", "error"}, {"texto", err}});
            mensajes.pop_back();
            return modelo;
        }
        const bool aqui = mc->motor->local();
        const ParaNube para_nube(!aqui);
        conv.local = aqui;
        if (!mensajes.empty()) mensajes.back().local = p.mensajes.back().local = aqui;
        for (const auto & m : p.mensajes) if (m.rol == "user") conv.pregunta = m.texto;
        p.cambia = con_su_memoria(p.cambia, conv, !aqui, mc->motor->contexto());
        // 🎥 En directo hacen falta ojos: si el modelo los tiene y se abrió sin ellos, se vuelve a abrir (se prueba una vez).
        if (conv.vivo && mc && mc->motor->local() && !mc->motor->ve_imagenes() && tiene_ojos(modelo)) {
            const auto apuntado = [&](bool nuevo) {
                std::lock_guard<std::mutex> l(mu_corridas_);
                return nuevo ? !sin_ojos_.insert(modelo).second : sin_ojos_.count(modelo) > 0;
            };
            if (!apuntado(false)) {
                mc.reset();
                contando([&] {
                    mc = abrir_con_vision(modelo, err);
                    if (!mc || !mc->motor->ve_imagenes()) apuntado(true);
                    if (!mc) mc = obtener(modelo, err);
                });
                if (!mc) {
                    em.dato({{"tipo", "error"}, {"texto", err}});
                    mensajes.pop_back();
                    return modelo;
                }
            }
        }
        const auto ag = conv.agente.empty() ? std::nullopt : agentes_.buscar(conv.agente);
        std::vector<std::string> permitidas = ag ? ag->herramientas : std::vector<std::string>{};
        if (conv.profundidad > 0) {  // 🐝 (un ayudante no crea ayudantes ni lleva la lista)
            const auto sobra = [](const std::string & n) { return n == "mini_agentes" || n == "tareas"; };
            permitidas.erase(std::remove_if(permitidas.begin(), permitidas.end(), sobra), permitidas.end());
            p.herramientas.erase(std::remove_if(p.herramientas.begin(), p.herramientas.end(), [&](const HerramientaAPI & h) { return sobra(h.nombre); }), p.herramientas.end());
        }
        conv.aprobar_auto = (ag && ag->aprobar_auto) || conv.acceso == "libre";
        conv.emisor = &em;
        // 🤖 Un agente con «equipo» controla el ordenador entero (sin pedir permiso; solo puede preguntar).
        std::unique_ptr<AgenteEquipo> eq;
        if (ag && std::find(ag->herramientas.begin(), ag->herramientas.end(), "equipo") != ag->herramientas.end()) {
            eq = std::make_unique<AgenteEquipo>();
            eq->carpeta = carpeta_espacio();
            eq->ve_imagenes = mc && mc->motor->ve_imagenes();
            // 🔐 «ask»: cada acción se pregunta en el panel.  «admin» sin haber abierto Cece como administrador: el aviso de
            // Windows sale con cada orden que lo necesite.
            eq->permisos = permisos_agente();
            eq->permiso = [this, &conv](const std::string & n, const jsonv & a, bool admin) { return pedir_permiso(n, a, conv, admin); };
            eq->preguntar = [this, &em](const std::string & q) { return preguntar_usuario(q, &em); };
            for (const auto & h : herramientas_equipo()) p.herramientas.push_back(h);
            p.sistema = eq->instrucciones() + (p.sistema.empty() ? "" : "\n\n" + p.sistema);
            p.cambia = eq->donde() + " Today: " + ahora("%Y-%m-%d") + "." + (p.cambia.empty() ? "" : "\n\n" + p.cambia);
            conv.aprobar_auto = !eq->pregunta_antes();
        }
        // 🖐 Una sesión normal también tiene manos: el navegador y las aplicaciones de este equipo (y una charla, si se lo pides).
        std::unique_ptr<AgenteEquipo> mano;
        if (!eq && !conv.sin_manos && !p.sin_herramientas && conv.profundidad == 0) {
            const bool estandar = conv.agente == "estandar" && conv.acceso != "leer";
            bool charla = false;
            if (conv.agente.empty() && conv.web)
                for (const auto & m : mensajes)  // (si ya las usó en esta charla, las sigue teniendo)
                    charla = charla || (m.rol == "assistant" ? contiene(m.texto, "{\"arguments\":{\"accion\"") && contiene(m.texto, "\"navegador\"") : &m == &mensajes.back() && pide_manos(m.texto));
            if ((estandar || charla) && cargar_config().value("opciones", jsonv::object()).value("manos", std::string("si")) != "no" && !ajustes().tiene("--sin-manos")) {
                mano = std::make_unique<AgenteEquipo>();
                mano->carpeta = carpeta_espacio();
                mano->ve_imagenes = mc && mc->motor->ve_imagenes();
                mano->permisos = conv.acceso == "libre" && estandar ? Permisos::Libre : Permisos::Preguntar;
                mano->permiso = [this, &conv](const std::string & n, const jsonv & a, bool admin) { return pedir_permiso(n, a, conv, admin); };
                if (mc && mc->motor->local()) mano->lado = 1024;
                std::string pq;
                const bool pantalla = equipo::disponible(pq);
                if (pantalla) equipo::escala_por_defecto(mano->lado);
                for (const auto & h : herramientas_equipo())
                    if (((es_de_manos(h.nombre) && (pantalla || h.nombre == "navegador" || h.nombre == "terminal" || h.nombre == "esperar")) || (estandar && es_de_crear(h.nombre))) &&
                        std::none_of(p.herramientas.begin(), p.herramientas.end(), [&](const HerramientaAPI & x) { return x.nombre == h.nombre; })) p.herramientas.push_back(h);
                p.sistema += (p.sistema.empty() ? "" : "\n\n") + AgenteEquipo::instrucciones_manos(pantalla, mano->ve_imagenes, estandar);
            }
        }
        AgenteEquipo * const manos = eq ? eq.get() : mano.get();
        // 🌐 Internet, sin preguntar cada vez (el botón «web» del chat; ajuste «internet»).
        const char * ctx_prueba = std::getenv("CECE_PRUEBA_CONTEXTO");
        const uint32_t ctx = ctx_prueba ? (uint32_t) std::atoi(ctx_prueba) : mc->motor->contexto();
        const bool con_web = conv.web && ctx >= 4096 && minus(ajustes().str("--internet", "auto")) != "no" &&
                             cargar_config().value("opciones", jsonv::object()).value("internet", std::string("auto")) != "no";
        if (con_web) {
            for (const auto & h : internet::herramientas())
                if (std::none_of(p.herramientas.begin(), p.herramientas.end(), [&](const HerramientaAPI & x) { return x.nombre == h.nombre; })) p.herramientas.push_back(h);
            p.sistema = internet::instrucciones() + (p.sistema.empty() ? "" : "\n\n" + p.sistema);
            if (!contiene(p.cambia, "Today: ")) p.cambia = "Today: " + ahora("%Y-%m-%d") + "." + (p.cambia.empty() ? "" : "\n\n" + p.cambia);
            p.solo_web = conv.agente.empty() && !mano;
        }
        // 🧹 Lo mismo dos veces solo confunde: con sus manos y con internet, sobran los plugins de serie que hacen eso.
        p.herramientas.erase(std::remove_if(p.herramientas.begin(), p.herramientas.end(), [&](const HerramientaAPI & h) {
            if (manos && (empieza(h.nombre, "plugin_chrome_") || h.nombre == "plugin_leer_archivo" || h.nombre == "plugin_listar_carpeta")) return true;
            return con_web && (h.nombre == "plugin_web_leer" || h.nombre == "plugin_web_resumen");
        }), p.herramientas.end());
        const std::string buscador = cargar_config().value("opciones", jsonv::object()).value("buscador", ajustes().str("--buscador", "auto"));
        const bool ve = mc->motor->ve_imagenes();
        const long max_rondas = conv.agente.empty() ? (mano ? 40 : 10) : conv.agente == "estandar" && conv.profundidad == 0 ? 80 : 24;
        conv.contexto = ctx;
        // 🎥 El agente mira la pantalla sin parar: nada de fotos (ni en el disco ni en el chat).
        std::unique_ptr<Ojo::Sesion> mirando;
        if (eq) {
            std::string pq;
            eq->vivo = equipo::disponible(pq);
            if (mc->motor->local()) eq->lado = 1024;  // (menos que leer en cada paso)
            if (eq->vivo) mirando = std::make_unique<Ojo::Sesion>();
            if (conv.vivo && eq->vivo && !eq->ve_imagenes && !p.mensajes.empty())
                p.mensajes.back().texto += "\n(the screen now)\n" + vista::marcada(vista::en_texto(eq->lado, true, 45, 80));
            if (conv.vivo && !eq->vivo) em.dato({{"tipo", "aviso"}, {"texto", "⚠ I can't see the screen of this computer: " + pq}});
        }
        auto * panel = dynamic_cast<EmisorPanel *>(&em);
        const auto tomar_dicho = [&]() { return panel && panel->corrida ? recortar(panel->corrida->tomar()) : std::string(); };
        const auto hay_dicho = [&]() { return panel && panel->corrida && panel->corrida->interrumpir; };
        // (con «equipo», sin límite de pasos: lo paran el panel, el ratón en la esquina o el vigía si repite sin avanzar)
        VigiaAcciones vigia_acc;
        std::string tarea;
        for (auto it = mensajes.rbegin(); it != mensajes.rend(); ++it)
            if (it->rol == "user" && it->texto.find("<tool_response>") == std::string::npos) { tarea = it->texto; break; }
        bool bucle_antes = false;
        for (long ronda = 0; eq || ronda < max_rondas; ++ronda) {
            if (!eq && ronda == max_rondas - 1 && ronda > 0) {  // la última: que no se quede a medias, que responda con lo que tiene
                p.sin_herramientas = true;
                p.cambia += "\n\n[Notice] There are no more tool calls: answer the user now with what you have.";
            }
            if (!mc) {
                contando([&] {
                    mc = obtener(modelo, err);
                    if (mc) asegurar_vision(mc, modelo, p, err);
                });
                if (!mc) { em.dato({{"tipo", "error"}, {"texto", err}}); break; }
            }
            if (eq && eq->vivo && eq->ve_imagenes && !p.mensajes.empty() && p.mensajes.back().rol == "user")
                if (const std::string f = eq->mirar_ahora(); !f.empty()) {  // lo que hay ahora mismo, no lo que había tras la acción
                    quitar_capturas(p.mensajes);
                    p.mensajes.back().imagenes.push_back(f);
                }
            ResultadoIA x = ejecutar(*mc, p, em);
            mc.reset();  // (mientras van las herramientas, otro agente puede necesitar la memoria)
            if (const std::string dicho = tomar_dicho(); !dicho.empty()) {  // 🗣 le has dicho algo a mitad: manda eso
                if (!recortar(x.r.texto).empty()) {
                    Mensaje ia;
                    ia.rol = "assistant";
                    ia.texto = x.r.texto;
                    ia.hora = ahora();
                    ia.local = aqui;
                    mensajes.push_back(ia);
                    p.mensajes.push_back(ia);
                }
                Mensaje u;
                u.rol = "user";
                u.texto = dicho;
                u.hora = ahora();
                u.local = aqui;
                mensajes.push_back(u);
                if (!x.llamadas.empty()) u.texto = "[System note: the actions of your last message were NOT done, because the user spoke] " + u.texto;
                p.mensajes.push_back(u);
                tarea = tarea.empty() ? dicho : tarea + "\nThen the user said: " + dicho;
                em.dato({{"tipo", "dicho"}, {"texto", dicho}});
                continue;
            }
            if (!x.r.error.empty() && x.r.texto.empty() && x.llamadas.empty()) { em.dato({{"tipo", "error"}, {"texto", x.r.error}}); break; }
            conv.tok_s = x.r.tok_s;
            conv.quien = x.r.quien;
            conv.tokens += x.r.tokens;
            conv.usados = x.tok_entrada + x.r.tokens;
            ++conv.pasos;
            if (x.r.cortada) em.dato({{"tipo", "aviso"}, {"texto", "✂️ The answer ran out of room: write «continue» and it goes on."}});
            if (x.r.bucle) em.dato({{"tipo", "aviso"}, {"texto", "🔁 Stopped: it kept repeating the same thing (one copy is kept)."}});
            Mensaje ia;
            ia.rol = "assistant";
            ia.texto = x.texto;
            for (const auto & ll : x.llamadas) ia.texto += (ia.texto.empty() ? "" : "\n") + texto_llamada(ll.nombre, ll.args);
            ia.razonamiento = x.r.razonamiento;
            ia.hora = ahora();
            ia.tok_s = x.r.tok_s;
            ia.local = aqui;
            mensajes.push_back(ia);
            p.mensajes.push_back(ia);
            if (x.llamadas.empty() || !em.vivo()) break;
            std::string resultados, imagen;
            std::vector<std::string> web_imagenes;
            bool parar = false;
            for (const auto & ll : x.llamadas) {
                em.dato({{"tipo", "herramienta"}, {"nombre", ll.nombre}, {"args", ll.args}});
                std::string r;
                if (ll.nombre == kMasHerramientas) {  // 🧰 cómo se usa una de las que van resumidas
                    const std::string cuales = ll.args.is_object() && ll.args.contains("nombres") && ll.args["nombres"].is_string() ? ll.args["nombres"].get<std::string>() : "";
                    for (std::string n : partir(cuales, ',')) if (!(n = recortar(n)).empty()) p.pedidas.insert({n, "plugin_" + n});
                    r = explicar_herramientas(p.herramientas, cuales);
                    em.dato({{"tipo", "resultado"}, {"nombre", ll.nombre}, {"texto", cortar(r, 700)}});
                } else if (manos && es_herramienta_equipo(ll.nombre) && (eq || es_de_manos(ll.nombre) || es_de_crear(ll.nombre))) {
                    const ResultadoEquipo re = manos->ejecutar(ll.nombre, ll.args);
                    r = re.texto;
                    if (!re.imagen.empty()) imagen = re.imagen;
                    parar = parar || re.parar;
                    jsonv ev = {{"tipo", "resultado"}, {"nombre", ll.nombre}, {"texto", cortar(r, 2000)}};
                    if (re.hecho.empty() && !re.imagen.empty() && !adjuntos::es_memoria(re.imagen)) ev["imagen"] = ruta_txt(ruta(re.imagen).filename());
                    em.dato(ev);
                    if (!re.hecho.empty()) contar_hecho(re.hecho, conv, em);
                } else if (con_web && internet::es_mia(ll.nombre)) {
                    // (como mucho una quinta parte del contexto: ≈ 3 letras por token)
                    const internet::Salida x2 = internet::ejecutar(ll.nombre, ll.args, ve || tiene_ojos(modelo), buscador, std::clamp<size_t>((size_t) ctx * 3 / 5, 2000, 24000));
                    r = x2.texto;
                    jsonv ev = {{"tipo", "resultado"}, {"nombre", ll.nombre}, {"texto", cortar(r, 700)}};
                    if (!x2.imagen.empty()) {
                        ev["imagen"] = ruta_txt(ruta(x2.imagen).filename());
                        web_imagenes.push_back(x2.imagen);
                    }
                    em.dato(ev);
                } else if (ll.nombre == "ver_archivo" && !conv.agente.empty() &&
                           (permitidas.empty() || std::find(permitidas.begin(), permitidas.end(), ll.nombre) != permitidas.end())) {  // 👁 una imagen o un vídeo de la carpeta
                    const auto num = [&](const char * k) {
                        if (!ll.args.is_object() || !ll.args.contains(k)) return 0.0;
                        return ll.args[k].is_number() ? ll.args[k].get<double>() : ll.args[k].is_string() ? std::atof(ll.args[k].get<std::string>().c_str()) : 0.0;
                    };
                    const std::string rel = ll.args.is_object() && ll.args.contains("ruta") && ll.args["ruta"].is_string() ? ll.args["ruta"].get<std::string>() : "";
                    fs::path p2;
                    std::error_code ec;
                    std::vector<std::string> ve_estas;
                    if (rel.empty() || !ruta_en_espacio(rel, p2)) r = "ERROR: that path is outside the work folder.";
                    else if (!fs::is_regular_file(p2, ec)) r = "ERROR: it doesn't exist.";
                    else if (adjuntos::parece_video(adjuntos::cabecera(p2))) {
                        const adjuntos::Video v = adjuntos::ver_video(p2, "", num("desde"), num("hasta"));
                        r = v.ok ? v.texto : "ERROR: " + v.error;
                        ve_estas = v.laminas;
                    } else {
                        const adjuntos::Adjunto a = adjuntos::leer(p2);
                        ve_estas = a.imagenes;
                        r = !a.ok ? "ERROR: " + a.error : a.imagenes.empty() ? "It isn't an image or a video: read it with leer_archivo." : a.texto.empty() ? "Here's the image (you have it in front of you)." : a.texto;
                    }
                    jsonv ev = {{"tipo", "resultado"}, {"nombre", ll.nombre}, {"texto", cortar(r, 700)}};
                    if (!ve_estas.empty()) ev["imagen"] = ruta_txt(ruta(ve_estas[0]).filename());
                    web_imagenes.insert(web_imagenes.end(), ve_estas.begin(), ve_estas.end());
                    em.dato(ev);
                } else if (conv.agente.empty()) {
                    r = "ERROR: there's no tool «" + ll.nombre + "».";
                } else {
                    r = herramientas_ejecutar(ll.nombre, ll.args, conv, permitidas);
                    em.dato({{"tipo", "resultado"}, {"nombre", ll.nombre}, {"texto", cortar(r, 2000)}});
                    fs::path pagina;
                    if (ll.nombre == "escribir_archivo" && !empieza(r, "ERROR") && ll.args.is_object() && ll.args.contains("ruta") && ll.args["ruta"].is_string() && es_pagina(ruta(ll.args["ruta"].get<std::string>())) &&
                        ruta_en_espacio(ll.args["ruta"].get<std::string>(), pagina)) contar_hecho(pagina, conv, em);
                }
                resultados += (resultados.empty() ? "" : "\n") + texto_resultado(r);
                if (parar || hay_dicho()) break;
            }
            std::string dicho_ahora;
            if (hay_dicho()) {
                dicho_ahora = tomar_dicho();
                tarea = tarea.empty() ? dicho_ahora : tarea + "\nThen the user said: " + dicho_ahora;
                em.dato({{"tipo", "dicho"}, {"texto", dicho_ahora}});
            }
            Engram::global().aprender(resultados, 64);  // 📖 lo que el agente lee (archivos, salidas)
            bool vigia_para = false;
            if (manos) {
                // 🔁 ¿Repite lo mismo sin avanzar?  Se le avisa; si sigue, se para.  📌 Y que no olvide la tarea.
                std::vector<std::pair<std::string, jsonv>> hechas;
                for (const auto & ll : x.llamadas) hechas.push_back({ll.nombre, ll.args});
                const std::string aviso = vigia_acc.revisar(hechas, vigia_para);
                resultados += aviso;
                if (!aviso.empty()) em.dato({{"tipo", "aviso"}, {"texto", "🔁 " + recortar(aviso)}});
                if (bucle_antes) resultados += "\n[Notice] Your last message was cut because you kept repeating the same thing. Go on with the next step.";
                if (eq && ronda >= 3) resultados += recordar_tarea(tarea);
            }
            bucle_antes = x.r.bucle;
            // Solo la última captura va al modelo (las imágenes que adjuntaste se quedan).
            if (!imagen.empty()) {
                quitar_capturas(mensajes);
                quitar_capturas(p.mensajes);
            }
            Mensaje rm;
            rm.rol = "user";
            rm.texto = resultados;
            if (!dicho_ahora.empty()) rm.texto += "\n\nThe user says now (this is what counts): " + dicho_ahora;
            rm.hora = ahora();
            rm.local = aqui;
            if (!imagen.empty()) rm.imagenes = {imagen};
            rm.imagenes.insert(rm.imagenes.end(), web_imagenes.begin(), web_imagenes.end());
            mensajes.push_back(rm);
            p.mensajes.push_back(rm);
            if (manos) {  // 🧹 solo la última vista de la pantalla y de la página
                podar_vistas(mensajes);
                podar_vistas(p.mensajes);
            }
            if (parar) {
                equipo::frenado() = false;
                em.dato({{"tipo", "aviso"}, {"texto", "🛑 Agent stopped (mouse in the top-left corner)."}});
                break;
            }
            if (vigia_para) {
                em.dato({{"tipo", "aviso"}, {"texto", "🔁 Agent stopped: it kept repeating itself without progress. Type to make it go on."}});
                break;
            }
        }
        conv.ultima = std::make_shared<PeticionIA>(std::move(p));
        return modelo;
    }

    // Un mensaje más detrás de la charla, que no se queda en ella: se contesta sin pensar, pero con lo demás igual (si no, a leerla otra vez).
    static void recado_de(PeticionIA & p) {
        p.recado = true;
        if (p.nivel_charla.empty()) p.nivel_charla = !p.nivel.empty() ? p.nivel : cargar_config().value("opciones", jsonv::object()).value("pensar", std::string("medio"));
    }
    // 🏷 El nombre de la conversación, ya contestada.  No hace esperar: si escribes otra cosa, se deja para la próxima.
    void titular(const Chat & chat, const ConversacionAgente & conv, const std::string & modelo, EmisorPanel & em) {
        if (chat.id.empty() || modelo.empty() || !conv.ultima || !falta_titulo(chat) || !em.corrida || em.corrida->parar) return;
        const uint64_t numero = em.corrida->numero;
        PeticionIA p;
        std::shared_ptr<ModeloCargado> mc;
        std::string real, err;
        const ParaNube para_nube(!conv.local);
        p.modelo = conv.local ? modelo : de_recados(modelo);
        if (ultima_corrida_ != numero || !preparar(p, mc, real, err)) return;
        // (con un modelo de este equipo, un mensaje más al final: lo de antes ya lo tiene leído)
        if (mc->motor->local() && !conv.vivo && !conv.ultima->mensajes.empty() && conv.ultima->mensajes.back().rol == "assistant" &&
            conv.contexto > 0 && conv.usados + 600 < (int) conv.contexto) {
            const auto sitio = p.sitio;
            p = *conv.ultima;
            p.sitio = sitio;
            Mensaje m;
            m.rol = "user";
            m.texto = kPedirTitulo;
            p.mensajes.push_back(m);
            recado_de(p);
        } else p.mensajes.assign(1, titulo_en_corto(chat));
        p.nivel = "no";
        p.max_tokens = 200;
        p.temp = 0.2;
        struct Oye : Emisor {
            const std::atomic<uint64_t> * ultima = nullptr;
            uint64_t numero = 0;
            std::string t;
            void texto(const std::string & s) override { t += s; }
            bool vivo() override { return ultima->load() == numero && t.size() < 300 && recortar(t).find('\n') == std::string::npos; }
        } oye;
        oye.ultima = &ultima_corrida_;
        oye.numero = numero;
        const ResultadoIA x = ejecutar(*mc, p, oye);
        mc.reset();
        if (ultima_corrida_ != numero) return;
        const std::string t = limpiar_titulo(oye.t.empty() ? x.texto : oye.t);
        if (t.empty() || !poner_titulo(chat.id, t, titulo_definitivo(chat))) return;
        em.dato({{"tipo", "titulo"}, {"chat", chat.id}, {"titulo", t}});
    }
    // ☁️ Para estos recados, uno pequeño de la misma empresa (si lo tiene): antes y sin gastar el plan del que usas.
    static std::string de_recados(const std::string & modelo) {
        Destino d;
        if (!destino_de_texto(modelo, d) || es_nube_auto(d.prov)) return modelo;
        const std::string m = modelo_de_recados(*d.prov, d.modelo);
        return m.empty() ? modelo : std::string(d.prov->id) + ":" + m;
    }

    // 🧠 Lo que conviene recordar de ti, anotado sin preguntar (notas.hpp).  Tampoco hace esperar: si escribes, se deja para la próxima.
    void anotar(const Chat & chat, const ConversacionAgente & conv, const std::string & modelo, EmisorPanel & em) {
        if (chat.id.empty() || modelo.empty() || conv.vivo || !conv.ultima || !em.corrida || em.corrida->parar || ajustes().tiene("--sin-notas")) return;
        if (cargar_config().value("opciones", jsonv::object()).value("notas", std::string("si")) == "no") return;
        const uint64_t numero = em.corrida->numero;
        const ParaNube para_nube(!conv.local);
        const std::string cuenta = lo_que_cuenta(chat);
        if (cuenta.empty()) return poner_anotados(chat.id, (int) chat.mensajes.size());
        PeticionIA p;
        std::shared_ptr<ModeloCargado> mc;
        std::string real, err;
        p.modelo = conv.local ? modelo : de_recados(modelo);
        if (ultima_corrida_ != numero || !preparar(p, mc, real, err) || mc->motor->local() != conv.local) return;
        const std::string pide = pedir_notas(cargar_memoria(), !conv.local);
        Mensaje m;
        m.rol = "user";
        // (como el título: con un modelo de este equipo, detrás de la conversación, que ya tiene leída)
        if (conv.local && !conv.ultima->mensajes.empty() && conv.ultima->mensajes.back().rol == "assistant" && conv.contexto > 0 && conv.usados + 1200 < (int) conv.contexto) {
            const auto sitio = p.sitio;
            p = *conv.ultima;
            p.sitio = sitio;
            m.texto = pide;
            p.mensajes.push_back(m);
            recado_de(p);
        } else {
            m.texto = cuenta + "\n\n" + pide;
            p.mensajes.assign(1, m);
        }
        p.nivel = "no";
        p.max_tokens = 220;
        p.temp = 0.2;
        struct Oye : Emisor {
            const std::atomic<uint64_t> * ultima = nullptr;
            uint64_t numero = 0;
            std::string t;
            void texto(const std::string & s) override { t += s; }
            bool vivo() override { return ultima->load() == numero && t.size() < 1200 && !empieza(recortar(t), "NONE"); }
        } oye;
        oye.ultima = &ultima_corrida_;
        oye.numero = numero;
        const ResultadoIA x = ejecutar(*mc, p, oye);
        mc.reset();
        if (ultima_corrida_ != numero || (!x.r.error.empty() && oye.t.empty())) return;  // (no acabó: la próxima vez)
        const auto nuevas = aplicar_notas(oye.t.empty() ? x.texto : oye.t, !conv.local);
        poner_anotados(chat.id, (int) chat.mensajes.size());
        if (!nuevas.empty()) em.dato({{"tipo", "nota"}, {"chat", chat.id}, {"textos", nuevas}});
    }

    // 🐝 Mini agentes: el modelo reparte un trabajo grande entre ayudantes (él mismo, con una conversación limpia cada uno) y recibe lo que
    // trae cada uno.  Con un modelo por API trabajan a la vez; con uno de este equipo, por turnos (salvo que el motor atienda a varios).
    std::string mini_agentes(const jsonv & args, ConversacionAgente & conv) {
        struct Encargo { std::string nombre, tarea, trae; int tokens = 0; };
        std::vector<Encargo> v;
        const jsonv lista = args.is_object() && args.contains("tareas") ? args["tareas"] : jsonv();
        if (lista.is_array())
            for (const auto & t : lista) {
                if (v.size() >= 6) break;
                Encargo e;
                if (t.is_string()) e.tarea = recortar(t.get<std::string>());
                else if (t.is_object()) {
                    const auto de = [&](const char * k) { return t.contains(k) && t[k].is_string() ? recortar(t[k].get<std::string>()) : std::string(); };
                    e.nombre = de("nombre");
                    e.tarea = de("tarea");
                }
                if (e.tarea.empty()) continue;
                if (e.nombre.empty()) e.nombre = "helper " + std::to_string(v.size() + 1);
                e.nombre = cortar(e.nombre, 40);
                v.push_back(std::move(e));
            }
        if (v.empty()) return "ERROR: tell what each helper has to do: {\"tareas\": [{\"nombre\": \"…\", \"tarea\": \"…\"}]}";
        if (conv.profundidad > 0) return "ERROR: a helper can't create more helpers: do it yourself.";
        size_t juntos = 1;
        if (Destino d; !conv.local && destino_de_texto(conv.modelo, d)) {
            const long tpm = es_nube_auto(d.prov) ? 0 : UsoIA::una().cuenta(d.id()).lim.tpm;
            juntos = tpm > 0 && tpm <= 12000 ? 1 : 3;  // (a la vez se quitarían los tokens por minuto unos a otros)
        } else if (conv.local) {
            std::lock_guard<std::mutex> l(mu_pool_);
            const auto it = cargados_.find(resolver(conv.modelo, nullptr));
            if (it != cargados_.end() && it->second->motor && it->second->motor->concurrente()) juntos = 2;
        }
        EmisorSSE * const padre = conv.emisor;
        const auto contar = [&](const jsonv & d) { if (padre) padre->dato(d); };
        jsonv nombres = jsonv::array();
        for (const auto & e : v) nombres.push_back({{"nombre", e.nombre}, {"tarea", cortar(e.tarea, 400)}});
        contar({{"tipo", "mini"}, {"lista", nombres}, {"juntos", juntos}});
        // Lo que hace cada uno se cuenta en una línea; sus permisos y preguntas llegan como los de siempre, con su nombre.
        struct Oye : EmisorSSE {
            EmisorSSE * padre = nullptr;
            int n = 0;
            std::string nombre, mal;
            bool vivo() override { return !padre || padre->vivo(); }
            void dato(const jsonv & d) override {
                if (!padre) return;
                const std::string t = d.value("tipo", std::string());
                if (t == "herramienta") {
                    std::string que;
                    if (d.contains("args") && d["args"].is_object())
                        for (const char * k : {"ruta", "consulta", "url", "texto", "orden", "codigo", "accion"})
                            if (que.empty() && d["args"].contains(k) && d["args"][k].is_string()) que = d["args"][k].get<std::string>();
                    padre->dato({{"tipo", "mini"}, {"n", n}, {"estado", "trabaja"}, {"herramienta", d.value("nombre", std::string())}, {"que", cortar(que.substr(0, que.find('\n')), 120)}});
                } else if (t == "hecho") padre->dato(d);
                else if (t == "permiso" || t == "pregunta") {
                    jsonv x = d;
                    x["ayudante"] = nombre;
                    padre->dato(x);
                } else if (t == "error") mal = d.value("texto", std::string());
            }
        };
        const std::string carpeta = ruta_txt(carpeta_espacio());
        std::atomic<size_t> siguiente{0};
        std::mutex mu;
        const auto trabajar = [&] {
            const EnCarpeta en_carpeta(carpeta);
            for (size_t i; (i = siguiente++) < v.size();) {
                if (padre && !padre->vivo()) return;
                Encargo & e = v[i];
                contar({{"tipo", "mini"}, {"n", i}, {"estado", "empieza"}});
                Oye s;
                s.padre = padre;
                s.n = (int) i;
                s.nombre = e.nombre;
                ConversacionAgente sub;
                sub.agente = conv.agente.empty() ? "estandar" : conv.agente;
                sub.profundidad = conv.profundidad + 1;
                sub.permisos = conv.permisos;
                sub.chat = conv.chat;
                sub.modelo = conv.modelo;
                sub.nivel = conv.nivel;
                sub.acceso = conv.acceso;
                sub.web = conv.web;
                sub.sin_manos = true;  // (un solo ratón y un solo navegador: los lleva quien reparte)
                sub.solo_local = conv.local;
                sub.sistema = "You are a helper: another AI is doing a bigger job and has given you one part of it. Do only that part, by yourself, without asking anything. The user doesn't read you: your last message goes "
                              "to the AI that asked you, so make it complete and brief (400 words at most), with the facts, paths and sources it needs, and say what you couldn't do." +
                              instrucciones_carpeta(nlohmann::ordered_json::array());
                std::vector<Mensaje> ms(1);
                ms[0].rol = "user";
                ms[0].texto = e.tarea;
                ms[0].hora = ahora();
                try {
                    correr_agente(sub, ms, s);
                } catch (const std::exception & x) { s.mal = x.what(); }
                std::string r;
                for (const auto & m : ms) {
                    std::string limpio;
                    if (m.rol == "assistant") { extraer_llamadas(m.texto, limpio, {}); if (!limpio.empty()) r = limpio; }
                }
                std::lock_guard<std::mutex> l(mu);
                e.trae = r.empty() ? "(it couldn't: " + (s.mal.empty() ? std::string("it didn't answer") : s.mal) + ")" : r;
                e.tokens = sub.tokens;
                contar({{"tipo", "mini"}, {"n", i}, {"estado", r.empty() ? "mal" : "hecho"}, {"que", cortar(e.trae, 600)}, {"tokens", sub.tokens}});
            }
        };
        std::vector<std::thread> hilos;
        for (size_t i = 1; i < std::min(juntos, v.size()); ++i) hilos.emplace_back(trabajar);
        trabajar();
        for (auto & h : hilos) h.join();
        const size_t cabe = std::clamp<size_t>((size_t) conv.contexto * 3 / 2 / v.size(), 1500, 12000);
        std::string r;
        for (const auto & e : v) {
            conv.tokens += e.tokens;
            r += (r.empty() ? "" : "\n\n") + ("[" + e.nombre + "]\n") + sin_centro(e.trae.empty() ? "(not done)" : e.trae, cabe);
        }
        return r;
    }

    // Herramientas de los agentes: las del programa (código, archivos, documentos, memoria, delegar) y los plugins.
    std::string herramientas_ejecutar(const std::string & nombre, const jsonv & args, ConversacionAgente & conv,
                                      const std::vector<std::string> & permitidas) {
        const bool es_plugin = empieza(nombre, "plugin_");
        if (!permitidas.empty() && std::find(permitidas.begin(), permitidas.end(), nombre) == permitidas.end() &&
            std::find(permitidas.begin(), permitidas.end(), "*") == permitidas.end() &&
            !(es_plugin && std::find(permitidas.begin(), permitidas.end(), "plugins") != permitidas.end()))
            return "ERROR: this agent can't use «" + nombre + "».";
        // 🔐 Ejecutar código, escribir archivos o usar un plugin: se pregunta en el panel (salvo «aprobar»: "auto").
        const InfoHerramienta * info = info_herramienta(nombre);
        if (conv.acceso == "leer" && (es_plugin || (info && info->permiso))) return "ERROR: this session can only look (read-only access): you can't use «" + nombre + "». Tell the user what you would do.";
        if (nombre == "tareas") {  // ✅ la lista, a la vista
            nlohmann::ordered_json l = nlohmann::ordered_json::array();
            if (args.contains("tareas") && args["tareas"].is_array())
                for (const auto & t : args["tareas"]) {
                    if (!t.is_object() || l.size() >= 60) continue;
                    const std::string e = t.contains("estado") && t["estado"].is_string() ? t["estado"].get<std::string>() : "pendiente";
                    const std::string x = t.contains("texto") && t["texto"].is_string() ? recortar(t["texto"].get<std::string>()) : "";
                    if (!x.empty()) l.push_back({{"texto", cortar(x, 300)}, {"estado", e == "hecha" || e == "en_curso" ? e : "pendiente"}});
                }
            if (conv.tareas) *conv.tareas = l;
            if (conv.emisor) conv.emisor->dato({{"tipo", "tareas"}, {"lista", l}});
            return "Noted.";
        }
        if ((es_plugin || (info && info->permiso)) && !conv.aprobar_auto && !pedir_permiso(nombre, args, conv))
            return "The user didn't allow running «" + nombre + "».";
        if (nombre == "buscar_documentos") return rag_.contexto(args.value("consulta", std::string()), args.value("cuantos", 5));
        if (nombre == "recordar") {
            const std::string dato = args.value("dato", std::string());
            if (es_secreto(dato)) return "ERROR: passwords, keys and card or document numbers aren't saved in the memory.";
            std::lock_guard<std::recursive_mutex> l(mu_memoria());
            auto mem = cargar_memoria();
            for (const auto & d : mem) if (misma_nota(d.texto, dato) && (d.nube || !g_para_nube)) return "It was already noted.";
            return memoria_anadir(mem, dato, g_para_nube, true) && guardar_memoria(mem) ? "Noted." : "Couldn't note it.";
        }
        if (nombre == "mini_agentes") return mini_agentes(args, conv);
        if (nombre == "delegar") {
            // 🤝 Multiagente: otro agente (con su modelo) hace una parte y devuelve el resultado.
            const std::string otro = args.value("agente", std::string()), tarea = args.value("tarea", std::string());
            if (!agentes_.buscar(otro)) return "ERROR: there's no agent «" + otro + "». There are: " + agentes_.nombres();
            if (conv.profundidad >= 2) return "ERROR: too many delegations in a row.";
            ConversacionAgente sub;
            sub.agente = otro;
            sub.profundidad = conv.profundidad + 1;
            sub.permisos = conv.permisos;
            sub.modelo = conv.modelo;
            sub.nivel = conv.nivel;
            sub.acceso = conv.acceso;
            sub.solo_local = conv.local;
            sub.sistema = "";
            std::vector<Mensaje> ms;
            Mensaje m;
            m.rol = "user";
            m.texto = tarea;
            ms.push_back(m);
            struct Silencio : EmisorSSE {
                EmisorSSE * padre = nullptr;
                std::string quien;
                void texto(const std::string & s) override { if (padre) padre->dato({{"tipo", "sub"}, {"agente", quien}, {"texto", s}}); }
                bool vivo() override { return !padre || padre->vivo(); }
            } s;
            s.padre = conv.emisor;
            s.quien = otro;
            s.sink = conv.emisor ? conv.emisor->sink : nullptr;
            const std::string mod = correr_agente(sub, ms, s);
            std::string r;
            for (const auto & x : ms) if (x.rol == "assistant") r = x.texto;
            return "[" + otro + " · " + mod + "]\n" + r;
        }
        if (empieza(nombre, "plugin_")) {
            if (empieza(nombre, "plugin_mcp_")) return ClienteMCP::uno().ejecutar(nombre.substr(7), nlohmann::json::parse(args.dump()));
            const auto plugins = cargar_plugins();
            LlamadaPlugin ll;
            ll.nombre = nombre.substr(7);
            ll.args = args;
            return plugins_ejecutar(plugins, ll);
        }
        return herramienta_local(nombre, args);
    }

    // ---------------------------------------------------------------- rutas
    void rutas() {
        srv_.set_pre_routing_handler([this](const httplib::Request & q, httplib::Response & r) {
            if (!host_valido(q)) { error_openai(r, 403, "Host not allowed"); return httplib::Server::HandlerResponse::Handled; }
            if (parando_) { r.set_header("Retry-After", "10"); error_openai(r, 503, "the server is stopping"); return httplib::Server::HandlerResponse::Handled; }
            const bool v1 = empieza(q.path, "/v1/") || q.path == "/v1";
            const bool api = empieza(q.path, "/api/");
            if (v1 && !clave_valida(q)) { error_openai(r, 401, "missing the API key (Authorization: Bearer …)", "authentication_error"); return httplib::Server::HandlerResponse::Handled; }
            if (api && !panel_valido(q)) { error_openai(r, 403, "only from the panel"); return httplib::Server::HandlerResponse::Handled; }
            if (empieza(q.path, "/movil/") && !(es_loopback(q.remote_addr) && contiene("; " + q.get_header_value("Cookie") + ";", "; cece_medios=" + token_medios_ + ";"))) {
                error_openai(r, 403, "only from the panel");
                return httplib::Server::HandlerResponse::Handled;
            }
            if (api && !veces_.nueva(q)) { error_openai(r, 409, "already received"); return httplib::Server::HandlerResponse::Handled; }
            // Un POST desde otra web con «text/plain» no necesita permiso del navegador: se exige JSON.
            const bool trozo = (q.path == "/api/adjuntos/subir" || q.path == "/api/voz/escuchar") && q.get_header_value("Content-Type") == "application/octet-stream";  // (tampoco lo manda otra web sin permiso)
            if ((v1 || api) && q.method == "POST" && !trozo && q.path != "/api/movil/biblioteca/subir" && !contiene(minus(q.get_header_value("Content-Type")), "json")) {
                error_openai(r, 415, "Content-Type has to be application/json");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        srv_.set_exception_handler([](const httplib::Request & q, httplib::Response & r, std::exception_ptr ep) {
            std::string m = "internal error";
            int codigo = 500;
            try { if (ep) std::rethrow_exception(ep); }
            catch (const nlohmann::json::exception & e) { m = std::string("a field has the wrong type: ") + e.what(); codigo = 400; }
            catch (const std::exception & e) { m = e.what(); } catch (...) {}
            std::printf("%s✗ %s %s: %s%s\n", ROJO, q.method.c_str(), q.path.c_str(), m.c_str(), RESET);
            error_openai(r, codigo, m, codigo == 400 ? "invalid_request_error" : "server_error");
        });
        srv_.set_logger([](const httplib::Request & q, const httplib::Response & r) {
            if (empieza(q.path, "/api/estado") || q.path == "/api/vivo" || empieza(q.path, "/api/descargas")) return;
            std::printf("%s%s %s %s → %d%s\n", TENUE, ahora("%H:%M:%S").c_str(), q.method.c_str(), q.path.c_str(), r.status, RESET);
            std::fflush(stdout);
        });

        // --- API OpenAI / Anthropic
        srv_.Get("/v1/models", [this](const httplib::Request &, httplib::Response & r) {
            responder_json(r, {{"object", "list"}, {"data", lista_modelos_v1()}, {"has_more", false}});
        });
        srv_.Post("/v1/chat/completions", [this](const httplib::Request & q, httplib::Response & r) { chat_completions(q, r); });
        srv_.Post("/chat/completions", [this](const httplib::Request & q, httplib::Response & r) { chat_completions(q, r); });
        srv_.Post("/v1/responses", [this](const httplib::Request & q, httplib::Response & r) { responses(q, r); });
        srv_.Post("/v1/messages", [this](const httplib::Request & q, httplib::Response & r) { messages(q, r); });
        srv_.Post("/v1/messages/count_tokens", [this](const httplib::Request & q, httplib::Response & r) { contar_tokens(q, r); });
        srv_.Get("/health", [this](const httplib::Request &, httplib::Response & r) {
            jsonv m = jsonv::array();
            int cola = 0;
            {
                std::lock_guard<std::mutex> l(mu_pool_);
                for (auto & [k, mc] : cargados_) {
                    m.push_back({{"id", k}, {"en_cola", mc->en_cola.load()}, {"tipo", mc->motor->tipo()}});
                    cola += mc->en_cola.load();
                }
            }
            responder_json(r, {{"status", parando_ ? "stopping" : "ok"}, {"version", kVersion}, {"vida", vida_}, {"modelos", m}, {"en_marcha", cola},
                               {"capacidad", o_.max_cola}, {"error_al_cargar", error_carga_}});
        });
        srv_.Get("/metrics", [this](const httplib::Request & q, httplib::Response & r) {
            if (!clave_valida(q)) return error_openai(r, 401, "missing the API key (Authorization: Bearer …)", "authentication_error");
            r.set_content(metricas_prometheus(), "text/plain; version=0.0.4; charset=utf-8");
        });

        // --- panel
        srv_.Get("/", [this](const httplib::Request & q, httplib::Response & r) {
            std::string h = panel_html();
            const size_t i = h.find("__CECE_TOKEN__");
            if (i != std::string::npos) h.replace(i, 14, es_loopback(q.remote_addr) ? token_panel_ : std::string());
            r.set_header("Cache-Control", "no-store");
            r.set_header("X-Frame-Options", "DENY");
            // (un <video> no puede mandar la llave del panel: para ver tus archivos, una galleta que solo vale para eso)
            if (es_loopback(q.remote_addr)) r.set_header("Set-Cookie", "cece_medios=" + token_medios_ + "; Path=/movil; HttpOnly; SameSite=Strict");
            r.set_content(h, "text/html; charset=utf-8");
        });
        medios_.biblioteca = ajustes().str("--biblioteca", "").empty() ? carpeta_usuario() / "biblioteca" : ruta(ajustes().str("--biblioteca"));
        medios_.usar = [] { optimizar::despierto(); };
        medios_.rutas(srv_);
        srv_.Get("/api/estado", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, estado_json()); });
        srv_.Get("/api/modelos", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, modelos_json()); });
        srv_.Get("/api/cuants", [this](const httplib::Request & q, httplib::Response & r) {
            std::string m, err;
            if (!modelo_pegado(q.get_param_value("modelo"), m, err)) return error_openai(r, 400, err);
            responder_json(r, cuants_json(m));
        });
        srv_.Post("/api/modelos/cargar", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::string err;
            const std::string id = resolver(j.value("id", ""), nullptr);
            auto mc = obtener(id, err);
            if (!mc) return error_openai(r, 500, err);
            responder_json(r, {{"ok", true}, {"id", id}, {"descripcion", mc->motor->descripcion()}});
        });
        srv_.Post("/api/modelos/soltar", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            responder_json(r, {{"ok", soltar(j.value("id", ""))}});
        });
        srv_.Post("/api/modelos/defecto", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            const std::string id = j.value("id", "");
            fs::path f;
            std::string x;
            bool en = false;
            Destino d;
            if (!destino_de_texto(id, d) && !resolver_modelo(id, f, x, en)) return error_openai(r, 404, "that model isn't installed");
            json c = cargar_config();
            c["modelo"] = destino_de_texto(id, d) ? d.id() : x;
            guardar_config(c);
            o_.modelo.clear();
            responder_json(r, {{"ok", true}, {"defecto", modelo_defecto()}});
        });
        srv_.Post("/api/modelos/desinstalar", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            const std::string id = j.value("id", "");
            if (!nombre_seguro(id)) return error_openai(r, 400, "invalid name");
            soltar(id);  // (en Windows no se borra un archivo abierto: primero, cerrarlo del todo)
            const int rc = ::cece::ejecutar({ruta_txt(ruta_del_programa()), "desinstalar", id, "--si", "--sin-color"});
            responder_json(r, {{"ok", rc == 0}});
        });
        srv_.Get("/api/descargas", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, descargas_json()); });
        srv_.Post("/api/descargas", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::string m, err;
            const std::string c = j.value("cuant", "");
            if (!modelo_pegado(j.value("modelo", ""), m, err)) return error_openai(r, 400, err);
            if (!c.empty() && !nombre_seguro(c, 120)) return error_openai(r, 400, "invalid name");
            jsonv x;
            descargar(m, c, x);
            responder_json(r, x);
        });
        // 🎮💽 Con qué gráficas y desde qué disco corre la IA.
        srv_.Get("/api/graficas", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, graficas_json()); });
        srv_.Post("/api/graficas", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            std::string err;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            if (!poner_ajuste("gpu", j.value("elegir", std::string()), err)) return error_openai(r, 400, err);
            responder_json(r, graficas_json());
        });
        srv_.Get("/api/discos", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, discos_json()); });
        srv_.Post("/api/discos", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            std::string err;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            if (!poner_ajuste("disco", j.value("elegir", std::string()), err)) return error_openai(r, 400, err);
            responder_json(r, discos_json());
        });
        srv_.Post("/api/modelos/mover", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j, x;
            std::string err;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            if (!mudar(j.value("id", std::string()), j.value("disco", std::string()), x, err)) return error_openai(r, 400, err);
            responder_json(r, x);
        });
        srv_.Post("/api/descargas/parar", [this](const httplib::Request & q, httplib::Response & r) {  // (solo las mudanzas)
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            const int id = j.value("id", 0);
            bool ok = false;
            std::lock_guard<std::mutex> l(mu_desc_);
            for (auto & d : descargas_) if (d->id == id && d->mudanza && d->estado == "en marcha") ok = d->parar = true;
            responder_json(r, {{"ok", ok}});
        });
        srv_.Get("/api/chats", [](const httplib::Request & q, httplib::Response & r) {
            jsonv a = jsonv::array();
            const auto uno = [&](const Chat & c, const std::string & trozo) {
                a.push_back({{"id", c.id}, {"titulo", c.titulo}, {"modelo", c.modelo}, {"actualizado", c.actualizado}, {"mensajes", c.mensajes.size()}, {"carpeta", c.carpeta}, {"modo", c.modo}});
                if (!trozo.empty()) a.back()["trozo"] = trozo;
            };
            if (const std::string t = recortar(q.get_param_value("q")); !t.empty()) for (const auto & h : buscar_en_chats(t)) uno(h.chat, h.trozo);
            else for (const auto & c : listar_chats()) uno(c, "");
            responder_json(r, a);
        });
        srv_.Get(R"(/api/chats/([A-Za-z0-9._-]{1,120}))", [](const httplib::Request & q, httplib::Response & r) {
            Chat c;
            if (!cargar_chat(q.matches[1], c)) return error_openai(r, 404, "not found");
            jsonv j = jsonv::parse(chat_a_json(c).dump());
            j["hechos"] = jsonv::array();
            for (const auto & h : hechos::de_chat(q.matches[1])) {
                jsonv x = jsonv::parse(h.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
                x["clase"] = movil::tipo_de(ruta(h.value("ruta", "")));
                j["hechos"].push_back(x);
            }
            responder_json(r, j);
        });
        srv_.Delete(R"(/api/chats/([A-Za-z0-9._-]{1,120}))", [this](const httplib::Request & q, httplib::Response & r) {
            const std::string id = q.matches[1];
            olvidar_leido_todos(id);
            responder_json(r, {{"ok", borrar_chat(id)}});
        });
        srv_.Post("/api/chat", [this](const httplib::Request & q, httplib::Response & r) { chat_panel(q, r); });
        srv_.Post("/api/adelantar", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "the body isn't JSON");
            adelantar(j.value("modelo", ""), j.value("modo", ""));
            responder_json(r, {{"ok", true}});
        });
        // 🎥 La pantalla en directo para el panel: el siguiente fotograma distinto de `tras` (espera a que lo haya).
        srv_.Get("/api/vivo", [](const httplib::Request & q, httplib::Response & r) {
            std::string pq;
            if (!equipo::disponible(pq)) return error_openai(r, 503, pq.empty() ? "I can't see the screen on this computer" : pq);
            Ojo::Fotograma f;
            const uint64_t tras = std::strtoull(q.has_param("tras") ? q.get_param_value("tras").c_str() : "0", nullptr, 10);
            if (!Ojo::uno().siguiente(tras, 5000, f)) { r.status = 204; return; }
            const auto p = equipo::png(equipo::reducir(f.im, 900));
            r.set_header("X-Numero", std::to_string(f.numero));
            r.set_header("Cache-Control", "no-store");
            r.set_content(std::string(p.begin(), p.end()), "image/png");
        });
        // 🗣 Decirle algo mientras responde o trabaja.
        srv_.Post(R"(/api/chats/([A-Za-z0-9._-]{1,120})/decir)", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j) || recortar(j.value("texto", std::string())).empty()) return error_openai(r, 400, "the text is missing");
            std::lock_guard<std::mutex> l(mu_corridas_);
            const auto it = corridas_.find(q.matches[1]);
            if (it != corridas_.end()) it->second->decir(j.value("texto", std::string()));
            responder_json(r, {{"ok", it != corridas_.end()}});
        });
        // 📡 ¿Sigue escribiendo ese chat?  (tras un corte de la conexión)  ⏹ Y pararlo de verdad.
        srv_.Get(R"(/api/chats/([A-Za-z0-9._-]{1,120})/marcha)", [this](const httplib::Request & q, httplib::Response & r) {
            std::lock_guard<std::mutex> l(mu_corridas_);
            responder_json(r, {{"en_marcha", corridas_.count(q.matches[1]) > 0}});
        });
        srv_.Post(R"(/api/chats/([A-Za-z0-9._-]{1,120})/parar)", [this](const httplib::Request & q, httplib::Response & r) {
            std::lock_guard<std::mutex> l(mu_corridas_);
            const auto it = corridas_.find(q.matches[1]);
            if (it != corridas_.end()) it->second->parar = true;
            responder_json(r, {{"ok", it != corridas_.end()}});
        });
        // 🎯 Para qué usas Cece: el test de la primera vez (tres cosas como mucho).
        srv_.Get("/api/uso", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, usos_json(equipo_de_ahora())); });
        srv_.Post("/api/uso", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::vector<std::string> v;
            if (!j.value("saltar", false)) {
                if (!j.contains("elegidas") || !j["elegidas"].is_array() || j["elegidas"].empty()) return error_openai(r, 400, "choose at least one");
                for (const auto & x : j["elegidas"]) v.push_back(x.is_string() ? x.get<std::string>() : std::string());
            } else v = usos_guardados();  // (saltarlo no borra lo que ya hubiera)
            std::string err;
            if (!guardar_usos(v, err)) return error_openai(r, 400, err);
            responder_json(r, usos_json(equipo_de_ahora()));
        });
        srv_.Get("/api/config", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, config_json()); });
        srv_.Post("/api/config", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::string err;
            if (!poner_ajuste(j.value("clave", ""), j.value("valor", ""), err)) return error_openai(r, 400, err);
            responder_json(r, {{"ok", true}, {"nota", "applies from the next message"}});
        });
        srv_.Get("/api/memoria", [](const httplib::Request &, httplib::Response & r) {
            jsonv a = jsonv::array();
            for (const auto & d : cargar_memoria()) a.push_back({{"texto", d.texto}, {"fecha", d.fecha}, {"nube", d.nube}, {"sola", d.sola}});
            responder_json(r, a);
        });
        srv_.Post("/api/memoria", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::lock_guard<std::recursive_mutex> l(mu_memoria());
            auto mem = cargar_memoria();
            bool ok = false;
            const auto el_de = [&](const std::string & t) { return std::find_if(mem.begin(), mem.end(), [&](const DatoMemoria & d) { return d.texto == t; }); };
            if (j.contains("borrar") && j["borrar"].is_number_integer()) {
                const int i = j["borrar"];
                if (i >= 0 && i < (int) mem.size()) { mem.erase(mem.begin() + i); ok = true; }
            } else if (j.contains("olvidar")) {  // (por lo que dice: mientras miras la lista se puede haber anotado algo)
                if (j["olvidar"] == true) { ok = !mem.empty(); mem.clear(); }
                else if (const auto it = el_de(j.value("olvidar", std::string())); it != mem.end()) { mem.erase(it); ok = true; }
            } else if (j.contains("de") && j["de"].is_string()) {  // quién lo puede ver
                if (const auto it = el_de(j["de"].get<std::string>()); it != mem.end()) { it->nube = j.value("nube", false); ok = true; }
            } else ok = memoria_anadir(mem, j.value("texto", ""), j.value("nube", true));
            if (ok) ok = guardar_memoria(mem);
            olvidar_bloques();
            responder_json(r, {{"ok", ok}});
        });
        srv_.Get("/api/agentes", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, agentes_.json_todo()); });
        srv_.Post("/api/agentes", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::string err;
            if (!agentes_.guardar_json(j, err)) return error_openai(r, 400, err);
            responder_json(r, {{"ok", true}});
        });
        srv_.Get("/api/documentos", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, rag_.json_estado()); });
        srv_.Post("/api/documentos", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::string err;
            jsonv x;
            if (j.contains("carpeta")) x = rag_.indexar_carpeta(j.value("carpeta", ""), err);
            else if (j.contains("quitar")) x = rag_.quitar(j.value("quitar", ""));
            else if (j.contains("nombre")) x = rag_.anadir_texto(j.value("nombre", ""), j.value("texto", ""), err);
            if (!err.empty()) return error_openai(r, 400, err);
            responder_json(r, x);
        });
        srv_.Get("/api/documentos/buscar", [this](const httplib::Request & q, httplib::Response & r) {
            responder_json(r, rag_.buscar_json(q.get_param_value("q"), 8));
        });
        srv_.Get("/api/integraciones", [this](const httplib::Request &, httplib::Response & r) {
            responder_json(r, integraciones_json(base_url(), o_.clave, modelo_defecto(), carpeta_del_programa()));
        });
        // 🔌 Connect a tool installed here (as an extra option: its default doesn't change).
        srv_.Post("/api/integraciones/conectar", [this](const httplib::Request & q, httplib::Response & r) {
            const jsonv j = jsonv::parse(q.body, nullptr, false);
            const std::string id = j.is_object() ? j.value("id", "") : "";
            for (const auto & x : integraciones(base_url(), o_.clave, modelo_defecto(), carpeta_del_programa())) {
                if (x.id != id) continue;
                std::string msg;
                const bool ok = escribir_integracion(x, msg);
                if (ok && x.id == "codex") lanzador_codex(carpeta_del_programa(), o_.clave);
                if (!ok) { error_openai(r, 400, msg); return; }
                responder_json(r, {{"ok", true}, {"mensaje", x.nombre + ": " + msg}});
                return;
            }
            error_openai(r, 404, "unknown integration «" + id + "»");
        });
        // 📁 Elegir la carpeta de trabajo, y sus archivos (para «@»).
        srv_.Get("/api/carpetas", [](const httplib::Request & q, httplib::Response & r) {
            std::error_code ec;
            std::string t = q.get_param_value("ruta");
            const fs::path p = t.empty() ? carpeta_casa() : fs::weakly_canonical(ruta(t), ec);
            if (!p.is_absolute() || !fs::is_directory(p, ec)) return error_openai(r, 404, "that folder doesn't exist");
            std::vector<std::string> v;
            for (fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), fin; !ec && it != fin && v.size() < 2000; it.increment(ec)) {
                std::error_code e2;
                const std::string n = ruta_txt(it->path().filename());
                if (!n.empty() && n[0] != '.' && n[0] != '$' && it->is_directory(e2)) v.push_back(n);
            }
            std::sort(v.begin(), v.end(), [](const auto & a, const auto & b) { return minus(a) < minus(b); });
            jsonv j = {{"ruta", ruta_txt(p)}, {"padre", p.has_parent_path() && p.parent_path() != p ? ruta_txt(p.parent_path()) : ""}, {"carpetas", v}, {"de_serie", ruta_txt(carpeta_espacio())}, {"unidades", jsonv::array()}};
#if defined(_WIN32)
            const DWORD u = GetLogicalDrives();
            for (int i = 0; i < 26; ++i) if (u & (1u << i)) j["unidades"].push_back(std::string(1, (char) ('A' + i)) + ":\\");
#endif
            responder_json(r, j);
        });
        srv_.Get("/api/espacio", [](const httplib::Request & q, httplib::Response & r) {
            const EnCarpeta en(q.get_param_value("carpeta"));
            const fs::path base = carpeta_espacio();
            const std::string busca = minus(q.get_param_value("q"));
            jsonv a = jsonv::array();
            std::error_code ec;
            int vistos = 0;
            for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), fin; !ec && it != fin && vistos < 20000 && a.size() < 30; it.increment(ec), ++vistos) {
                std::error_code e2;
                const std::string n = ruta_txt(it->path().filename());
                const bool dir = it->is_directory(e2);
                if (dir && ((!n.empty() && n[0] == '.') || n == "node_modules" || n == "__pycache__" || n == "target" || it.depth() > 8)) { it.disable_recursion_pending(); continue; }
                if (dir) continue;
                std::string rel = ruta_txt(it->path().lexically_relative(base));
                std::replace(rel.begin(), rel.end(), '\\', '/');
                if (busca.empty() || contiene(minus(rel), busca)) a.push_back(rel);
            }
            responder_json(r, a);
        });
        // 🔌 Los plugins: los de Cece y los de otros (MCP).
        srv_.Get("/api/plugins", [this](const httplib::Request & q, httplib::Response & r) { responder_json(r, plugins_json(q.get_param_value("probar") == "1")); });
        srv_.Get("/api/plugins/avance", [](const httplib::Request &, httplib::Response & r) { responder_json(r, {{"bytes", repos::g_bajado.load()}}); });
        srv_.Post("/api/plugins", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            const std::string que = j.value("accion", ""), n = j.value("nombre", "");
            const bool mcp = j.value("mcp", false);
            std::string err;
            bool ok = false;
            auto & c = ClienteMCP::uno();
            if (que == "encender" || que == "apagar") ok = mcp ? c.cambiar(n, que == "encender") : plugin_encender(n, que == "encender");
            else if (que == "quitar" && mcp) ok = c.quitar(n);
            else if (que == "github") {  // 🐙 con la URL basta (sin ella, los pone todos al día)
                nlohmann::json f;
                const auto sigue = [this](uint64_t) { return !parando_.load(); };
                if (!n.empty()) ok = repos::poner(n, f, err, sigue) != repos::Resultado::Mal;
                else {
                    ok = true;
                    for (const auto & p : repos::instalados()) ok = repos::poner(repos::su_url(p), f, err, sigue) != repos::Resultado::Mal && ok;
                }
                if (ok) { jsonv s = plugins_json(false); s["puesto"] = f.value("nombre", ""); return responder_json(r, s); }
            } else if (que == "permitir" || que == "quitar" || que == "mcp") {
                const auto v = repos::instalados();
                const auto * p = repos::buscar(v, n);
                const std::string cual = j.value("cual", "");
                if (!p) err = "there's no GitHub plugin «" + n + "»";
                else if (que == "permitir") ok = repos::permitir(*p, j.value("si", false));
                else if (que == "quitar") ok = repos::quitar(*p);
                else if (p->ficha.contains("mcp") && p->ficha["mcp"].contains(cual)) {  // (solo los que trae ese plugin)
                    std::vector<std::string> puestos;
                    ok = c.anadir(nlohmann::json({{cual, p->ficha["mcp"][cual]}}), cual, puestos, err);
                } else err = "that plugin doesn't bring «" + cual + "»";
            }
            else if (que == "conocido") ok = c.anadir_conocido(n, j.value("secreto", ""), err);
            else if (que == "anadir") {
                std::vector<std::string> puestos;
                ok = c.anadir(nlohmann::json::parse(j.value("json", ""), nullptr, false), n, puestos, err);
            } else err = "unknown action";
            if (!ok) return error_openai(r, 400, err.empty() ? "couldn't change it" : err);
            responder_json(r, plugins_json(false));
        });
        // 📚 Las skills, para «/» en el chat.
        srv_.Get("/api/skills", [](const httplib::Request & q, httplib::Response & r) {
            std::string err;
            const std::string e = q.get_param_value("empieza"), b = q.get_param_value("busca");
            const auto x = b.empty() ? repos::recetas("recetas.lista", {{"empieza", e}, {"max", 12}}, err) : repos::recetas("recetas.buscar", {{"texto", b}, {"max", 12}}, err);
            responder_json(r, x.is_object() ? jsonv::parse(x.dump()) : jsonv({{"total", 0}, {"recetas", jsonv::array()}}));
        });
        // 🌍 Los túneles.
        srv_.Get("/api/tuneles", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, tuneles_json()); });
        srv_.Get("/api/tuneles/vista", [this](const httplib::Request & q, httplib::Response & r) { responder_json(r, tuneles_[q.get_param_value("cual") == "internet" ? 1 : 0].mirar()); });
        srv_.Post("/api/tuneles", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            tunel::Pedido p;
            p.internet = j.value("cual", "") == "internet";
            auto & t = tuneles_[p.internet ? 1 : 0];
            if (!j.value("abrir", false)) {
                t.cerrar();
                return responder_json(r, tuneles_json());
            }
            p.servicio = j.value("servicio", p.servicio);
            p.destino = recortar(j.value("destino", ""));
            p.puerto = j.value("puerto", p.puerto);
            p.minutos = std::clamp(j.value("minutos", p.minutos), 0, 100000);
            p.control = j.value("control", false);
            p.puerto_panel = o_.puerto;
            p.puerto_movil = movil_ ? movil_->puerto() : 0;
            p.clave_api = o_.clave;
            if (p.puerto < 1 || p.puerto > 65535) return error_openai(r, 400, "that port isn't valid");
            std::string err;
            if (!t.abrir(p, err)) return error_openai(r, 400, err);
            responder_json(r, tuneles_json());
        });
        // 🎬 Un vídeo (o un archivo grande) llega en trozos, directo al disco: sin límite de memoria.  Con el último se saca lo que ve
        // el modelo y se borra.  El mensaje luego solo dice su número («subidos»).
        srv_.Post("/api/adjuntos/subir", [](const httplib::Request & q, httplib::Response & r) {
            const std::string nombre = cortar(ruta_txt(ruta(q.get_param_value("nombre")).filename()), 200);
            std::string id = q.get_param_value("id");
            const uint64_t desde = std::strtoull(q.get_param_value("desde").c_str(), nullptr, 10), total = std::strtoull(q.get_param_value("total").c_str(), nullptr, 10);
            std::error_code ec;
            const fs::path dir = adjuntos::carpeta();
            fs::create_directories(dir, ec);
            if (id.empty() && desde == 0) {
                for (const auto & e : fs::directory_iterator(dir, ec)) {  // (los que se quedaron a medias)
                    const std::string n = ruta_txt(e.path().filename());
                    if ((empieza(n, "subiendo-") || empieza(n, "tmp-")) && fs::file_time_type::clock::now() - fs::last_write_time(e.path(), ec) > std::chrono::hours(12)) fs::remove_all(e.path(), ec);
                }
                const auto sitio = fs::space(dir, ec);
                if (total == 0 || total > (8ull << 30)) return error_openai(r, 413, "too big: up to 8 GB");
                if (!ec && sitio.available < total + (500ull << 20)) return error_openai(r, 507, "there's no room on the disk for it");
                id = id_aleatorio("", 20);
            } else if (!std::regex_match(id, std::regex("[A-Za-z0-9]{20}"))) return error_openai(r, 400, "unknown upload");
            const fs::path f = dir / ("subiendo-" + id);
            if (desde > 0 && (!fs::exists(f, ec) || fs::file_size(f, ec) != desde)) { fs::remove(f, ec); return error_openai(r, 409, "a piece is missing: start again"); }
            if (desde + q.body.size() > total) return error_openai(r, 400, "more than it said");
            {
                std::ofstream s(f, std::ios::binary | (desde > 0 ? std::ios::app : std::ios::trunc));
                s.write(q.body.data(), (std::streamsize) q.body.size());
                if (!s) { s.close(); fs::remove(f, ec); return error_openai(r, 507, "couldn't write it to the disk"); }
            }
            if (desde + q.body.size() < total) return responder_json(r, {{"id", id}, {"listo", false}});
            const adjuntos::Adjunto a = adjuntos::leer(f, 60000, nombre.empty() ? "file" : nombre);
            fs::remove(f, ec);
            if (!a.ok) return error_openai(r, 422, a.error);
            escribir_archivo(dir / ("subido-" + id + ".json"), jsonv{{"texto", a.texto}, {"imagenes", a.imagenes}}.dump(-1, ' ', false, jsonv::error_handler_t::replace));
            jsonv fotos = jsonv::array();
            for (const auto & x : a.imagenes) fotos.push_back(ruta_txt(ruta(x).filename()));
            responder_json(r, {{"id", id}, {"listo", true}, {"resumen", a.resumen}, {"imagenes", fotos}});
        });
        rutas_voz();
        // ☁️ Las claves de otras IA (OpenAI, Anthropic, Google, Kimi, DeepSeek): se ponen, se prueban y se quitan.  La clave no
        // vuelve nunca al panel: solo sus primeras y últimas letras.
        srv_.Get("/api/claves", [this](const httplib::Request &, httplib::Response & r) { responder_json(r, claves_ia_json()); });
        srv_.Post("/api/claves", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            const Proveedor * p = proveedor_buscar(j.value("proveedor", ""));
            const std::string que = j.value("accion", "");
            if (que == "nueva") return anadir_ia(j, r);
            if (!p || es_nube_auto(p)) return error_openai(r, 400, "unknown provider");
            static std::mutex mu;  // (el archivo, de uno en uno)
            if (que == "poner" || que == "quitar") {
                const std::string k = recortar(j.value("clave", ""));
                if (que == "poner") {
                    bool vale = k.size() >= 8 && k.size() <= 500;
                    for (unsigned char c : k) vale = vale && c > ' ' && c < 127 && c != '"' && c != '\\';
                    if (!vale) return error_openai(r, 400, "that key isn't valid: copy it whole, without spaces");
                }
                {
                    std::lock_guard<std::mutex> l(mu);
                    auto c = leer_claves();
                    if (que == "poner") c[p->id] = k;
                    else c.erase(p->id);
                    if (!escribir_claves(c)) return error_openai(r, 500, "couldn't save it");
                }
                UsoIA::una().olvidar(p->id);
                cambiar_modelos_ia(*p, [&](nlohmann::ordered_json & x) { x.erase("lista"); x.erase("cuando"); });  // (otra clave puede ver otros)
                if (que == "quitar") olvidar_empresa(*p);
                // (lo que estuviera abierto de ese proveedor seguiría con la clave de antes)
                std::vector<std::string> abiertos;
                {
                    std::lock_guard<std::mutex> l(mu_pool_);
                    for (const auto & [n, mc] : cargados_)
                        if (Destino d; destino_de_texto(n, d) && d.prov == p) abiertos.push_back(n);
                }
                for (const auto & n : abiertos) soltar(n);
                if (que == "quitar" && p->propio && !quitar_propio(*p)) return error_openai(r, 500, "couldn't save it");
                return responder_json(r, claves_ia_json());
            }
            if (que == "modelo") {  // el que se usa de esa empresa si no se dice cuál
                std::string m = recortar(j.value("modelo", ""));
                if (empieza(m, std::string(p->id) + ":")) m = m.substr(std::strlen(p->id) + 1);
                if (!m.empty() && !nombre_de_modelo_vale(m)) return error_openai(r, 400, "that isn't the name of a model");
                if (!elegir_modelo(*p, m)) return error_openai(r, 500, "couldn't save it");
                return responder_json(r, claves_ia_json());
            }
            if (que == "probar") {
                if (!empresa_lista(*p)) return error_openai(r, 400, "there's no key to test");
                size_t n = 0;
                if (const std::string err = mirar_modelos(*p, n); !err.empty()) return error_openai(r, 400, err);
                UsoIA::una().olvidar(p->id);
                return responder_json(r, {{"ok", true}, {"modelos", n}});
            }
            error_openai(r, 400, "unknown action");
        });
        // ☁️ Cloud Auto: varias IA como si fueran una (uso_ia.hpp).
        srv_.Get("/api/nube", [](const httplib::Request &, httplib::Response & r) { responder_json(r, nube_json()); });
        srv_.Post("/api/nube", [](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            static std::mutex mu;
            std::lock_guard<std::mutex> l(mu);
            AjustesNube a = ajustes_nube();
            if (j.contains("relevo") && j["relevo"].is_boolean()) a.relevo = j["relevo"].get<bool>();
            if (const std::string o = j.value("orden", ""); o == "smart" || o == "fast" || o == "balanced") a.orden = o;
            if (j.contains("usar") && j["usar"].is_object())
                for (const auto & [k, v] : j["usar"].items())
                    if (const Proveedor * p = proveedor_buscar(k); p && !es_nube_auto(p) && v.is_boolean()) a.usar[p->id] = v.get<bool>();
            if (!guardar_nube(a)) return error_openai(r, 500, "couldn't save it");
            responder_json(r, nube_json());
        });
        // 🔑 API keys for cece's API (the key itself only comes back once, when it is created).
        srv_.Get("/api/claves-api", [](const httplib::Request &, httplib::Response & r) { responder_json(r, ClavesApi::una().listar()); });
        srv_.Post("/api/claves-api", [](const httplib::Request & q, httplib::Response & r) {
            const jsonv j = jsonv::parse(q.body, nullptr, false);
            const auto n = ClavesApi::una().crear(j.is_object() ? j.value("nombre", "") : "");
            responder_json(r, {{"id", n.id}, {"nombre", n.nombre}, {"clave", n.clave}});
        });
        srv_.Post("/api/claves-api/borrar", [](const httplib::Request & q, httplib::Response & r) {
            const jsonv j = jsonv::parse(q.body, nullptr, false);
            if (!ClavesApi::una().borrar(j.is_object() ? j.value("id", "") : "")) { error_openai(r, 404, "no such key"); return; }
            responder_json(r, {{"ok", true}});
        });
        srv_.Get("/api/herramientas", [](const httplib::Request &, httplib::Response & r) { responder_json(r, herramientas_json()); });
        srv_.Post("/api/respuesta", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::lock_guard<std::mutex> l(mu_perm_);
            auto it = preguntas_.find(j.value("id", ""));
            if (it == preguntas_.end()) return error_openai(r, 404, "that question isn't pending any more");
            it->second = {true, j.value("texto", std::string())};
            cv_perm_.notify_all();
            responder_json(r, {{"ok", true}});
        });
        // 🖼 Las capturas del agente (solo por su nombre, dentro de su carpeta).
        srv_.Get(R"(/api/captura/([A-Za-z0-9_\-]+\.(png|jpg|gif|bmp|webp)))", [](const httplib::Request & q, httplib::Response & r) {
            // Capturas del agente y lo adjuntado (imágenes y capturas del panel y del chat).
            std::string datos;
            if (!leer_archivo(carpeta_usuario() / "agente" / "capturas" / q.matches[1].str(), datos) &&
                !leer_archivo(adjuntos::carpeta() / q.matches[1].str(), datos)) { r.status = 404; return; }
            const std::string tipo = adjuntos::mime(datos);
            r.set_content(datos, tipo.empty() ? "application/octet-stream" : tipo.c_str());
        });
        // ⏹ Parar de forma ordenada (como Ctrl+C: guarda el contexto en el disco).  Solo desde el panel (con su token).
        // 📱 El móvil: la dirección, el código y su QR, los móviles vinculados.
        srv_.Get("/api/movil", [this](const httplib::Request &, httplib::Response & r) {
            if (!movil_) return responder_json(r, {{"activo", false}, {"motivo", ajustes().tiene("--sin-movil") ? "off (cece settings movil si)" : "couldn't start (port in use?)"}});
            responder_json(r, movil_->estado());
        });
        srv_.Post("/api/movil/codigo", [this](const httplib::Request &, httplib::Response & r) {
            if (!movil_) return error_openai(r, 409, "the phone server is off");
            movil_->vinculos().renovar();
            responder_json(r, movil_->estado());
        });
        // (Windows: deja pasar al móvil por el firewall; pide permiso de administrador en el PC)
        srv_.Post("/api/movil/firewall", [this](const httplib::Request &, httplib::Response & r) {
            if (!movil_) return error_openai(r, 409, "the phone server is off");
            const std::string err = movil::permitir_en_firewall(movil_->puerto());
            movil_->revisar_red();
            if (!err.empty()) return error_openai(r, 400, err);
            responder_json(r, movil_->estado());
        });
        srv_.Post("/api/movil/quitar", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            if (!movil_) return error_openai(r, 409, "the phone server is off");
            responder_json(r, {{"ok", movil_->vinculos().quitar(j.value("id", ""))}});
        });
        srv_.Post("/api/apagar", [](const httplib::Request &, httplib::Response & r) {
            responder_json(r, {{"ok", true}});
            g_salir_servidor = true;
        });
        // 🔄 Update everything (engine, app, panel): see lanzar_actualizacion.
        srv_.Post("/api/actualizar", [](const httplib::Request &, httplib::Response & r) {
            std::string err;
            if (!lanzar_actualizacion(err)) return error_openai(r, 500, err);
#if defined(_WIN32)
            responder_json(r, {{"ok", true}, {"mensaje", "Updating in a new window: cece closes now and opens again when it's done."}});
            std::thread([] { std::this_thread::sleep_for(std::chrono::milliseconds(800)); g_salir_servidor = true; }).detach();
#else
            responder_json(r, {{"ok", true}, {"mensaje", "Updating in the background (log: registros/actualizar.log); the app restarts when it's done."}});
#endif
        });
        // 🔄 La versión nueva ya está puesta (al_dia.hpp): se cierra la app y se vuelve a abrir con ella.
        srv_.Post("/api/reabrir", [](const httplib::Request &, httplib::Response & r) {
#if defined(_WIN32)
            const fs::path app = carpeta_del_programa() / "cece-app.exe";
            std::string donde = ruta_txt(app);
            for (size_t p = 0; (p = donde.find('\'', p)) != std::string::npos; p += 2) donde.insert(p, 1, '\'');
            if (al_dia::lanzar_suelto({"powershell", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command",
                                       "Get-Process cece-app -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq '" + donde + "' } | ForEach-Object { [void]$_.CloseMainWindow() }; "
                                       "Wait-Process -Id " + std::to_string((unsigned long) GetCurrentProcessId()) + " -Timeout 40 -ErrorAction SilentlyContinue; Start-Process '" + donde + "'"})) {
                responder_json(r, {{"ok", true}, {"mensaje", "Closing: it opens again with the new version."}});
                std::thread([] { std::this_thread::sleep_for(std::chrono::milliseconds(1500)); g_salir_servidor = true; }).detach();
                return;
            }
#endif
            error_openai(r, 409, "Close Cece and open it again to use the new version.");
        });
        srv_.Post("/api/permiso", [this](const httplib::Request & q, httplib::Response & r) {
            jsonv j;
            if (!leer_cuerpo(q, j)) return error_openai(r, 400, "JSON");
            std::lock_guard<std::mutex> l(mu_perm_);
            auto it = permisos_.find(j.value("id", ""));
            if (it == permisos_.end()) return error_openai(r, 404, "that permission isn't pending any more");
            it->second.estado = j.value("si", false) ? 1 : 2;
            it->second.siempre = j.value("siempre", false);
            cv_perm_.notify_all();
            responder_json(r, {{"ok", true}});
        });
    }

    // 📈 Métricas en el formato de Prometheus (para Grafana y compañía).
    std::string metricas_prometheus() {
        std::string t;
        auto linea = [&](const std::string & n, const std::string & etiquetas, double v) {
            t += n + (etiquetas.empty() ? "" : "{" + etiquetas + "}") + " " + fmt("%.6g", v) + "\n";
        };
        auto tipo = [&](const char * n, const char * que, const char * clase) { t += std::string("# HELP ") + n + " " + que + "\n# TYPE " + n + " " + clase + "\n"; };
        tipo("cece_peticiones_total", "API requests", "counter");
        linea("cece_peticiones_total", "", (double) peticiones_.load());
        tipo("cece_rechazadas_total", "requests refused for overload (503)", "counter");
        linea("cece_rechazadas_total", "", (double) rechazadas_.load());
        tipo("cece_errores_total", "requests that couldn't load the model", "counter");
        linea("cece_errores_total", "", (double) errores_.load());
        const jsonv mon = monitor_.json(1).value("ahora", jsonv::object());
        tipo("cece_cpu_porcentaje", "CPU use of the computer", "gauge");
        linea("cece_cpu_porcentaje", "", mon.value("cpu", 0.0));
        tipo("cece_ram_libre_bytes", "free RAM", "gauge");
        linea("cece_ram_libre_bytes", "", (double) mon.value("ram_libre", 0ULL));
        tipo("cece_vram_libre_bytes", "free VRAM per graphics card", "gauge");
        int g = 0;
        for (const auto & x : mon.value("gpus", jsonv::array())) linea("cece_vram_libre_bytes", "gpu=\"" + std::to_string(g++) + "\"", (double) x.value("libre", 0ULL));
        std::lock_guard<std::mutex> l(mu_pool_);
        const char * ms[] = {"cece_modelo_peticiones_total", "cece_modelo_tokens_escritos_total", "cece_modelo_tokens_leidos_total",
                             "cece_modelo_tokens_reutilizados_total", "cece_modelo_en_marcha", "cece_modelo_escribe_tok_s", "cece_modelo_lee_tok_s",
                             "cece_modelo_contextos_en_ram", "cece_modelo_contextos_bytes"};
        for (const char * n : ms) tipo(n, "per model", contiene(n, "_total") ? "counter" : "gauge");
        for (auto & [k, mc] : cargados_) {
            std::string e = "modelo=\"";
            for (char c : k) e += (c == '"' || c == '\\') ? '_' : c;
            e += "\"";
            std::lock_guard<std::mutex> lm(mc->mu_met);
            linea(ms[0], e, (double) mc->peticiones);
            linea(ms[1], e, (double) mc->tok_salida);
            linea(ms[2], e, (double) mc->tok_entrada);
            linea(ms[3], e, (double) mc->tok_reutilizados);
            linea(ms[4], e, (double) mc->en_cola.load());
            linea(ms[5], e, mc->ultimo_tok_s);
            linea(ms[6], e, mc->ultima_lectura);
            linea(ms[7], e, (double) mc->ranuras.size());
            linea(ms[8], e, (double) mc->bytes_ranuras());
            const jsonv lo = mc->motor->lote();
            if (lo.is_object()) {
                linea("cece_lote_huecos", e, lo.value("huecos", 0));
                linea("cece_lote_activos", e, lo.value("activos", 0));
                linea("cece_lote_esperando", e, lo.value("esperando", 0));
                linea("cece_lote_juntos_medio", e, lo.value("juntos_medio", 0.0));
                linea("cece_lote_tokens_compartidos_total", e, lo.value("compartidos", 0ULL));
            }
            const jsonv me = mc->motor->metricas();
            if (me.contains("cocina")) {
                const jsonv & c = me["cocina"];
                linea("cece_expertos_en_ram_porcentaje", e, c.value("en_ram_pct", 0.0));
                linea("cece_adivino_acierta_porcentaje", e, c.value("adivino_acierta_pct", 0.0));
                linea("cece_adivino_cubre_porcentaje", e, c.value("adivino_cubre_pct", 0.0));
                linea("cece_expertos_ssd_mb_total", e, c.value("mb_traidos", 0.0));
            }
        }
        return t;
    }

    std::string base_url() const {
        return "http://" + (o_.host == "0.0.0.0" ? std::string("127.0.0.1") : o_.host) + ":" + std::to_string(o_.puerto);
    }
};

}  // namespace cece
