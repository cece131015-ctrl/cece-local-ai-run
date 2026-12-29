// hardware.hpp - la cocina por dentro: cualquier GPU (NVIDIA, AMD, Intel, Apple...) por cualquier backend que esté
// cargado (CUDA, ROCm/HIP, SYCL, Vulkan, Metal), cualquier CPU y cualquier RAM.
//
// Una misma tarjeta la pueden ver varios backends (una RTX por CUDA y por Vulkan): se agrupan por su id PCI y se
// usa el mejor backend de cada fabricante.  Las velocidades de la RAM y del enlace RAM→GPU se miden (equipo.json).
#pragma once

#include "../nucleo/src/kernels/vulkan/cocinero.hpp"
#include "../nucleo/src/platform/cgrupo.hpp"
#include "util.hpp"

#include "ggml-alloc.h"
#include "ggml-backend.h"

#include <map>
#include <set>
#include <thread>

#if defined(_WIN32)
#include <setupapi.h>
#include <cfgmgr32.h>
#endif
#if defined(__APPLE__)
#include <mach/mach.h>
#include <sys/sysctl.h>
#include <sys/types.h>
#endif

#if defined(__x86_64__) || defined(_M_X64)
#define CECE_X86 1
#if defined(_MSC_VER)
#include <intrin.h>
#else
#include <cpuid.h>
#endif
#endif

namespace cece {

enum class Fabricante { NVIDIA, AMD, INTEL, APPLE, QUALCOMM, OTRO };

inline const char * nombre_fabricante(Fabricante f) {
    switch (f) {
        case Fabricante::NVIDIA: return "NVIDIA";
        case Fabricante::AMD: return "AMD";
        case Fabricante::INTEL: return "Intel";
        case Fabricante::APPLE: return "Apple";
        case Fabricante::QUALCOMM: return "Qualcomm";
        default: return "otro";
    }
}

struct Gpu {
    ggml_backend_dev_t dev = nullptr;
    std::string nombre, descripcion, backend, id;  // CUDA0 · NVIDIA GeForce RTX 5060 · CUDA · 0000:01:00.0
    std::vector<std::string> otros_backends;        // los demás backends que ven la misma tarjeta
    Fabricante fabricante = Fabricante::OTRO;
    std::string familia;                            // "GeForce RTX 50", "Radeon RX 7000 (RDNA 3)"...
    bool integrada = false;                         // memoria compartida con la CPU
    uint64_t libre = 0, total = 0;
    double ancho_banda = 0;                         // GB/s de su memoria (tabla, aproximado)
    double enlace = 0;                              // GB/s RAM → GPU (medido; 0 = sin medir)
    std::map<std::string, std::string> nombres;     // cómo la llama cada backend: {CUDA: CUDA0, Vulkan: Vulkan1}
    int n = -1;                                     // su número en la lista (el que se escribe en --gpu)
    std::string uuid;                               // la tarjeta, para los demás programas (ver identificar_gpus)
    int vulkan = -1;                                // su número en Vulkan (el del motor propio)
};

// 🚫 Una gráfica que el equipo tiene pero ahora no se puede usar: apagada, parada por Windows, sin driver…
struct GpuParada {
    std::string nombre, por_que;  // «it's off…»: qué le pasa y qué hacer
    bool integrada = false;
    uint64_t vram = 0;            // su memoria, si se sabe y puede volver sola (con el cargador, al reiniciar)
    bool avisar = true;           // decirlo también al abrir un modelo (si no, solo en «cece gpu», «cece computer» y el panel)
};

struct Equipo {
    std::vector<Gpu> gpus;            // las que se van a usar: una por tarjeta física, con su mejor backend
    std::vector<Gpu> vistas;          // todas las tarjetas que se ven (para `equipo`), se usen o no
    std::vector<std::string> backends;  // los cargados: CUDA, Vulkan, CPU...
    uint64_t ram_total = 0, ram_libre = 0;
    double ram_gbs = 0;               // lectura de la RAM, medida
    int nucleos = 1, hilos = 1;
    std::string cpu = "CPU";
    bool memoria_unificada = false;   // Apple Silicon o solo gráficas integradas
    bool gpus_a_mano = false;         // 🎮 las eligió el usuario (--gpu, «cece gpu» o el panel); si no, las dedicadas
    bool gpus_todas = false;          // («all»: también las que ahora no van)
    std::vector<std::string> gpus_que_faltan;  // las que eligió y ahora no están (un portátil con batería apaga la dedicada)
    std::vector<GpuParada> paradas;   // las que tiene el equipo y ahora no se pueden usar
    bool identificadas = false;       // (ya se buscó su uuid y su número en Vulkan)

