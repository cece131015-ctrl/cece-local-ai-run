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
#include <string>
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
    int adivino_extra = 2;       // expertos de más que adivina por token
    // Gráficas (Vulkan): -1 = automático (todas las dedicadas; si no hay, la integrada), -2 = ninguna,
    // -3 = todas (también las integradas), n = solo la número n.  `gpus`: una lista concreta (tiene prioridad).
    int gpu = -1;
    std::vector<int> gpus;
    fs::path perfil;             // perfil de expertos (calor) para guardar al salir y cargar al empezar
    double vram_gb = 0;          // 0 = automático (~85% de la VRAM)
    int trozo_prompt = 0;        // tokens por trozo al leer el prompt (0 = automático, plan de Basalt)
};

struct MuestreoCharla {
    float temp = 0.7f, top_p = 0.95f, min_p = 0.05f, repeticion = 1.0f;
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
    double tok_s = 0, lectura_tok_s = 0, segundos = 0;
    bool parada = false, razon_recortada = false;
    uint64_t huella = 1469598103934665603ull;  // FNV-1a de los tokens generados (para comparar salidas)
};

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

    MuestreoCharla muestreo;
    int contexto() const { return n_ctx_; }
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
    const std::string & huella() const { return huella_; }  // identifica el modelo y el contexto con que se guardó
    const std::vector<int32_t> & generados() const { return generados_; }  // los tokens de la última respuesta
    // Plantilla aplicada (para depurar).
    std::string renderizar(const std::vector<MensajeCharla> & historial, const std::string & sistema,
                           const PensarCharla & pensar, bool generar = true) const;

  private:
    std::vector<int64_t> trozos_prompt(int64_t tokens) const;  // en cuántos trozos se lee el prompt (Basalt)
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
    std::string huella_;
    int trozo_ = 0;  // --lote: tokens por trozo del prompt (0 = automático)
    std::vector<int32_t> en_memoria_, generados_;  // tokens que ya están en la caché, en orden
    // Modelos con capas recurrentes: no se puede "volver atrás", así que se guarda una foto al terminar el prompt.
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
    int preparar_memoria(const std::vector<int32_t> & prompt);  // devuelve cuántos tokens se reutilizan
    void hacer_foto();
};

}  // namespace cece::nucleo
