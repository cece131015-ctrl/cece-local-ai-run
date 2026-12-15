// nucleo/src/cocina/cocina.hpp - la cocina de expertos del motor propio (idea de Cece, estructura externo).
//
//   🥫 Despensa (SSD)      cada experto se lee suelto del GGUF (sus filas de gate/up/down están seguidas).
//   🧑‍🍳 Ayudante (RAM)      caché de expertos con presupuesto fijo; saca el que lleva más tiempo sin usarse.
//   🏃 Pasaplatos (CPU)    hilos que traen expertos del SSD a la RAM (urgentes primero, luego los adivinados).
//   👨‍🍳 Cocinero (GPU)      calcula con los expertos que ya están en la gráfica (kernels/vulkan).
//   🔮 Adivino             antes de terminar una capa prueba el enrutador de la siguiente con el mismo estado y
//                          pide esos expertos por adelantado; mide cuánto acierta.
#pragma once

#include "../modelos/modelo.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cece::nucleo {

class Cocinero;
struct BuferGpu;

struct EstadisticasCocina {
    // ayudante (RAM)
    uint64_t pedidos = 0, en_ram = 0, esperados = 0, leidos_al_momento = 0;
    // pasaplatos
    uint64_t traidos = 0, bytes_traidos = 0, desalojados = 0;
    double ms_esperando = 0, ms_leyendo = 0;
    // gráfica (reparto en tres: en la VRAM → GPU, si no → CPU, y solo unos pocos se suben por token)
    uint64_t gpu_pedidos = 0, gpu_ya = 0, gpu_subidos = 0, bytes_a_gpu = 0, gpu_a_cpu = 0;
    uint64_t prompt_gpu = 0, prompt_cpu = 0;  // leyendo el prompt: los que el reparto del prompt mandó a cada lado
    uint64_t adelantados = 0, adelantados_usados = 0, adelantados_copiados = 0;  // 🔮 subidos por adelantado por el adivino
    double ms_subiendo = 0;
    // adivino
    uint64_t adivinados = 0, adivinados_bien = 0, elegidos = 0, elegidos_adivinados = 0, adivinados_lejos = 0;
    uint64_t cancelados = 0;  // mal adivinados que aún no se habían empezado a leer: no se leen
    uint64_t devuelto_al_sistema = 0;  // bytes de caché de archivos devueltos (page_cache_drop externo)

    double acierto_ram() const { return pedidos ? 100.0 * en_ram / pedidos : 0; }
    double precision_adivino() const { return adivinados ? 100.0 * adivinados_bien / adivinados : 0; }
    double cobertura_adivino() const { return elegidos ? 100.0 * elegidos_adivinados / elegidos : 0; }
    std::string resumen() const;
};

class Cocina : public FuenteExpertos {
  public:
    // presupuesto_ram: bytes para el ayudante (0 = automático).  hilos: pasaplatos (0 = automático).
    Cocina(Modelo & m, uint64_t presupuesto_ram = 0, int hilos = 0);
    ~Cocina() override;

    VistaExperto pedir(int capa, int e) override;
    void soltar(int capa, int e) override;
    void anticipar(int capa, const std::vector<int> & expertos, int lejania = 1) override;
    void nuevo_paso() override;
    // Perfil de expertos (#477): el "calor" de cada experto se guarda al salir y, al volver a
    // cargar el modelo, los más usados se traen a la RAM antes de que se pidan.
    bool guardar_perfil(const fs::path & ruta);
    int cargar_perfil(const fs::path & ruta);  // devuelve cuántos expertos pidió por adelantado (-1: no había)
    void elegidos(int capa, const std::vector<int> & expertos) override;
    bool listo(int capa, int e) override;
    bool en_gpu(int capa, int e, VistaExperto & v) override;
    void decidir_gpu(int capa, const std::vector<int> & exps) override;
    void adelantar_gpu(int capa, const std::vector<int> & pred) override;
    std::vector<SubidaGpu> tomar_subidas() override;
    void plan_prompt(int capa, const std::vector<int> & exps, const std::vector<int> & filas, int hilos) override;
    // 👨‍🍳 Huecos para expertos en la VRAM (se llenan desde la RAM, copiando el procesador).  Devuelve cuántos.
    // `hilos_cpu`: los que calculan en la CPU (para los precios de los turnos).
    int usar_gpu(Cocinero * c, uint64_t bytes, int hilos_cpu = 0);
    int huecos_gpu() const { return (int) gpu_.size(); }
    // 🤖 Modo agente: la VRAM se llena ya con los expertos que más usa este modelo en tus tareas (el perfil de otras
    // veces) y el calor que decide quién se queda en la gráfica recuerda más (se enfría 8 veces más despacio): los más
    // usados de la tarea no se cambian por uno que sale una vez.  Devuelve cuántos dejó puestos.  (Modo chat, lo normal:
    // los activos de cada token se turnan en la gráfica y el resto espera en la RAM.)
    int modo_agente();