    uint64_t vram_libre() const {
        uint64_t s = 0;
        for (const auto & g : gpus) if (!g.integrada) s += g.libre;
        return s;
    }
    double enlace_min() const {
        double m = 0;
        for (const auto & g : gpus) if (!g.integrada && g.enlace > 0) m = m == 0 ? g.enlace : std::min(m, g.enlace);
        return m;
    }
};

// ------------------------------------------------------------------ fichas de las gráficas
struct FichaGpu {
    Fabricante fab;
    const char * clave;
    const char * familia;
    double gbs;
    bool integrada;
};

// El ancho de banda (GB/s) solo se usa para estimar la velocidad.  Gana la clave más larga que aparezca.
inline const std::vector<FichaGpu> & fichas_gpu() {
    using F = Fabricante;
    static const std::vector<FichaGpu> t = {
        // NVIDIA GeForce RTX 50 (Blackwell, CUDA sm_120)
        {F::NVIDIA, "5090", "GeForce RTX 50", 1792, false}, {F::NVIDIA, "5080", "GeForce RTX 50", 960, false},
        {F::NVIDIA, "5070 Ti", "GeForce RTX 50", 896, false}, {F::NVIDIA, "5070", "GeForce RTX 50", 672, false},
        {F::NVIDIA, "5060 Ti", "GeForce RTX 50", 448, false}, {F::NVIDIA, "5060", "GeForce RTX 50", 448, false},
        {F::NVIDIA, "5050", "GeForce RTX 50", 320, false},
        // RTX 40 (Ada, sm_89)
        {F::NVIDIA, "4090", "GeForce RTX 40", 1008, false}, {F::NVIDIA, "4080 SUPER", "GeForce RTX 40", 736, false},
        {F::NVIDIA, "4080", "GeForce RTX 40", 717, false}, {F::NVIDIA, "4070 Ti SUPER", "GeForce RTX 40", 672, false},
        {F::NVIDIA, "4070 Ti", "GeForce RTX 40", 504, false}, {F::NVIDIA, "4070 SUPER", "GeForce RTX 40", 504, false},
        {F::NVIDIA, "4070", "GeForce RTX 40", 504, false}, {F::NVIDIA, "4060 Ti", "GeForce RTX 40", 288, false},
        {F::NVIDIA, "4060", "GeForce RTX 40", 272, false},
        // RTX 30 (Ampere, sm_86)
        {F::NVIDIA, "3090 Ti", "GeForce RTX 30", 1008, false}, {F::NVIDIA, "3090", "GeForce RTX 30", 936, false},
        {F::NVIDIA, "3080 Ti", "GeForce RTX 30", 912, false}, {F::NVIDIA, "3080", "GeForce RTX 30", 760, false},
        {F::NVIDIA, "3070 Ti", "GeForce RTX 30", 608, false}, {F::NVIDIA, "3070", "GeForce RTX 30", 448, false},
        {F::NVIDIA, "3060 Ti", "GeForce RTX 30", 448, false}, {F::NVIDIA, "3060", "GeForce RTX 30", 360, false},
        {F::NVIDIA, "3050", "GeForce RTX 30", 224, false},
        // RTX 20 (Turing, sm_75) y GTX 16
        {F::NVIDIA, "2080 Ti", "GeForce RTX 20", 616, false}, {F::NVIDIA, "2080 SUPER", "GeForce RTX 20", 496, false},
        {F::NVIDIA, "2080", "GeForce RTX 20", 448, false}, {F::NVIDIA, "2070", "GeForce RTX 20", 448, false},
        {F::NVIDIA, "2060 SUPER", "GeForce RTX 20", 448, false}, {F::NVIDIA, "2060", "GeForce RTX 20", 336, false},
        {F::NVIDIA, "1660", "GeForce GTX 16", 300, false}, {F::NVIDIA, "1650", "GeForce GTX 16", 128, false},
        // AMD Radeon RX 9000 (RDNA 4), AI PRO
        {F::AMD, "9070 XT", "Radeon RX 9000 (RDNA 4)", 640, false}, {F::AMD, "9070", "Radeon RX 9000 (RDNA 4)", 640, false},
        {F::AMD, "9060 XT", "Radeon RX 9000 (RDNA 4)", 320, false}, {F::AMD, "9060", "Radeon RX 9000 (RDNA 4)", 320, false},
        {F::AMD, "R9700", "Radeon AI PRO (RDNA 4)", 640, false},
        // RX 7000 (RDNA 3)
        {F::AMD, "7900 XTX", "Radeon RX 7000 (RDNA 3)", 960, false}, {F::AMD, "7900 XT", "Radeon RX 7000 (RDNA 3)", 800, false},
        {F::AMD, "7900 GRE", "Radeon RX 7000 (RDNA 3)", 576, false}, {F::AMD, "7800 XT", "Radeon RX 7000 (RDNA 3)", 624, false},
        {F::AMD, "7700 XT", "Radeon RX 7000 (RDNA 3)", 432, false}, {F::AMD, "7600", "Radeon RX 7000 (RDNA 3)", 288, false},
        // RX 6000 (RDNA 2)
        {F::AMD, "6950 XT", "Radeon RX 6000 (RDNA 2)", 576, false}, {F::AMD, "6900 XT", "Radeon RX 6000 (RDNA 2)", 512, false},
        {F::AMD, "6800", "Radeon RX 6000 (RDNA 2)", 512, false}, {F::AMD, "6750 XT", "Radeon RX 6000 (RDNA 2)", 432, false},
        {F::AMD, "6700", "Radeon RX 6000 (RDNA 2)", 384, false}, {F::AMD, "6650 XT", "Radeon RX 6000 (RDNA 2)", 280, false},
        {F::AMD, "6600", "Radeon RX 6000 (RDNA 2)", 256, false}, {F::AMD, "6500", "Radeon RX 6000 (RDNA 2)", 144, false},
        // RX 5000 (RDNA 1)
        {F::AMD, "5700", "Radeon RX 5000 (RDNA 1)", 448, false}, {F::AMD, "5600", "Radeon RX 5000 (RDNA 1)", 336, false},
        {F::AMD, "5500", "Radeon RX 5000 (RDNA 1)", 224, false},
        // AMD integradas
        {F::AMD, "8060S", "Radeon 8060S (Strix Halo, integrated)", 256, true},
        {F::AMD, "8050S", "Radeon 8050S (Strix Halo, integrated)", 256, true},
        {F::AMD, "890M", "Radeon 890M (integrated)", 120, true}, {F::AMD, "880M", "Radeon 880M (integrated)", 120, true},
        {F::AMD, "780M", "Radeon 780M (integrated)", 90, true}, {F::AMD, "760M", "Radeon 760M (integrated)", 90, true},
        {F::AMD, "680M", "Radeon 680M (integrated)", 75, true}, {F::AMD, "660M", "Radeon 660M (integrated)", 75, true},
        // Intel Arc B (Battlemage) y A (Alchemist)
        {F::INTEL, "B580", "Arc B (Battlemage)", 456, false}, {F::INTEL, "B570", "Arc B (Battlemage)", 380, false},
        {F::INTEL, "B60", "Arc Pro B (Battlemage)", 456, false}, {F::INTEL, "B50", "Arc Pro B (Battlemage)", 224, false},
        {F::INTEL, "A770", "Arc A (Alchemist)", 560, false}, {F::INTEL, "A750", "Arc A (Alchemist)", 512, false},
        {F::INTEL, "A580", "Arc A (Alchemist)", 512, false}, {F::INTEL, "A380", "Arc A (Alchemist)", 186, false},
        {F::INTEL, "A310", "Arc A (Alchemist)", 124, false},
        // Intel integradas
        {F::INTEL, "140V", "Arc 140V (Lunar Lake, integrated)", 136, true}, {F::INTEL, "130V", "Arc 130V (Lunar Lake, integrated)", 136, true},
        {F::INTEL, "Arc(TM) Graphics", "Arc Graphics (integrated)", 100, true}, {F::INTEL, "Arc Graphics", "Arc Graphics (integrated)", 100, true},
        {F::INTEL, "Iris", "Iris Xe (integrated)", 68, true}, {F::INTEL, "UHD", "UHD Graphics (integrated)", 50, true},
        // Apple Silicon (memoria unificada)
        {F::APPLE, "M4 Max", "Apple M4 Max", 546, true}, {F::APPLE, "M4 Pro", "Apple M4 Pro", 273, true},
        {F::APPLE, "M4", "Apple M4", 120, true}, {F::APPLE, "M3 Ultra", "Apple M3 Ultra", 819, true},
        {F::APPLE, "M3 Max", "Apple M3 Max", 400, true}, {F::APPLE, "M3 Pro", "Apple M3 Pro", 150, true},
        {F::APPLE, "M3", "Apple M3", 100, true}, {F::APPLE, "M2 Ultra", "Apple M2 Ultra", 800, true},
        {F::APPLE, "M2 Max", "Apple M2 Max", 400, true}, {F::APPLE, "M2 Pro", "Apple M2 Pro", 200, true},
        {F::APPLE, "M2", "Apple M2", 100, true}, {F::APPLE, "M1 Ultra", "Apple M1 Ultra", 800, true},
        {F::APPLE, "M1 Max", "Apple M1 Max", 400, true}, {F::APPLE, "M1 Pro", "Apple M1 Pro", 200, true},
        {F::APPLE, "M1", "Apple M1", 68, true},
    };
    return t;
}

inline Fabricante fabricante_de(const std::string & desc, const std::string & backend) {
    const std::string d = minus(desc), b = minus(backend);
    if (b == "cuda" || contiene(d, "nvidia") || contiene(d, "geforce") || contiene(d, "rtx") || contiene(d, "quadro") ||
        contiene(d, "tesla") || contiene(d, "gtx"))
        return Fabricante::NVIDIA;
    if (b == "rocm" || b == "hip" || contiene(d, "amd") || contiene(d, "radeon") || empieza(d, "gfx")) return Fabricante::AMD;
    if (contiene(d, "intel") || contiene(d, "arc")) return Fabricante::INTEL;
    if (b == "metal" || contiene(d, "apple")) return Fabricante::APPLE;
    if (contiene(d, "adreno") || contiene(d, "qualcomm")) return Fabricante::QUALCOMM;
    if (b == "sycl") return Fabricante::INTEL;
    return Fabricante::OTRO;
}

inline void rellenar_ficha(Gpu & g) {
    const FichaGpu * mejor = nullptr;
    for (const auto & f : fichas_gpu())
        if (f.fab == g.fabricante && contiene(g.descripcion, f.clave) &&
            (mejor == nullptr || std::strlen(f.clave) > std::strlen(mejor->clave)))
            mejor = &f;
    if (mejor) {
        g.familia = mejor->familia;
        g.ancho_banda = mejor->gbs;
        g.integrada = g.integrada || mejor->integrada;
    } else {
        g.familia = std::string(nombre_fabricante(g.fabricante)) + (g.integrada ? " (integrated)" : "");
        g.ancho_banda = g.integrada ? 80 : 300;
    }
}

// El backend preferido para cada fabricante (CECE_BACKEND / --backend mandan).
inline int prioridad_backend(Fabricante f, const std::string & backend, const std::vector<std::string> & preferidos) {
    const std::string b = minus(backend);
    for (size_t i = 0; i < preferidos.size(); ++i) {
        std::string p = minus(preferidos[i]);
        if (p == "hip") p = "rocm";
        if (p == b) return -100 + (int) i;
    }
    static const std::map<Fabricante, std::vector<std::string>> orden = {
        {Fabricante::NVIDIA, {"cuda", "vulkan"}},
        {Fabricante::AMD, {"rocm", "vulkan"}},
        {Fabricante::INTEL, {"sycl", "vulkan"}},
        {Fabricante::APPLE, {"metal", "vulkan"}},
    };
    auto it = orden.find(f);
    if (it != orden.end())
        for (size_t i = 0; i < it->second.size(); ++i)
            if (it->second[i] == b) return (int) i;
    return b == "vulkan" ? 5 : 10;
}

// "AMD Radeon RX 7900 XTX (RADV NAVI31)" -> "amd radeon rx 7900 xtx": para emparejar tarjetas sin id PCI.
inline std::string desc_normalizada(const std::string & d) {
    std::string r;
    int par = 0;
    for (char c : d) {
        if (c == '(') { ++par; continue; }
        if (c == ')') { par = std::max(0, par - 1); continue; }
        if (par == 0) r += (char) std::tolower((unsigned char) c);
    }
    return recortar(r);
}

inline void leer_ram(uint64_t & total, uint64_t & libre) {
    // (solo pruebas: «total|libre», en GB)
    if (const auto f = partir(entorno("CECE_PRUEBA_RAM"), '|'); f.size() == 2) {
        total = (uint64_t) (std::atof(f[0].c_str()) * 1e9);
        libre = (uint64_t) (std::atof(f[1].c_str()) * 1e9);
        return;
    }
#if defined(_WIN32)
    MEMORYSTATUSEX ms{};
    ms.dwLength = sizeof ms;
    if (GlobalMemoryStatusEx(&ms)) {
        total = ms.ullTotalPhys;
        libre = ms.ullAvailPhys;
    }
#elif defined(__APPLE__)
    int64_t mem = 0;
    size_t len = sizeof mem;
    sysctlbyname("hw.memsize", &mem, &len, nullptr, 0);
    total = (uint64_t) mem;
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    vm_size_t pagina = 4096;
    host_page_size(mach_host_self(), &pagina);
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t) &vm, &n) == KERN_SUCCESS)
        libre = (uint64_t) (vm.free_count + vm.inactive_count + vm.purgeable_count) * pagina;
