// nucleo/src/kernels/vulkan/cocinero.hpp - 👨‍🍳 el cocinero: calcula en la gráfica (Vulkan: NVIDIA, AMD, Intel).
//
// Vulkan se carga al arrancar (vulkan-1.dll / libvulkan.so.1 / libvulkan.dylib): si el equipo no lo tiene, el
// motor sigue en la CPU.  Los pesos que caben se suben a la VRAM; los expertos llegan desde la RAM (la cocina) a
// través de un búfer intermedio que copia el procesador.
#pragma once

#include "../cpu/ops.hpp"

#include <memory>
#include <string>
#include <vector>

namespace cece::nucleo {

struct InfoGpu {
    int indice = -1;
    std::string nombre, fabricante, driver, info_driver;
    uint32_t id_fabricante = 0, id_dispositivo = 0, version_driver = 0, version_api = 0;
    bool discreta = false, integrada = false, software = false;
    // Para elegir: dedicada > integrada > otra > software
    int prioridad() const { return discreta ? 3 : integrada ? 2 : software ? 0 : 1; }
    std::string uuid, pci;  // qué tarjeta es: la misma para todos los programas que la vean («0000:01:00.0»; vacío: no lo dice)
    uint64_t vram = 0;  // memoria local del dispositivo (bytes)
    uint64_t max_bufer = 0;  // lo más grande que puede leer un shader de una vez
};

// GPUs que ve Vulkan (vacío si no hay Vulkan o no hay GPU).  `error` explica por qué no hay ninguna.
std::vector<InfoGpu> listar_gpus_vulkan(std::string * error = nullptr);

struct BuferGpu;  // memoria en la gráfica


class Cocinero {
  public:
    // indice < 0: la mejor (dedicada > integrada > software).  limite_vram 0: ~85% de la VRAM.
    static std::unique_ptr<Cocinero> crear(int indice, uint64_t limite_vram, std::string & error);
    ~Cocinero();

    const InfoGpu & gpu() const { return info_; }
    bool sabe(Tipo t) const;
    uint64_t usada() const { return usada_; }
    uint64_t limite() const { return limite_; }
    uint64_t libre() const { return limite_ > usada_ ? limite_ - usada_ : 0; }
    // Bytes por milisegundo que pasan de la RAM a la VRAM (medido una vez al crear el cocinero; 0 si no se pudo).
    double bus_bytes_ms() const { return bus_bytes_ms_; }

    // Reserva memoria en la gráfica (nullptr si no queda) y sube datos (por el búfer intermedio).
    BuferGpu * reservar(uint64_t bytes);
    void subir(BuferGpu * b, uint64_t desplazamiento, const void * datos, uint64_t bytes);
    void liberar(BuferGpu * b);
    // Sube un peso entero y deja apuntado en él dónde está.  false si no cabe o el formato no se sabe hacer.
    bool subir_peso(Peso & w);
    // La gráfica donde está un búfer, y devolver un peso subido a la CPU (libera su memoria en la gráfica).
    static Cocinero * dueno(const BuferGpu * b);
    static void soltar_peso(Peso & w);

    struct Tarea {
        const Peso * w;
        const float * x;
        int64_t ld_x;
        float * y;
        int64_t ld_y;
        int n_tok;
        int64_t r0 = 0, filas = -1;
    };
    // Calcula todas las tareas en un solo envío y espera.
    void matvec(const std::vector<Tarea> & tareas);

    // Una FFN entera (un experto, el compartido o la de una capa densa) sobre m tokens: gate·up → silu → down.
    struct TareaFfn {
        const Peso * gate_up = nullptr;  // fusionado (primero gate, luego up); si no, gate y up
        const Peso * gate = nullptr, * up = nullptr, * down = nullptr;
        const float * x = nullptr;  // m filas de entrada
        int64_t ld_x = 0;
        int m = 0;
        float * y = nullptr;  // m filas de salida (sin pesar)
        int64_t ld_y = 0;
    };
    // ⚡ Todo en un solo envío: primero las subidas pendientes (expertos que llegan a la VRAM), luego gate·up de todas,
    // la activación y down.  Antes eran un envío por subida y dos por experto, con la CPU haciendo la activación.
    void ffn(const std::vector<TareaFfn> & tareas, const std::vector<SubidaGpu> & subidas = {});
    // 🔮 Sube expertos por adelantado sin esperar (lo que el adivino da por seguro para la capa siguiente): la gráfica
    // copia mientras la CPU sigue.  El siguiente ffn() espera a que esté (barrera).  false: no cabe o no se pudo.
    bool adelantar(const std::vector<SubidaGpu> & subidas);

    struct Estadisticas {
        uint64_t envios = 0, tareas = 0, bytes_subidos = 0, gemm = 0;
        double ms_esperando = 0;
    } est;

  private:
    Cocinero() = default;
    struct Impl;
    std::unique_ptr<Impl> d_;
    InfoGpu info_;
    uint64_t usada_ = 0, limite_ = 0;
    double bus_bytes_ms_ = 0;
};

// La gráfica donde está ese peso (nullptr si no está en ninguna).
Cocinero * dueno_de(const Peso & w);

// Conecta el cocinero a los kernels de CPU: matmul() usa la GPU para los pesos que estén allí.
void usar_cocinero(Cocinero * c);
// Varias gráficas a la vez: cada peso se calcula en la suya.
void usar_cocineros(const std::vector<Cocinero *> & cs);
Cocinero * cocinero_activo();

}  // namespace cece::nucleo
