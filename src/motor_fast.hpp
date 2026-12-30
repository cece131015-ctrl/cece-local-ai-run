// motor_fast.hpp - 🏁 Cece Gigant Model Fast Motor: la forma rápida de trabajar de Cece Gigant Model Motor (de quién es el motor:
// nucleo/AVISOS.md).  Va dentro del mismo programa («cece-gigant fast …»; lo mete cmake/magnitude.cmake).
//
// Es para un modelo MoE que cabe en la gráfica y la RAM pero no en la gráfica sola.  Lo denso y la conversación van en la VRAM; el sitio que
// queda lo llena con los expertos que más se usan, y los demás los calcula la CPU desde la RAM.  Para ir más rápido, cuando dos
// expertos casi empatan se queda con el que ya está en la gráfica (los 5 primeros de 8 no se tocan): el texto puede cambiar un poco.
// Con «--precision strict» eso se apaga y salen los expertos exactos.  Lo que no cabe ni en la RAM va con Magnitude (motor_magnitude.hpp).
//
// ⚡ Va más rápido que el original (cmake/fast/): cada parte de un experto puede tener su formato (el suyo, si un modelo los mezcla, no
// pone ningún experto en la gráfica), Q2_K y Q3_K también van en la gráfica y con cuentas propias en la CPU (cece_cpu.rs, con AVX-512 si
// gana), y copia de lo ya escrito sin borrador (cece_copia.rs).  «cece-gigant fast --check --port 0 --model X» comprueba todo eso.
//
// Va en 127.0.0.1 y se le habla con la API de OpenAI, como a los demás.  Solo se usa su motor (con cmake/fast/cece.rs delante):
// nada de su aplicación ni de sus herramientas.
#pragma once

#include "motor_magnitude.hpp"
#include "velocidades.hpp"

#include <cpp-httplib/httplib.h>

#include <set>
#include <string>
#include <vector>