#else
    std::ifstream f("/proc/meminfo");
    std::string k, unidad;
    uint64_t v = 0;
    while (f >> k >> v >> unidad) {
        if (k == "MemTotal:") total = v * 1024;
        else if (k == "MemAvailable:") libre = v * 1024;
    }
    // 📦 En un contenedor con un límite de memoria, la suya.
    uint64_t lim = 0, lib = 0;
    if (nucleo::memoria_cgrupo(lim, lib)) { total = std::min(total, lim); libre = std::min(libre, std::max<uint64_t>(lib, 1)); }
#endif
}

inline void leer_cpu(Equipo & e) {
    e.hilos = (int) std::max(1u, std::thread::hardware_concurrency());
    e.nucleos = e.hilos;
#if defined(CECE_X86)
    unsigned r[4] = {0, 0, 0, 0};
    auto cpuid = [](unsigned hoja, unsigned out[4]) {
#if defined(_MSC_VER)
        int x[4];
        __cpuid(x, (int) hoja);
        for (int i = 0; i < 4; ++i) out[i] = (unsigned) x[i];
#else
        __cpuid(hoja, out[0], out[1], out[2], out[3]);
#endif
    };
    cpuid(0x80000000u, r);
    if (r[0] >= 0x80000004u) {
        char marca[49] = {0};
        for (unsigned i = 0; i < 3; ++i) {
            cpuid(0x80000002u + i, r);
            std::memcpy(marca + 16 * i, r, 16);
        }
        e.cpu = recortar(marca);
    }
#endif
#if defined(_WIN32)
    DWORD len = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &len);
    if (len > 0) {
        std::vector<char> buf(len);
        auto * p = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(buf.data());
        if (GetLogicalProcessorInformationEx(RelationProcessorCore, p, &len)) {
            int n = 0;
            for (DWORD off = 0; off < len;) {
                auto * x = reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *>(buf.data() + off);
                if (x->Relationship == RelationProcessorCore) ++n;
                off += x->Size;
            }
            if (n > 0) e.nucleos = n;
        }
    }
    if (e.cpu == "CPU") {  // Windows en ARM (Snapdragon X): el nombre está en el registro
        wchar_t buf[256];
        DWORD tam = sizeof buf;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                         RRF_RT_REG_SZ, nullptr, buf, &tam) == ERROR_SUCCESS)
            e.cpu = recortar(utf8_de(buf));
    }
