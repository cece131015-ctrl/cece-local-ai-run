// nucleo/src/charla/charla.hpp - conversación con el motor propio: plantilla del modelo (Jinja, copiado de
// llama.cpp), tokenizador propio, memoria reutilizada entre turnos, muestreo y razonamiento (<think>).
#pragma once

#include "../cocina/cocina.hpp"
#include "../kernels/vulkan/cocinero.hpp"
#include "../modelos/modelo.hpp"
#include "../tokenizador/tokenizador.hpp"

#include <functional>
#include <memory>
#include <random>
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cece::nucleo {

struct MensajeCharla {
    std::string rol, texto, razonamiento;
};

struct OpcionesCharla {
    int contexto = 8192;
    int hilos = 0;
    // Cocina de expertos (solo modelos MoE): -1 = automático (se usa si el modelo tiene expertos).
    int cocina = -1;
    double ram_expertos_gb = 0;  // 0 = la mitad de la RAM libre
    bool adivino = true;
    int adivino_extra = 4;       // expertos de más que adivina por token
    // Gráficas (Vulkan): -1 = automático (todas las dedicadas; si no hay, la integrada), -2 = ninguna,
    // -3 = todas (también las integradas), n = solo la número n.  `gpus`: una lista concreta (tiene prioridad).
    int gpu = -1;
    std::vector<int> gpus;
    fs::path perfil;             // perfil de expertos (calor) para guardar al salir y cargar al empezar
    double vram_gb = 0;          // 0 = automático (~85% de la VRAM)
    int trozo_prompt = 0;        // tokens por trozo al leer el prompt (0 = automático, plan automático)
    // Escritura especulativa (sin modelo extra): se busca en lo ya escrito cómo siguió la última vez la misma frase y se
    // comprueban esos tokens de golpe, leyendo los pesos una sola vez.  La respuesta no cambia, solo cuesta menos.
    bool especulativa = true;
    int borrador = 6;            // tokens como mucho por comprobación (0 = apagado)
    // ⚡ Borrador propio (solo MoE sin capas recurrentes): cuando lo escrito no da pistas, el mismo modelo con menos
    // expertos propone los tokens siguientes y se comprueban de golpe con el modelo entero.  El texto no cambia.
    // 🤖 Modo agente (si no, chat): con gráfica, la VRAM se llena con los expertos que más se usan en tus tareas y se
    // quedan; en chat, los activos de cada token se turnan en la gráfica y los demás esperan en la RAM.
    bool borrador_propio = true;
    bool borrador_propio_forzado = false;  // solo pruebas: el borrador propio en cada token aunque no compense
    // Solo para pruebas: propone en cada token (lo que haya en lo escrito, aunque no compense), para que haya muchos
    // rechazos y se compruebe que deshacer (también el estado de las capas recurrentes) sale exacto.
    bool borrador_forzado = false;
    // Bytes como mucho para la caché K/V (0 = sin límite): si el contexto pedido no cabe, se reduce y se avisa.
    uint64_t ram_kv_max = 0;
    TipoKV kv = TipoKV::F32;     // en cuánto se guarda la memoria K/V (Cece usa Q8: ver kernels/cpu/vista_kv.hpp)
};

struct MuestreoCharla {
    float temp = 0.7f, top_p = 0.95f, min_p = 0.05f, repeticion = 1.0f;
    float presencia = 0.0f;  // presence_penalty: se resta una vez a cada token de los últimos escritos
    int top_k = 40;
    uint32_t semilla = 0xFFFFFFFFu;  // al azar
    bool ignorar_fin = false;
};

struct PensarCharla {
    bool activo = true;
    int presupuesto = -1;      // tokens de razonamiento como mucho (-1: sin límite)
    int repasos = 0;           // xmax: veces que cambia el cierre del razonamiento por un repaso
    std::string esfuerzo;      // "low", "medium", "high" (para las plantillas que lo usan)
    std::string instruccion;   // se añade a las instrucciones de sistema
    std::string texto_repaso;  // lo que se inserta en vez del cierre
};

struct ResultadoCharla {
    std::string texto, razonamiento, error;
    int tokens = 0, leidos = 0, reutilizados = 0, tokens_razon = 0, repasos = 0, olvidados = 0;
    int propuestos = 0, aceptados = 0;  // tokens del borrador especulativo
    bool lector_externo = false;        // el prompt lo leyó otro motor (motor mixto: llama.cpp lee, este escribe)
    double tok_s = 0, lectura_tok_s = 0, segundos = 0;
    bool parada = false, razon_recortada = false;
    bool razon_sin_sitio = false;  // el razonamiento se cerró porque se acababa el contexto (para que quepa la respuesta)
    bool cortada = false;          // el contexto se acabó a mitad de la respuesta
    uint64_t huella = 1469598103934665603ull;  // FNV-1a de los tokens generados (para comparar salidas)
};

class LoteCharla;

class Charla {
  public:
    Charla(const fs::path & modelo, const OpcionesCharla & o);
    ~Charla();

    // `salida(trozo, es_razonamiento)` recibe el texto según sale; si devuelve false se para.
    ResultadoCharla responder(const std::vector<MensajeCharla> & historial, const std::string & sistema,
                              const PensarCharla & pensar, int max_tokens, int & olvidados,
                              const std::function<bool(const std::string &, bool)> & salida);
    // Solo velocidad: lee `n_prompt` tokens y genera `n_gen`.
    ResultadoCharla medir(int n_prompt, int n_gen);

    // 🔀 Motor mixto: otro motor lee el prompt y deja en `st` la caché K/V de las posiciones [desde, hasta) (las de
    // antes ya están).  Si devuelve false, lee este motor.  El último token del prompt lo calcula siempre este (así los
    // logits y todo lo que se escribe son suyos).  Solo modelos sin capas recurrentes; `minimo`: tokens nuevos mínimos.
    using LectorPrompt = std::function<bool(const std::vector<int32_t> & prompt, int desde, int hasta, Estado & st)>;
    void usar_lector(LectorPrompt f, int minimo = 16) { lector_ = std::move(f); lector_minimo_ = std::max(1, minimo); }
    // 📖 Borrador de fuera (el diccionario Engram de cece): con lo que hay en la memoria y `t` (el siguiente token), hasta
    // `max` tokens.  Se usa cuando los n-gramas de la tarea proponen menos.  Solo cambia la velocidad.
    using Proponedor = std::function<std::vector<int32_t>(const std::vector<int32_t> & memoria, int32_t t, int max)>;
    void usar_proponedor(Proponedor f) { proponedor_ = std::move(f); }
    bool recurrente() const { return recurrente_; }
    std::string resumen_adivino() const { return m_ ? m_->resumen_adivino() : ""; }
    const Estado & estado() const { return st_; }

    MuestreoCharla muestreo;
    int contexto() const { return n_ctx_; }
    // Si el contexto pedido no cabía en la memoria y se redujo: por qué (vacío si no).
    const std::string & aviso_contexto() const { return aviso_contexto_; }
    const std::string & aviso_memoria() const { return aviso_memoria_; }
    Modelo & modelo() { return *m_; }
    const Tokenizador & tokenizador() const { return *tok_; }
    Cocina * cocina() { return cocina_.get(); }
    bool tiene_expertos() const { return hay_expertos_; }
    Cocinero * cocinero() { return cocinero_principal_; }
    const std::vector<std::unique_ptr<Cocinero>> & cocineros() const { return cocineros_; }
    const std::string & aviso_gpu() const { return aviso_gpu_; }
    std::string descripcion() const;
    // Memoria entre sesiones: guarda en disco lo que el modelo ya ha leído (caché K/V y estado recurrente) para no volver a
    // leer la conversación.  `cargar_estado` devuelve cuántos tokens se recuperaron (0 si no hay nada válido).
    bool guardar_estado(const fs::path & archivo);
    size_t cargar_estado(const fs::path & archivo);
    // 🧠 Lo mismo en un bloque de la RAM (los mismos bytes que el archivo).  `max_bytes` (0 = sin límite): si ocuparía
    // más, no se copia y devuelve false.
    bool guardar_estado(std::vector<uint8_t> & bloque, size_t max_bytes = 0);
    size_t cargar_estado(const std::vector<uint8_t> & bloque);
    const std::string & huella() const { return huella_; }  // identifica el modelo y el contexto con que se guardó
    const std::vector<int32_t> & generados() const { return generados_; }  // los tokens de la última respuesta
    // Plantilla aplicada (para depurar).
    std::string renderizar(const std::vector<MensajeCharla> & historial, const std::string & sistema,
                           const PensarCharla & pensar, bool generar = true) const;

  private:
    friend class LoteCharla;
    std::vector<int64_t> trozos_prompt(int64_t tokens) const;  // en cuántos trozos se lee el prompt (plan del prompt)
    std::unique_ptr<Modelo> m_;
    std::unique_ptr<Tokenizador> tok_;
    std::vector<std::unique_ptr<Cocinero>> cocineros_;
    Cocinero * cocinero_principal_ = nullptr;
    fs::path perfil_;
    std::unique_ptr<Cocina> cocina_;
    uint64_t vram_densos_ = 0;
    bool hay_expertos_ = false;
    std::string aviso_gpu_;
    Estado st_;
    int n_ctx_ = 0;
    std::string aviso_contexto_, aviso_memoria_;
    std::string huella_;
    int trozo_ = 0;  // --lote: tokens por trozo del prompt (0 = automático)
    std::vector<int32_t> en_memoria_, generados_;  // tokens que ya están en la caché, en orden
    LectorPrompt lector_;
    Proponedor proponedor_;
    int lector_minimo_ = 16;
    bool leer_con_lector(const std::vector<int32_t> & prompt, size_t & i);  // true si lo leyó el otro motor
    // Modelos con capas recurrentes: no se puede "volver atrás" (salvo lo justo tras comprobar un borrador), así que
    // se guarda una foto al terminar el prompt.
    struct Foto {
        int n_pos = -1;
        std::vector<std::vector<float>> conv, ssm;
    } foto_;
    bool recurrente_ = false;
    std::mt19937 rng_;
    std::string bos_txt_, eos_txt_;
    struct Plantilla;
    std::unique_ptr<Plantilla> plantilla_;
    int32_t tok_cierre_ = -1, tok_inicio_ = -1;  // </think> y <think> si son un solo token

    int muestrear(std::vector<float> & logits, const std::vector<int32_t> & recientes);
    // Mete el token `t` (ya elegido) en la memoria y deja en `lg` los logits del siguiente.  Si lo que se había adivinado
    // coincide, no hay que calcular nada; si no, se calcula (con un borrador nuevo si hay con qué).
    void avanzar(int32_t t, std::vector<float> & lg, ResultadoCharla & r);
    // Borrador por n-gramas.  En `conf`, la seguridad de cada token propuesto: (veces que vino + 1) / (vistas + 2).
    std::vector<int32_t> proponer(int32_t t, int max, std::vector<float> * conf = nullptr) const;
    // 🎯 Los tokens más usados en la tarea actual: para cada secuencia de 1 a 4 tokens de la conversación (instrucciones,
    // mensajes, salidas de herramientas, archivos leídos, respuestas…), qué token vino después y cuántas veces.  El
    // borrador propone el que más se ha usado en la tarea (con empate, el más reciente).  Sigue a la memoria: lo que se
    // olvida o se rehace deja de contar.  Solo cambia la velocidad: lo propuesto siempre se comprueba.
    struct TablaTarea {
        static constexpr int kOrden = 4, kSig = 6;
        struct Sig {
            int32_t tok[kSig];
            uint32_t n[kSig];
            uint32_t total = 0;
            int32_t ultimo = -1;  // lo que vino la última vez
            uint8_t k = 0;
        };
        std::unordered_map<uint64_t, Sig> m;
        std::vector<int32_t> toks;  // lo que está contado (sigue a en_memoria_)
        static uint64_t clave(int orden, const int32_t * t) {  // los `orden` tokens que acaban justo antes
            uint64_t h = 0x9E3779B97F4A7C15ULL * (uint64_t) (orden + 1);
            for (int q = 0; q < orden; ++q) {
                h = (h ^ (uint32_t) t[q]) * 0x100000001B3ULL;
                h ^= h >> 29;
            }
            return h;
        }
        void contar(size_t p, int signo);           // el token de la posición p tras sus 1..4 anteriores
        void seguir(const std::vector<int32_t> & memoria);  // se pone al día con la memoria (descuenta lo que ya no está)
        const Sig * buscar(uint64_t c) const {
            const auto it = m.find(c);
            return it == m.end() || it->second.total == 0 ? nullptr : &it->second;
        }
        void vaciar() { m.clear(); toks.clear(); }
    } tarea_;
    void cerrar_borrador();
    struct Borrador {
        std::vector<int32_t> toks;   // lo adivinado que ya está en la caché K/V, sin confirmar
        std::vector<float> lg;       // logits tras cada token propuesto (desde la fila `fila`: las de antes ya se usaron)
        std::vector<float> conf;     // seguridad de cada token propuesto (para aprender cuánto acierta cada nivel)
        size_t fila = 0;
        // Lo aprendido (se guarda entre respuestas): cuánto aciertan los tokens según su seguridad (5 niveles) y lo que
        // cuesta comprobar 1 + L tokens a la vez, en tokens solos.
        std::vector<uint8_t> propio; // 1 si ese token lo propuso el borrador propio (aprende en su tabla)
        float acierto[5] = {0.2f, 0.35f, 0.5f, 0.6f, 0.7f};
        // Borrador propio: cuánto acierta según su probabilidad entre los candidatos (se empieza confiado: con menos
        // expertos casi siempre sale lo mismo; si no, lo aprende en pocos tokens) y lo que tarda cada uno.
        float acierto_propio[5] = {0.8f, 0.8f, 0.8f, 0.85f, 0.9f};
        float media_propio = 0.8f;   // lo que acierta de media (para elegir entre él y los n-gramas antes de proponer)
        double coste[17] = {};       // 0: sin medir
        double ms_uno = 0;           // lo que tarda un token solo (media móvil)
        double ms_propio = 0;        // lo que tarda un token del borrador propio (media móvil)
        int sin_probar = 0;          // tokens seguidos sin proponer porque no compensaba (cada 16 se prueba con uno)
        int sin_probar_propio = 0;
        int sin_medir_uno = 0;       // pasos desde el último token solo (cada 64 se mide otra vez lo que tarda)
        // Lo que de verdad cuesta cada token con el borrador propio (media móvil de sus rondas: borradores + comprobar,
        // entre los tokens que dio).  La ronda en curso: de quién es, lo que costó y los tokens que lleva dados.
        double ms_por_token_propio = 0, ms_ronda = 0, ms_borradores = 0;
        bool ronda_propia = false;
        int servidos = 0;
        static int nivel(float c) { return std::min(4, std::max(0, (int) (c * 5.0f))); }
        void aprender(float c, bool bien, bool de_propio) {
            float & a = (de_propio ? acierto_propio : acierto)[nivel(c)];
            a = 0.9f * a + 0.1f * (bien ? 1.0f : 0.0f);
            if (de_propio) media_propio = 0.95f * media_propio + 0.05f * (bien ? 1.0f : 0.0f);
        }
        void soltar() { toks.clear(); lg.clear(); conf.clear(); propio.clear(); fila = 0; }  // lo de la comprobación en curso
    } borr_;
    bool espec_ = true, forzar_borr_ = false, propio_ = false, forzar_propio_ = false;
    int k_borr_ = 6;
    // Candidatos del borrador propio: los tokens que ya salieron en la conversación y los 8192 primeros del vocabulario
    // (en los BPE, los más frecuentes van primero).  Ordenados, sin repetir.
    std::vector<uint8_t> visto_;
    std::vector<int32_t> cand_;
    size_t cand_hasta_ = 0;  // tokens de en_memoria_ ya mirados
    void ver_candidato(int32_t t);
    const std::vector<int32_t> & candidatos(int32_t t);
    // Propone hasta `max` tokens con el borrador propio (los que compensen, como poco uno) después de `t`.
    void proponer_propio(int32_t t, int max, std::vector<int32_t> & d, std::vector<float> & conf);
    void cerrar_ronda();
    int preparar_memoria(const std::vector<int32_t> & prompt);  // devuelve cuántos tokens se reutilizan
    size_t tokens_guardables() const;
    template <class W> void escribir_estado(W & w, size_t n) const;
    template <class R> size_t leer_estado(R & r);
    void hacer_foto();
};


// 🚦 Lote continuo: varias conversaciones a la vez con el mismo modelo (como los «slots» de un servidor).  Cada hueco
// tiene su memoria K/V y recuerda lo que ya leyó: si la misma conversación vuelve, solo se lee lo nuevo.  El prompt de
// quien llega se lee aparte, en trozos (lectura en lotes grandes), entre paso y paso de la escritura; y cada paso de
// escritura calcula un token de TODAS las conversaciones que están escribiendo, juntas: los pesos se leen una vez
// para todas.  Sin escritura especulativa (eso es para una sola conversación).
struct TrabajoLote {
    std::vector<MensajeCharla> historial;
    std::string sistema;
    PensarCharla pensar;
    int max_tokens = 0;
    MuestreoCharla muestreo;
    uint64_t conversacion = 0;                               // huella de la conversación (para reusar su hueco)
    std::function<bool(const std::string &, bool)> salida;  // se llama desde el hilo del lote
};

struct EstadisticasLote {
    uint64_t pasos = 0, tokens = 0, tokens_leidos = 0, reutilizados = 0, compartidos = 0;
    int max_juntos = 0, huecos = 0, activos = 0, esperando = 0;
    double juntos_medio() const { return pasos ? (double) tokens / (double) pasos : 0; }
};

class LoteCharla {
  public:
    LoteCharla(Charla & ch, int huecos, int contexto_hueco);
    ~LoteCharla();
    // Atiende un trabajo (bloquea hasta que termina; la salida se llama desde el hilo del lote).
    ResultadoCharla atender(TrabajoLote & t);
    EstadisticasLote estadisticas();
    int contexto_hueco() const { return ctx_hueco_; }

  private:
    struct Pedido;
    struct Hueco;
    Charla & ch_;
    int ctx_hueco_;
    std::vector<std::unique_ptr<Hueco>> huecos_;
    std::deque<Pedido *> cola_;
    std::mutex mu_;
    std::condition_variable cv_, cv_hecho_;
    std::thread hilo_;
    bool salir_ = false;
    uint64_t reloj_ = 0;
    EstadisticasLote est_;
    double ms_tok_lectura_ = 0, ms_paso_ = 0;  // lo que tarda leer un token del prompt y un paso de escritura
    void bucle();
    bool admitir(Hueco & h, Pedido * p);
    void leer_trozo(Hueco & h);
    void paso();
    void terminar(Hueco & h);
};

}  // namespace cece::nucleo