namespace cece {

inline constexpr const char * kNombreFast = "Cece Gigant Model Fast Motor";

// Lo suyo (el borrador y qué expertos se usan más).  Hasta la 6.9 la carpeta se llamaba de otra forma: se le cambia el nombre, que el
// borrador pesa 790 MB y no hay que bajarlo otra vez.
inline fs::path carpeta_fast() {
    static const fs::path c = [] {
        const fs::path nueva = carpeta_datos() / "fast";
        std::error_code ec;
        if (!fs::exists(nueva, ec))
            for (const auto & x : fs::directory_iterator(carpeta_datos(), ec))
                if (const std::string n = ruta_txt(x.path().filename()); x.is_directory(ec) && empieza(n, "local") && n.size() == 11 && fs::exists(x.path() / "turbo", ec)) {
                    fs::rename(x.path(), nueva, ec);
                    break;
                }
        return nueva;
    }();
    return c;
}

// ¿Este cece-gigant lo lleva dentro?  (Se le pregunta una vez y se apunta: es un programa grande, y abrirlo solo para eso era un segundo más de
// espera cada vez que se abría Cece.  Los de antes de la 6.8, y los de Mac y ARM, no.)
inline bool fast_disponible(std::string * por_que = nullptr) {
    if (!magnitude_disponible(por_que)) return false;
    static std::mutex mu;
    static std::map<std::string, bool> sabido;
    std::error_code ec;
    const fs::path exe = ruta_magnitude();
    const std::string clave = ruta_txt(exe) + "|" + std::to_string((unsigned long long) fs::file_size(exe, ec)) + "|" + std::to_string((long long) fs::last_write_time(exe, ec).time_since_epoch().count());
    std::lock_guard<std::mutex> l(mu);
    auto it = sabido.find(clave);
    const fs::path nota = carpeta_datos() / "tmp" / "cece-gigant.txt";
    if (std::string t; it == sabido.end() && leer_archivo(nota, t) && t == clave + "|si") it = sabido.emplace(clave, true).first;
    if (it == sabido.end()) {
        const fs::path f = carpeta_datos() / "registros" / "gigant-fast.log";
        std::string err, t;
        {
            ProcesoHijo p;
            const auto t0 = std::chrono::steady_clock::now();
            if (p.arrancar(exe, {"fast", "--version"}, f, err))
                while (p.vivo() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(20) && !hay_que_parar()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (hay_que_parar()) return false;
        (void) leer_archivo(f, t);
        it = sabido.emplace(clave, contiene(t, "cece-fast")).first;
        if (it->second) { fs::create_directories(nota.parent_path(), ec); (void) escribir_archivo(nota, clave + "|si"); }
    }
    if (!it->second && por_que) *por_que = "this copy of cece-gigant doesn't have it (only on Windows and Linux with x64): run the installer again";
    return it->second;
}

// Las arquitecturas que aquí se han comparado con llama.cpp (dan los mismos números).
inline bool fast_sabe(const InfoModelo & m) {
    static const std::set<std::string> kArqs = {"qwen4exp", "qwen35moe", "qwen3moe", "lfm2moe"};
    return m.es_moe() && kArqs.count(m.arch) > 0;
}

inline const Proveedor & proveedor_fast() {
    static const Proveedor p{"fast", kNombreFast, FormaApi::OpenAI, "http://127.0.0.1", "", "", "", "local", 131072, 262144};
    return p;
}

inline constexpr const char * kFastVersion = "9e79fe7-8";  // (el commit de CMakeLists.txt y cuántas veces ha cambiado lo que puede)

// ⚡ Su borrador («Turbo», un DFlash2 en safetensors): solo existe para Qwen4 35B A3B.  Se baja con «cece dflash MODELO».
namespace turbo {
inline constexpr const char * kRepo = "RadixArk/Qwen4-35B-A3B-Dflash2";
inline constexpr uint64_t kBytes = 790326352;
inline fs::path carpeta() { return carpeta_fast() / "turbo"; }
inline bool vale(const InfoModelo & m) { return m.arch == "qwen4exp" && m.capas >= 40 && m.capas <= 41 && m.expertos == 256; }
inline bool puesto() {
    std::error_code ec;
    return fs::exists(carpeta() / "config.json", ec) && fs::file_size(carpeta() / "model.safetensors", ec) == kBytes && !ec;
}
}  // namespace turbo

struct OpcionesFast {
    bool exacto = false;       // --precision strict: los expertos que tocan, estén donde estén
    bool especulativa = true;  // con su borrador, si está
    bool recordar = true;      // guarda en el disco lo que ya ha leído (ajuste «recordar-leido»)
    int espera_s = 1800;
};

class MotorFast : public MotorLocal {
  public:
    // ¿Ya se vio que con este modelo no va?  Por qué, o vacío.  (Solo cuenta en auto: si se pide a mano, se intenta.)
    static std::string no_puede(const InfoModelo & m, const Equipo & e) {
        for (const char * k : {"modelo", "grafica"})
            if (const std::string por = recordar(m, "fast", kFastVersion, k); !por.empty()) return por;
        const Gpu * g = grafica(e);
        const std::string antes = recordar(m, "fast", kFastVersion, "memoria");
        return g && !antes.empty() && g->libre < (uint64_t) std::atoll(antes.c_str()) + 300000000ull ? "last time it didn't fit in the graphics card" : "";
    }

    // 🧪 Las pruebas no tienen gráfica: con CECE_PRUEBA_FAST=1 va con la CPU.
    static bool de_prueba() { return !entorno("CECE_PRUEBA_FAST").empty(); }

    // La gráfica con la que iría: una dedicada (con varias dedicadas elegidas a mano, ninguna: no sabe repartirse).  La integrada no
    // quita: usa la misma RAM que el procesador, así que con «las dos» elegidas va igual de rápido con la dedicada sola.
    // 🔋 Con la dedicada apagada (un portátil sin el cargador), la integrada: escribe despacio, pero los demás motores, con un modelo
    // que tampoco cabe en la RAM, tardaban más de un minuto en contestar «hola».
    static const Gpu * grafica(const Equipo & e) {
        const Gpu * g = nullptr, * de_dentro = nullptr;
        int n = 0;
        for (const auto & x : e.gpus) {
            if (x.integrada) { if (!de_dentro) de_dentro = &x; continue; }
            ++n;
            if (!g || x.libre > g->libre) g = &x;
        }
        if (n == 0 && de_dentro && dedicada_apagada(e)) return de_dentro;
        return e.gpus_a_mano && n != 1 ? nullptr : g;
    }
    static bool dedicada_apagada(const Equipo & e) {
        return std::any_of(e.paradas.begin(), e.paradas.end(), [](const GpuParada & p) { return !p.integrada && p.avisar; });
    }
    static bool con_integrada(const Equipo & e) { const Gpu * g = grafica(e); return g && g->integrada; }
    static uint64_t minimo(const InfoModelo & m, uint32_t ctx) { return m.bytes_densos() + (uint64_t) m.kv_token * ctx / 2 + 900000000ull; }

    // ¿Por qué no, en este equipo?  Vacío: sí.
    static std::string no_aqui(const InfoModelo & m, const Equipo & e, uint32_t ctx) {
        if (de_prueba()) return "";
        const Gpu * g = grafica(e);
        if (!g) return e.gpus_a_mano ? "it only works with one dedicated graphics card" : "it needs a dedicated graphics card with Vulkan";
        // (la integrada usa la RAM: lo que quede libre, y un poco para los demás programas)
        if (g->integrada && e.ram_libre < minimo(m, ctx) + 700000000ull) return "it needs about " + gb(minimo(m, ctx) + 700000000ull) + " of free RAM, and there are " + gb(e.ram_libre);
        if (g->libre < minimo(m, ctx)) return "it needs about " + gb(minimo(m, ctx)) + " free in the graphics card, and there are " + gb(g->libre);
        return "";
    }

    bool cargar(const InfoModelo & m, const Plan & p, const Equipo & e, std::string & err, const OpcionesFast & o = {}) {
        if (!fast_disponible(&err)) return false;
        muestreo_de_familia(muestreo, m.arch);
        esfuerzos_ = m.esfuerzos;
        ctx_ = std::max<uint32_t>(2048, p.cp.n_ctx > 0 ? p.cp.n_ctx : 8192);
        registro_ = carpeta_datos() / "registros" / "gigant-fast.log";
        std::error_code ec;
        const fs::path usos = carpeta_fast() / ruta(ruta_txt(m.archivos.at(0).stem()) + ".usage");  // (qué expertos se usan más)
        fs::create_directories(usos.parent_path(), ec);
        std::vector<std::string> args = {"fast", "--model", ruta_txt(m.archivos.at(0)), "--port", "0", "--context", std::to_string(ctx_), "--usage", ruta_txt(usos)};
        const Gpu * g = grafica(e);
        if (de_prueba()) args.push_back("--cpu");
        else if (g && !g->descripcion.empty()) args.insert(args.end(), {"--device", g->descripcion});
        if (g && g->integrada && !de_prueba()) args.push_back("--any-card");
        if (o.exacto) args.push_back("--exact");
        if (o.recordar) args.insert(args.end(), {"--keep", ruta_txt(carpeta_fast() / "leido")});  // 📌 lo ya leído, en el disco: no se lee dos veces
        if (!o.especulativa) args.push_back("--no-copy");  // (✍ sin borrador escribe varias de golpe copiando de la conversación: cece_copia.rs)
        const bool con_turbo = o.especulativa && turbo::vale(m) && turbo::puesto();
        if (con_turbo) args.insert(args.end(), {"--draft", ruta_txt(turbo::carpeta())});
        fase_ = std::string("🏁 ") + kNombreFast;
        const int r = arrancar(ruta_magnitude(), args, 4, o.espera_s, err);  // (4: dónde va el puerto)
        if (r != 1) {
            const std::string por_que = cola_registro(registro_, 2, false, 300), pq = minus(por_que);
            parar();
            if (r == -4) return false;
            if (r == -2) { err = "loading interrupted"; return false; }
            if (!g || !g->integrada) {  // (lo que falle con la integrada no quita para la dedicada)
                for (const char * x : {"unsupported", "not supported", "n-gram table", "unexpected shape", "missing", "different formats", "not fully downloaded"})
                    if (contiene(pq, x)) { apuntar_no(m, "fast", kFastVersion, "modelo", cortar(por_que, 200)); break; }
                if (g && (contiene(pq, "memory") || contiene(pq, "allocat") || contiene(pq, "vram") || contiene(pq, "room")))
                    apuntar_no(m, "fast", kFastVersion, "memoria", std::to_string(g->libre));
                else if (contiene(pq, "can't use the graphics card")) apuntar_no(m, "fast", kFastVersion, "grafica", cortar(por_que, 200));
            }
            err = std::string(kNombreFast) + " couldn't load the model" + (por_que.empty() ? std::string() : ": " + por_que) + " (log: " + ruta_txt(registro_) + ")";
            return false;
        }
        std::string t;
        (void) leer_archivo(registro_, t);
        if (con_turbo && contiene(t, "[cece] turbo true")) espec_ = "Turbo (DFlash2)";
        conectar(proveedor_fast());
        if (!g || !g->integrada) medir_para(m);  // (la velocidad con la integrada no se apunta: es para elegir motor con la dedicada)
        desc_ = "🏁 " + std::string(kNombreFast) + " (reads and writes) · " + m.arch + " · " + m.tipo_principal + " · context " + std::to_string(ctx_) +
                (de_prueba() ? " · CPU" : " · GPU + RAM" + (g ? " · 🎮 " + nombre_gpu(*g) : std::string())) + (espec_.empty() ? "" : " · speculative " + espec_) +
                (o.exacto ? " · 🎯 exact experts" : "");
        return true;
    }

    // 🗑 Una charla borrada («*»: todas): que tampoco quede lo que guarda leído.
    void olvidar(const std::string & charla) {
        if (puerto_ <= 0) return;
        httplib::Client c("127.0.0.1", puerto_);
        c.set_connection_timeout(2);
        c.set_read_timeout(5);
        (void) c.Post("/forget", nlohmann::json({{"chat", charla}}).dump(), "application/json");
    }
};

}  // namespace cece