#elif defined(__APPLE__)
    int n = 0;
    size_t len = sizeof n;
    if (sysctlbyname("hw.physicalcpu", &n, &len, nullptr, 0) == 0 && n > 0) e.nucleos = n;
    char marca[128] = {0};
    len = sizeof marca;
    if (sysctlbyname("machdep.cpu.brand_string", marca, &len, nullptr, 0) == 0) e.cpu = marca;
#else
    std::set<std::pair<int, int>> nucleos;
    for (int i = 0; i < e.hilos; ++i) {
        const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/";
        std::ifstream a(base + "physical_package_id"), b(base + "core_id");
        int pkg = -1, core = -1;
        if (a >> pkg && b >> core) nucleos.insert({pkg, core});
    }
    if (!nucleos.empty()) e.nucleos = (int) nucleos.size();
    if (e.cpu == "CPU") {
        std::ifstream f("/proc/cpuinfo");
        for (std::string l; std::getline(f, l);)
            if (empieza(l, "model name") || empieza(l, "Model")) {
                e.cpu = recortar(l.substr(l.find(':') + 1));
                break;
            }
    }
#endif
}

struct PreferenciasGpu {
    std::vector<std::string> backends;  // en orden de preferencia: {"vulkan"}, {"cuda","vulkan"}...
    std::string elegir;                 // 🎮 --gpu: qué tarjetas (ver elegir_gpus; vacío = automático)
    bool sin_gpu = false;
};

// El nombre con el que se enseña y se guarda una tarjeta: «AMD Radeon(TM) 780M Graphics (RADV PHOENIX)» → «AMD Radeon 780M Graphics».
inline std::string nombre_gpu(const Gpu & g) {
    std::string r;
    int par = 0;
    for (char c : g.descripcion.empty() ? g.nombre : g.descripcion) {
        if (c == '(') { ++par; continue; }
        if (c == ')') { par = std::max(0, par - 1); if (!r.empty() && r.back() != ' ') r += ' '; continue; }
        if (par > 0 || (c == ' ' && (r.empty() || r.back() == ' '))) continue;
        r += c;
    }
    return recortar(r);
}
// Y, si hay dos iguales, con su número: «NVIDIA GeForce RTX 3090 #2».
inline std::string clave_gpu(const std::vector<Gpu> & vistas, size_t i) {
    const std::string n = nombre_gpu(vistas.at(i));
    size_t iguales = 0, mia = 0;
    for (size_t k = 0; k < vistas.size(); ++k)
        if (nombre_gpu(vistas[k]) == n) { ++iguales; if (k <= i) ++mia; }
    return iguales > 1 ? n + " #" + std::to_string(mia) : n;
}

// 🎮 Qué gráficas usar, como lo escribe una persona: números de la lista («0», «0,1»), nombres («rtx», «radeon 780m»), «both»,
// «all», «las dos», «dedicated», «integrated», «none» o «auto».
struct EleccionGpu {
    enum Modo { AUTO, NINGUNA, ESTAS } modo = AUTO;
    std::vector<int> cuales;          // sus números en la lista, de menor a mayor
    std::vector<std::string> faltan;  // lo que se pidió y no está
};
inline EleccionGpu elegir_gpus(const std::string & texto, const std::vector<Gpu> & vistas) {
    EleccionGpu r;
    const std::string t = minus(recortar(texto));
    const auto es = [&](std::initializer_list<const char *> v) { return std::any_of(v.begin(), v.end(), [&](const char * x) { return t == x; }); };
    if (t.empty() || es({"auto", "automatic", "automatica", "automática", "automatico", "automático", "default", "normal", "any"})) return r;
    if (es({"no", "none", "ninguna", "off", "cpu", "nada"})) { r.modo = EleccionGpu::NINGUNA; return r; }
    r.modo = EleccionGpu::ESTAS;
    std::set<int> s;
    if (es({"todas", "todos", "todo", "all", "both", "ambas", "las dos", "las 2", "*"})) {
        for (size_t i = 0; i < vistas.size(); ++i) s.insert((int) i);
        r.cuales.assign(s.begin(), s.end());
        return r;
    }
    // (sin espacios ni signos: «rtx 5060» está en «NVIDIA GeForce RTX 5060 Laptop GPU»)
    const auto liso = [](const std::string & x) {
        std::string o;
        for (unsigned char c : x) if (std::isalnum(c) || c >= 0x80) o += (char) std::tolower(c);
        return o;
    };
    std::string cada = recortar(texto);  // (tal como se escribió, para poder decir cuál falta)
    for (const char * sep : {" and ", " y ", " + ", " e "})
        for (size_t p; (p = minus(cada).find(sep)) != std::string::npos;) cada.replace(p, std::strlen(sep), ",");
    for (char & c : cada) if (c == ';' || c == '+' || c == '&') c = ',';
    for (const std::string & crudo : partir(cada, ',')) {
        const std::string x = minus(recortar(crudo));
        if (x.empty()) continue;
        // Un número de la lista («1», «gpu 1»); si no hay tantas, puede ser el del modelo («5060», «780»).
        std::string num = empieza(x, "gpu") ? recortar(x.substr(3)) : x;
        const bool es_num = !num.empty() && std::all_of(num.begin(), num.end(), [](unsigned char c) { return std::isdigit(c); });
        if (es_num && num.size() < 4 && std::strtoull(num.c_str(), nullptr, 10) < vistas.size()) { s.insert(std::atoi(num.c_str())); continue; }
        if (es_num && num.size() < 3) { r.faltan.push_back("GPU " + num); continue; }
        std::string n = es_num ? num : x;
        int cual = 0;  // «#2»: la segunda de las que se llaman igual
        if (const size_t p = n.rfind('#'); p != std::string::npos) { cual = std::atoi(n.c_str() + p + 1); n = recortar(n.substr(0, p)); }
        const bool dedicadas = empieza(n, "dedica") || empieza(n, "discret"), integradas = empieza(n, "integra") || n == "igpu";
        const std::string l = liso(n);
        // (su nombre entero manda: «RTX 5060» no es también la «RTX 5060 Ti»)
        const bool entero = std::any_of(vistas.begin(), vistas.end(), [&](const Gpu & g) { return !l.empty() && liso(nombre_gpu(g)) == l; });
        int van = 0;
        bool alguna = false;
        for (size_t i = 0; i < vistas.size(); ++i) {
            const Gpu & g = vistas[i];
            const bool si = dedicadas ? !g.integrada : integradas ? g.integrada
                          : entero    ? liso(nombre_gpu(g)) == l
                                      : !l.empty() && (contiene(liso(nombre_gpu(g)), l) || l == liso(nombre_fabricante(g.fabricante)));
            if (!si || (cual > 0 && ++van != cual)) continue;
            s.insert((int) i);
            alguna = true;
        }
        if (!alguna) r.faltan.push_back(recortar(crudo));
    }
    r.cuales.assign(s.begin(), s.end());
    return r;
}