    EstadisticasCocina estadisticas();
    int huecos() const { return (int) huecos_.size(); }
    uint64_t bytes_por_experto() const { return bytes_hueco_; }
    uint64_t bytes_expertos_modelo() const { return bytes_total_; }

  private:
    // Dónde está cada trozo de un experto en el archivo.
    struct Trozo {
        int archivo = 0;
        uint64_t desplazamiento = 0, bytes = 0;
        Peso forma;  // tipo y dimensiones (una matriz)
    };
    struct Receta {  // un experto: 2 o 3 trozos
        Trozo t[3];
        int n = 0;
        bool fusionado = false;  // gate_up + down
        uint64_t bytes = 0;
    };
    enum class Estado : uint8_t { Vacio, Cargando, Listo };
    struct Hueco {
        int capa = -1, e = -1;
        Estado estado = Estado::Vacio;
        int fijado = 0;
        uint64_t uso = 0;
        uint8_t * datos = nullptr;
    };

    Modelo & m_;
    std::vector<std::vector<Receta>> recetas_;  // [capa][experto]
    std::vector<Hueco> huecos_;
    uint8_t * memoria_ = nullptr;
    uint64_t bytes_hueco_ = 0, bytes_total_ = 0;
    std::unordered_map<uint64_t, int> donde_;  // clave(capa, e) -> hueco
    std::mutex mu_;
    std::condition_variable cv_listo_, cv_trabajo_;
    std::deque<uint64_t> urgentes_, anticipados_, lejanos_;
    std::vector<std::thread> pasaplatos_;
    bool salir_ = false;
    uint64_t reloj_ = 0;
    EstadisticasCocina est_;
    struct HuecoGpu {
        int capa = -1, e = -1;
        uint64_t uso = 0;
        BuferGpu * b = nullptr;
        bool pendiente = false;  // es suyo, pero sus datos aún no están en la VRAM (se copian al usarlo)
        bool adelantado = false; // lo puso el adivino y aún no se ha usado
    };
    Cocinero * cocinero_ = nullptr;
    std::vector<HuecoGpu> gpu_;
    std::unordered_map<uint64_t, int> donde_gpu_;
    std::vector<SubidaGpu> subidas_;  // copias a la VRAM pendientes (las hace el hilo de la gráfica)
    struct DecisionGpu {
        int hueco = -1;     // -1: la CPU
        bool subir = false;  // hay que copiarlo a ese hueco antes de calcular
    };
    std::unordered_map<uint64_t, DecisionGpu> decision_gpu_;
    std::vector<std::vector<float>> calor_gpu_;  // como calor_, pero solo de esta sesión (decide quién calcula)
    DecisionGpu decidir_una(int capa, int e);
    // 🔁 Turnos (turnos.h): precios en bytes por milisegundo (fijos en una sesión) y subidas del adivino por capa.
    uint64_t precio_bus_ = 0, precio_gpu_ = 0, precio_cpu_ = 0;
    int adelanto_max_ = 2;
    bool sabe_gpu(int capa, int e) const;
    void copias_a_gpu(int capa, int e, const VistaExperto & v, BuferGpu * b, std::vector<SubidaGpu> & s) const;
    uint64_t reloj_gpu_ = 0, ronda_gpu_ = 0;
    int subidas_paso_ = 0, presupuesto_subidas_ = 1 << 30;
    // Plan para leer el prompt (plan del prompt): +1 = a la gráfica aunque no quede presupuesto, -1 = lo hace la CPU.
    std::unordered_map<uint64_t, int8_t> plan_;
    int cargando_ = 0;  // huecos que están trayendo los pasaplatos
    // Platos aparte: si no queda ningún hueco libre (todo fijado o trayéndose), el experto se lee en uno temporal.
    std::unordered_map<uint64_t, std::vector<uint8_t>> aparte_;
    // calor: cuántas veces se eligió cada experto (se va enfriando: se divide entre 2 cada 128 pasos)
    std::vector<std::vector<float>> calor_;
    uint64_t pasos_ = 0;
    bool agente_ = false;
    // adivino: lo último que se adivinó para cada capa
    std::vector<std::vector<int>> adivinado_;

    static uint64_t clave(int capa, int e) { return ((uint64_t) (uint32_t) capa << 32) | (uint32_t) e; }
    int buscar_hueco_libre();               // con mu_ tomado
    void traer(int h);                      // lee del SSD (sin mu_)
    void bucle_pasaplatos();
    VistaExperto vista(int capa, int e, const uint8_t * datos) const;
    void encolar(int capa, int e, int prioridad);  // 0 urgente, 1 capa siguiente, 2 la de después (con mu_ tomado)
};

uint64_t ram_libre_bytes();

}  // namespace cece::nucleo