// Por qué no se puede usar y qué hacer, con el número de error que le pone Windows (0: ahora mismo no está).
inline std::string por_que_parada(int error, const std::string & marca, bool con_bateria, bool de_portatil) {
    switch (error) {
        case 0: return con_bateria ? "it's off: many laptops turn it off on battery. Plug in the charger and open Cece again."
                       : de_portatil ? "it's off, even with the charger plugged in. In your laptop's app (Lenovo Vantage or Legion Space, Armoury Crate, MSI Center…) set the GPU mode to hybrid, not to integrated only, and restart."
                                     : "it's off or not connected.";
        case 14: return "Windows has to restart before using it. Restart the computer.";
        case 22: return "it's disabled in Windows. Enable it in Device Manager → Display adapters.";
        case 1: case 18: case 28: return "it has no driver. Install the one from " + marca + ".";
        default: return "Windows stopped it (error " + std::to_string(error) + ", usually its driver). Restart the computer; if it happens again, reinstall its driver.";
    }
}

// 🚫 Las gráficas del equipo que ahora no van.  Un portátil que acaba de quedarse sin su RTX iría mucho más lento sin decir por qué.
inline std::vector<GpuParada> gpus_paradas(const std::vector<Gpu> & vistas, bool con_backends) {
    std::vector<GpuParada> r;
    const auto poner = [&](const std::string & nombre, const std::string & marca, int error, bool con_bateria, uint64_t vram) {
        Gpu g;
        g.descripcion = nombre;
        g.fabricante = fabricante_de(nombre, "");
        rellenar_ficha(g);
        GpuParada p;
        p.nombre = nombre_gpu(g);
        p.integrada = g.integrada || (g.fabricante == Fabricante::INTEL && !contiene(minus(nombre), "arc"));
        const bool de_portatil = contiene(minus(nombre), "laptop");  // (una externa sin enchufar es lo normal; la de dentro no)
        p.avisar = !p.integrada && (error != 0 || con_bateria || de_portatil);
        p.por_que = por_que_parada(error, marca, con_bateria, de_portatil);
        if (error != 22 && error != 28 && error != 1 && error != 18 && (error != 0 || con_bateria || de_portatil)) p.vram = vram;
        // (de una que no está pueden quedar varias fichas viejas, o ser la misma que ya se ve)
        const auto misma = [&](const std::string & x) { return desc_normalizada(x) == desc_normalizada(nombre); };
        if (error == 0 && (std::any_of(vistas.begin(), vistas.end(), [&](const Gpu & x) { return misma(x.descripcion); }) ||
                           std::any_of(r.begin(), r.end(), [&](const GpuParada & x) { return misma(x.nombre); }))) return;
        r.push_back(p);
    };
    // (solo pruebas: «nombre|error de Windows|1 si va con batería;…»)
    if (const std::string falsas = entorno("CECE_PRUEBA_PARADAS"); !falsas.empty() || !entorno("CECE_PRUEBA_GPUS").empty()) {
        for (const std::string & x : partir(falsas, ';')) {
            const auto c = partir(x, '|');
            if (c.size() >= 3) poner(c[0], nombre_fabricante(fabricante_de(c[0], "")), std::atoi(c[1].c_str()), c[2] == "1", c.size() > 3 ? (uint64_t) (std::atof(c[3].c_str()) * 1e9) : 0);
        }
        return r;
    }
#if defined(_WIN32)
    (void) con_backends;
    SYSTEM_POWER_STATUS luz{};
    const bool se_sabe = GetSystemPowerStatus(&luz) != 0 && luz.BatteryFlag != 255;
    const bool portatil = se_sabe && !(luz.BatteryFlag & 128), con_bateria = portatil && luz.ACLineStatus == 0;
    const HDEVINFO lista = SetupDiGetClassDevsW(nullptr, L"PCI", nullptr, DIGCF_ALLCLASSES);  // (también las que ahora no están)
    if (lista == INVALID_HANDLE_VALUE) return r;
    struct Apagada { std::string nombre, marca; uint64_t vram; };
    std::vector<Apagada> apagadas;
    SP_DEVINFO_DATA d{};
    d.cbSize = sizeof(d);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(lista, i, &d); ++i) {
        const auto dato = [&](DWORD cual) {
            wchar_t t[1024];
            DWORD n = 0;
            if (!SetupDiGetDeviceRegistryPropertyW(lista, &d, cual, nullptr, reinterpret_cast<BYTE *>(t), sizeof(t), &n)) return std::string();
            std::wstring w(t, std::min<size_t>(n / sizeof(wchar_t), std::size(t)));
            while (!w.empty() && w.back() == L'\0') w.pop_back();
            for (wchar_t & c : w) if (c == L'\0') c = L'\n';  // (los ids son varios)
            return utf8_de(w);
        };
        const std::string ids = minus(dato(SPDRP_HARDWAREID));
        if (!contiene(ids, "&cc_03")) continue;  // (03: lo que saca imagen)
        const std::string marca = contiene(ids, "ven_10de") ? "NVIDIA" : contiene(ids, "ven_1002") || contiene(ids, "ven_1022") ? "AMD" : contiene(ids, "ven_8086") ? "Intel" : "";
        if (marca.empty()) continue;
        std::string nombre = dato(SPDRP_FRIENDLYNAME);
        if (nombre.empty()) nombre = dato(SPDRP_DEVICEDESC);
        // (su memoria la apunta el driver en el registro, y ahí sigue aunque esté apagada)
        uint64_t vram = 0;
        if (const std::string clave = dato(SPDRP_DRIVER); !clave.empty()) {
            const std::string k = "SYSTEM\\CurrentControlSet\\Control\\Class\\" + clave;
            DWORD n = sizeof(vram);
            if (RegGetValueW(HKEY_LOCAL_MACHINE, std::wstring(k.begin(), k.end()).c_str(), L"HardwareInformation.qwMemorySize", RRF_RT_ANY, nullptr, &vram, &n) != ERROR_SUCCESS || vram > (1ull << 40)) vram = 0;
        }
        ULONG estado = 0, error = 0;
        if (CM_Get_DevNode_Status(&estado, &error, d.DevInst, 0) != CR_SUCCESS) {
            // (en un PC de mesa, una que no está es la que se cambió por otra)
            if (portatil && fabricante_de(nombre, "") != Fabricante::OTRO) apagadas.push_back({nombre, marca, vram});
            continue;
        }
        if (!(estado & DN_HAS_PROBLEM)) {
            if (minus(dato(SPDRP_SERVICE)) != "basicdisplay") continue;  // (va bien)
            error = 28;  // el de serie de Windows: imagen y nada más
        }
        const bool sin_nombre = error == 1 || error == 18 || error == 28;
        poner(sin_nombre || nombre.empty() ? marca + " graphics card" : nombre, marca, (int) error, false, vram);
    }
    SetupDiDestroyDeviceInfoList(lista);
    for (const auto & x : apagadas) poner(x.nombre, x.marca, 0, con_bateria, x.vram);
#elif defined(__linux__) && !defined(__ANDROID__)
    // Una NVIDIA sin su driver (tras cambiar de núcleo es lo normal) desaparece igual, sin decir nada.
    std::error_code ec;
    if (con_backends)
        for (fs::directory_iterator it("/sys/bus/pci/devices", ec), fin; !ec && it != fin; it.increment(ec)) {
            std::string clase, marca;
            if (!leer_archivo(it->path() / "class", clase) || !empieza(clase, "0x03") || !leer_archivo(it->path() / "vendor", marca) || !empieza(marca, "0x10de")) continue;
            const std::string id = minus(it->path().filename().string());
            if (std::any_of(vistas.begin(), vistas.end(), [&](const Gpu & g) { return minus(g.id) == id || (g.id.empty() && g.fabricante == Fabricante::NVIDIA); })) continue;
            std::error_code e2;
            const std::string driver = fs::read_symlink(it->path() / "driver", e2).filename().string();
            if (empieza(driver, "vfio") || driver == "pci-stub") continue;  // (prestada a una máquina virtual)
            GpuParada p;
            p.nombre = "NVIDIA graphics card (" + id + ")";
            p.por_que = driver.empty() ? "its driver isn't loaded. Install NVIDIA's (or reinstall it, if the kernel was updated) and restart."
                      : driver == "nouveau" || driver == "nova" ? "it runs with the " + driver + " driver, and the AI needs NVIDIA's. Install it and restart."
                                                                : "neither CUDA nor Vulkan can see it. Check that «nvidia-smi» works; if not, restart or reinstall its driver.";
            r.push_back(p);
        }
#else
    (void) con_backends;
#endif
    return r;
}

// Las que casan con lo que se escribió («rtx», «both»…) entre las que ahora no van.
inline std::vector<const GpuParada *> elegir_paradas(const std::string & texto, const std::vector<GpuParada> & paradas) {
    std::vector<Gpu> v;
    for (const auto & p : paradas) {
        Gpu g;
        g.descripcion = p.nombre;
        g.fabricante = fabricante_de(p.nombre, "");
        g.integrada = p.integrada;
        v.push_back(g);
    }
    std::vector<const GpuParada *> r;
    const std::string t = recortar(texto);
    if (!t.empty() && std::all_of(t.begin(), t.end(), [](unsigned char c) { return std::isdigit(c); }) && t.size() < 3) return r;  // (los números son de las que se ven)
    for (const int i : elegir_gpus(t, v).cuales) r.push_back(&paradas[(size_t) i]);
    return r;
}

// Agrupa las vistas de cada tarjeta física y elige el mejor backend de cada una.  Devuelve todas las tarjetas
// (dedicadas primero) y, en `usar`, las que se van a usar.  Función pura: se puede probar sin hardware.
inline std::vector<Gpu> agrupar_gpus(const std::vector<Gpu> & crudas, const PreferenciasGpu & pref, std::vector<Gpu> & usar,
                                     EleccionGpu * eleccion = nullptr) {
    std::map<std::string, std::vector<Gpu>> fisicas;
    std::vector<std::string> orden;
    std::map<std::string, int> repetidas;  // "backend|desc" -> cuántas van (dos tarjetas iguales sin id PCI)
    for (const Gpu & g : crudas) {
        const std::string nd = desc_normalizada(g.descripcion);
        const int k = repetidas[g.backend + "|" + nd]++;
        const std::string clave = !g.id.empty() ? "pci:" + minus(g.id) : "desc:" + nd + "#" + std::to_string(k);
        if (!fisicas.count(clave)) orden.push_back(clave);
        fisicas[clave].push_back(g);
    }
    // Una vista sin id PCI puede ser la misma tarjeta que otra con id: se empareja por la descripción.
    for (auto it = orden.begin(); it != orden.end();) {
        if (!empieza(*it, "desc:")) { ++it; continue; }
        const Gpu g0 = fisicas[*it].front();
        bool unida = false;
        for (const auto & otra : orden) {
            if (otra == *it || !empieza(otra, "pci:")) continue;
            auto & v = fisicas[otra];
            const bool mismo_backend = std::any_of(v.begin(), v.end(), [&](const Gpu & x) { return x.backend == g0.backend; });
            if (!mismo_backend && desc_normalizada(v.front().descripcion) == desc_normalizada(g0.descripcion)) {
                v.insert(v.end(), fisicas[*it].begin(), fisicas[*it].end());
                unida = true;
                break;
            }
        }
        if (unida) { fisicas.erase(*it); it = orden.erase(it); }
        else ++it;
    }
    std::vector<Gpu> elegidas;
    for (const auto & clave : orden) {
        auto v = fisicas[clave];
        std::stable_sort(v.begin(), v.end(), [&](const Gpu & a, const Gpu & b) {
            return prioridad_backend(a.fabricante, a.backend, pref.backends) < prioridad_backend(b.fabricante, b.backend, pref.backends);
        });
        Gpu g = v.front();
        for (const Gpu & x : v) g.nombres.insert({x.backend, x.nombre});
        for (size_t i = 1; i < v.size(); ++i)
            if (v[i].backend != g.backend &&
                std::find(g.otros_backends.begin(), g.otros_backends.end(), v[i].backend) == g.otros_backends.end())
                g.otros_backends.push_back(v[i].backend);
        elegidas.push_back(g);
    }
    // Las dedicadas primero (son las que más rinden), y dentro de ellas las de más memoria.
    std::stable_sort(elegidas.begin(), elegidas.end(), [](const Gpu & a, const Gpu & b) {
        if (a.integrada != b.integrada) return !a.integrada;
        return a.total > b.total;
    });
    for (size_t i = 0; i < elegidas.size(); ++i) elegidas[i].n = (int) i;
    const EleccionGpu q = elegir_gpus(pref.elegir, elegidas);
    if (eleccion) *eleccion = q;
    // Si hay una dedicada, la integrada sobra (comparte la RAM y frenaría el reparto), salvo que la elija el usuario.
    usar.clear();
    const bool a_mano = q.modo == EleccionGpu::ESTAS && !q.cuales.empty();
    const bool hay_dedicada = std::any_of(elegidas.begin(), elegidas.end(), [](const Gpu & g) { return !g.integrada; });
    for (size_t i = 0; i < elegidas.size(); ++i) {
        if (pref.sin_gpu || q.modo == EleccionGpu::NINGUNA) break;
        if (a_mano ? std::find(q.cuales.begin(), q.cuales.end(), (int) i) == q.cuales.end() : hay_dedicada && elegidas[i].integrada) continue;
        usar.push_back(elegidas[i]);
    }
    return elegidas;
}

// Necesita ggml_backend_load_all() antes (lo hace main()).
inline Equipo detectar_equipo(const PreferenciasGpu & pref = {}) {
    Equipo e;
    leer_ram(e.ram_total, e.ram_libre);
    leer_cpu(e);
    for (size_t i = 0; i < ggml_backend_reg_count(); ++i) e.backends.push_back(ggml_backend_reg_name(ggml_backend_reg_get(i)));
    std::vector<Gpu> crudas;
    for (size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        ggml_backend_dev_t d = ggml_backend_dev_get(i);
        const auto t = ggml_backend_dev_type(d);
        if (t != GGML_BACKEND_DEVICE_TYPE_GPU && t != GGML_BACKEND_DEVICE_TYPE_IGPU) continue;
        Gpu g;
        g.dev = d;
        g.nombre = ggml_backend_dev_name(d);
        g.descripcion = ggml_backend_dev_description(d);
        g.backend = ggml_backend_reg_name(ggml_backend_dev_backend_reg(d));
        if (g.backend == "RPC") continue;
        g.integrada = t == GGML_BACKEND_DEVICE_TYPE_IGPU;
        ggml_backend_dev_props props{};
        ggml_backend_dev_get_props(d, &props);
        if (props.device_id) g.id = props.device_id;
        size_t libre = 0, total = 0;
        ggml_backend_dev_memory(d, &libre, &total);
        g.libre = libre;
        g.total = total;
        g.fabricante = fabricante_de(g.descripcion, g.backend);
        rellenar_ficha(g);
        crudas.push_back(g);
    }
    // (solo pruebas: gráficas de mentira, «nombre|backend|GB|integrada|pci|uuid;…»)
    if (const std::string falsas = entorno("CECE_PRUEBA_GPUS"); !falsas.empty()) {
        crudas.clear();
        for (const std::string & x : partir(falsas, ';')) {
            const auto c = partir(x, '|');
            if (c.size() < 4) continue;
            Gpu g;
            g.descripcion = c[0];
            g.backend = c[1];
            g.nombre = c[1] + std::to_string(std::count_if(crudas.begin(), crudas.end(), [&](const Gpu & y) { return y.backend == c[1]; }));
            g.libre = g.total = (uint64_t) (std::atof(c[2].c_str()) * 1e9);
            g.integrada = c[3] == "1";
            if (c.size() > 4) g.id = c[4];
            if (c.size() > 5) g.uuid = c[5];
            g.fabricante = fabricante_de(g.descripcion, g.backend);
            rellenar_ficha(g);
            crudas.push_back(g);
        }
    }
    EleccionGpu q;
    e.vistas = agrupar_gpus(crudas, pref, e.gpus, &q);
    e.gpus_a_mano = !pref.sin_gpu && (q.modo == EleccionGpu::NINGUNA || (q.modo == EleccionGpu::ESTAS && !q.cuales.empty()));
    if (!pref.sin_gpu) e.gpus_que_faltan = q.faltan;
    e.gpus_todas = minus(recortar(pref.elegir)) == "all";
    e.paradas = gpus_paradas(e.vistas, ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU) != nullptr || e.backends.size() > 1);
#if defined(__APPLE__) && (defined(__aarch64__) || defined(__arm64__))
    e.memoria_unificada = true;
#endif
    if (!e.gpus.empty() && std::all_of(e.gpus.begin(), e.gpus.end(), [](const Gpu & g) { return g.integrada; }))
        e.memoria_unificada = true;
    return e;
}

// 🪪 Qué tarjeta es cada una para los programas que no usan ggml: su uuid (Magnitude: el mismo con CUDA y con Vulkan) y su
// número en Vulkan (el motor propio), que no tiene por qué ser el de la lista.  Se casan por la ranura PCI y, si no la dicen,
// por el nombre.  Abre Vulkan un momento: solo se hace si hace falta.
inline void identificar_gpus(Equipo & e) {
    if (e.identificadas) return;
    e.identificadas = true;
    if (e.vistas.empty()) return;
    const std::vector<nucleo::InfoGpu> vk = nucleo::listar_gpus_vulkan();
    std::vector<bool> usada(vk.size(), false);
    const auto poner = [&](Gpu & g, size_t k) { g.vulkan = vk[k].indice; g.uuid = vk[k].uuid; usada[k] = true; };
    for (Gpu & g : e.vistas)
        for (size_t k = 0; k < vk.size() && g.vulkan < 0; ++k)
            if (!usada[k] && !g.id.empty() && minus(g.id) == minus(vk[k].pci)) poner(g, k);
    for (Gpu & g : e.vistas)
        for (size_t k = 0; k < vk.size() && g.vulkan < 0; ++k)
            if (!usada[k] && (g.id.empty() || vk[k].pci.empty()) && desc_normalizada(g.descripcion) == desc_normalizada(vk[k].nombre)) poner(g, k);
    for (Gpu & g : e.gpus)
        for (const Gpu & v : e.vistas)
            if (v.n == g.n) { g.vulkan = v.vulkan; g.uuid = v.uuid; }
}

// ------------------------------------------------------------------ medidas: RAM y enlace RAM→GPU
// La memoria libre de ahora mismo (la RAM y cada gráfica); lo demás del equipo no cambia.
inline void refrescar_memoria(Equipo & e) {
    const uint64_t antes = e.ram_libre;
    leer_ram(e.ram_total, e.ram_libre);
    if (e.ram_libre == 0) e.ram_libre = antes;
    for (auto * lista : {&e.gpus, &e.vistas})
        for (Gpu & g : *lista) {
            size_t libre = 0, total = 0;
            if (g.dev) ggml_backend_dev_memory(g.dev, &libre, &total);
            if (total > 0) g.libre = std::min<uint64_t>(libre, g.total > 0 ? g.total : total);
        }
}

inline double medir_ram(int hilos, uint64_t ram_libre) {
    const size_t bytes = (size_t) std::clamp<uint64_t>(ram_libre / 16, 128ull << 20, 1ull << 30);
    const size_t n = bytes / sizeof(uint64_t);
    std::vector<uint64_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = i;  // toca todas las páginas
    hilos = std::clamp(hilos, 1, 32);
    double mejor = 0;
    for (int ronda = 0; ronda < 3; ++ronda) {
        std::vector<std::thread> th;
        std::vector<uint64_t> sumas((size_t) hilos, 0);
        const auto t0 = std::chrono::steady_clock::now();
        for (int h = 0; h < hilos; ++h)
            th.emplace_back([&, h] {
                const size_t a = n * (size_t) h / (size_t) hilos, b = n * (size_t) (h + 1) / (size_t) hilos;
                uint64_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
                size_t i = a;
                for (; i + 4 <= b; i += 4) { s0 += v[i]; s1 += v[i + 1]; s2 += v[i + 2]; s3 += v[i + 3]; }
                for (; i < b; ++i) s0 += v[i];
                sumas[(size_t) h] = s0 + s1 + s2 + s3;
            });
        for (auto & t : th) t.join();
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        volatile uint64_t total = 0;
        for (auto x : sumas) total = total + x;
        if (s > 0) mejor = std::max(mejor, (double) bytes / s / 1e9);
    }
    return mejor;
}

// Copia memoria normal (como los expertos mapeados) a la GPU y cronometra.
inline double medir_enlace(ggml_backend_dev_t dev) {
    const size_t bytes = 256ull << 20;
    ggml_init_params ip{ggml_tensor_overhead() * 2, nullptr, true};
    ggml_context * ctx = ggml_init(ip);
    if (ctx == nullptr) return 0;
    ggml_tensor * t = ggml_new_tensor_1d(ctx, GGML_TYPE_I8, (int64_t) bytes);
    ggml_backend_buffer_t buf = ggml_backend_alloc_ctx_tensors_from_buft(ctx, ggml_backend_dev_buffer_type(dev));
    if (buf == nullptr) { ggml_free(ctx); return 0; }
    std::vector<uint8_t> host(bytes, 1);
    ggml_backend_tensor_set(t, host.data(), 0, bytes);  // calentamiento
    double mejor = 0;
    for (int i = 0; i < 3; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        ggml_backend_tensor_set(t, host.data(), 0, bytes);
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (s > 0) mejor = std::max(mejor, (double) bytes / s / 1e9);
    }
    ggml_backend_buffer_free(buf);
    ggml_free(ctx);
    return mejor;
}

// Copia las medidas de las GPUs usadas a la lista de todas las vistas.
inline void sincronizar_vistas(Equipo & e) {
    for (auto & v : e.vistas)
        for (const auto & g : e.gpus)
            if (v.n == g.n) v.enlace = g.enlace;
}

inline std::string firma_equipo(const Equipo & e) {
    std::string f = e.cpu + "|" + std::to_string(e.ram_total >> 30);
    for (const auto & g : e.gpus) f += "|" + g.backend + ":" + g.descripcion;
    return f;
}

// Mide una vez y lo guarda en equipo.json; vuelve a medir si cambia el equipo o con `forzar`.
inline void medir_equipo(Equipo & e, bool forzar, bool decir) {
    const fs::path archivo = carpeta_datos() / "equipo.json";
    const std::string firma = firma_equipo(e);
    std::string txt;
    if (!forzar && leer_archivo(archivo, txt)) {
        // formato mínimo: firma\nram_gbs\n<descripcion>\t<enlace>\n...
        std::istringstream ss(txt);
        std::string f, linea;
        std::getline(ss, f);
        if (f == firma) {
            std::getline(ss, linea);
            e.ram_gbs = std::atof(linea.c_str());
            while (std::getline(ss, linea)) {
                const size_t tab = linea.rfind('\t');
                if (tab == std::string::npos) continue;
                for (auto & g : e.gpus)
                    if (g.backend + ":" + g.descripcion == linea.substr(0, tab)) g.enlace = std::atof(linea.c_str() + tab + 1);
            }
            sincronizar_vistas(e);
            return;
        }
    }
    if (decir) std::printf("%s⏱️  Measuring the RAM and the GPU link (only the first time)…%s\n", TENUE, RESET);
    e.ram_gbs = medir_ram(e.nucleos, e.ram_libre);
    std::string out = firma + "\n" + fmt("%.2f", e.ram_gbs) + "\n";
    for (auto & g : e.gpus) {
        if (!g.integrada && g.dev) g.enlace = medir_enlace(g.dev);
        out += g.backend + ":" + g.descripcion + "\t" + fmt("%.2f", g.enlace) + "\n";
    }
    escribir_archivo(archivo, out);
    sincronizar_vistas(e);
}

}  // namespace cece
