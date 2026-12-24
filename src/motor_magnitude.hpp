// motor_magnitude.hpp - 🌋 Magnitude (github.com/magnitudedev/magnitude, Apache 2.0) como motor.
//
// Magnitude reparte el modelo entre la gráfica, la RAM y el SSD: los expertos más usados en la VRAM, los siguientes en la
// RAM y el resto en el SSD, y adivina y trae antes de tiempo los que van a hacer falta.  Afina sus núcleos para tu chip la
// primera vez que abre cada modelo y usa la gráfica con CUDA (sin el CUDA Toolkit), Vulkan o Metal.  La tabla Engram de
// los modelos que la traen (Qwen4, DeepSeek V4.1) se queda en el SSD y se lee como un diccionario: solo las filas de los
// n-gramas de cada token.
//
// Va en su propio programa (cece-magnitude: su `magnitude-engine`, compilado del código de GitHub por el instalador).
// Se arranca en 127.0.0.1 con un puerto libre y se le habla con la API de OpenAI, como a ik_llama.cpp.
#pragma once

#include "motor_ik.hpp"

#include <regex>
#include <set>
#include <string>
#include <vector>

namespace cece {

inline fs::path ruta_magnitude() {
    if (const std::string e = entorno("CECE_MAGNITUDE"); !e.empty()) return ruta(e);
#if defined(_WIN32)
    return carpeta_del_programa() / "cece-magnitude.exe";
#else
    return carpeta_del_programa() / "cece-magnitude";
#endif
}

inline bool magnitude_disponible(std::string * por_que = nullptr) {
    std::error_code ec;
    if (fs::exists(ruta_magnitude(), ec)) return true;
    if (por_que)
        *por_que = "cece-magnitude isn't next to the program: run the installer again (it builds it from the code on "
                   "GitHub with Rust; if that fails, ik_llama.cpp takes over)";
    return false;
}

// Las arquitecturas (general.architecture) que Magnitude sabe ejecutar (sus familias registradas).
inline bool magnitude_sabe(const std::string & arch) {
    static const std::set<std::string> kArqs = {"qwen35", "qwen35moe", "qwen4exp", "llama", "nemotron_h_moe", "lfm2", "lfm2moe",
                                                "gemma4", "muse-glimmer", "deepseek41", "glm5-next", "inkling2", "inkling2_loop", "ergo"};
    return kArqs.count(arch) > 0;
}

inline const Proveedor & proveedor_magnitude() {
    static const Proveedor p{"magnitude", "Magnitude", FormaApi::OpenAI, "http://127.0.0.1", "", "", "", "local", 131072, 262144};
    return p;
}

struct OpcionesMagnitude {
    bool vision = true;        // con su proyector (mmproj), si lo tiene
    bool vision_obligada = false;  // no quitarla aunque falte memoria (hay una imagen que mirar)
    bool especulativa = true;  // MTP del modelo o un borrador DFlash de su carpeta (Magnitude elige: --method auto)
    bool gpu = true;           // --device auto; si no, la CPU
    int espera_s = 3600;       // la primera vez afina los núcleos para tu chip: puede tardar
};

inline constexpr const char * kMagnitudeVersion = "e441222";  // (0.3.51: el commit de CMakeLists.txt)

class MotorMagnitude : public MotorLocal {
  public:
    // ¿Ya se vio que esta versión no puede con este modelo?  Por qué, o vacío.
    static std::string no_puede(const InfoModelo & m) { return recordar(m, "magnitude", kMagnitudeVersion, "modelo"); }
    // 🧱 Solo los expertos se pueden quedar fuera de la gráfica: lo demás tiene que caber en ella.  Un modelo denso más grande que
    // la gráfica no arranca por muchos intentos que se hagan (y cada uno tarda).  Por qué no cabe, o vacío.
    static std::string no_cabe(const InfoModelo & m, const Equipo & e) {
        const char * prueba = std::getenv("CECE_PRUEBA_GPU");  // (> 1: los MB de una gráfica de mentira)
        const uint64_t vram = prueba && std::atoll(prueba) > 1 ? (uint64_t) std::atoll(prueba) * 1000000 : e.gpus.empty() ? 0 : e.vram_libre();
        if (vram == 0 || (double) m.bytes_densos() + (double) std::min<uint64_t>(400000000, vram / 20) <= (double) vram) return "";
        return "Magnitude needs " + gb(m.bytes_densos()) + " of this model inside the graphics card, and there are " + gb(vram) + " free";
    }

    bool cargar(const InfoModelo & m, const Plan & p, const Equipo & e, std::string & err, const OpcionesMagnitude & o = {}) {
        if (!magnitude_disponible(&err)) return false;
        muestreo_de_familia(muestreo, m.arch);  // 🔁 (Qwen: presence_penalty 1.5 contra los bucles)
        ctx_ = std::max<uint32_t>(2048, p.cp.n_ctx > 0 ? p.cp.n_ctx : 8192);
        registro_ = carpeta_datos() / "registros" / "magnitude.log";
        const fs::path cache = carpeta_datos() / "magnitude";  // núcleos afinados para este equipo (se reutilizan)
        std::error_code ec;
        fs::create_directories(cache, ec);
        fs::path dflash = o.especulativa ? borrador::instalado(m) : fs::path();  // ⚡ el DFlash-2 de este modelo, si lo tiene
        if (!dflash.empty() && recordar(m, "magnitude", kMagnitudeVersion, "borrador") == ruta_txt(dflash.filename())) dflash.clear();  // (ya se vio que no puede con él)
        const bool hay_gpu = o.gpu && (!e.gpus.empty() || std::getenv("CECE_PRUEBA_GPU"));
        esfuerzos_ = m.esfuerzos;
        // 🪜 De más a menos hasta que quepa: con todo; sin la visión (su proyector ocupa memoria); sin especulativa; con
        // menos contexto.  Con la gráfica solo necesita en la memoria lo que no son expertos: los demás los trae del SSD.  Con la
        // CPU necesita el modelo entero en la RAM: si no cabe, ni se intenta.
        struct Intento { bool gpu, vision, esp; uint32_t ctx; };
        const bool hay_vision = o.vision && !m.mmproj.empty() && recordar(m, "magnitude", kMagnitudeVersion, "vision").empty(), hay_esp = o.especulativa && (!dflash.empty() || m.capas_mtp > 0);
        const uint64_t pesos = m.bytes_total - m.bytes_tablas;
        const bool cabe_en_ram = e.ram_libre == 0 || (double) pesos * 1.05 + 1.0e9 <= (double) e.ram_libre;
        const uint32_t ctx_pedido = ctx_;
        const std::string no_en_gpu = hay_gpu ? no_cabe(m, e) : std::string();
        const bool cabe_en_gpu = no_en_gpu.empty();
        std::vector<Intento> intentos;
        const auto anadir = [&](Intento x) {
            for (const auto & y : intentos)
                if (y.gpu == x.gpu && y.vision == x.vision && y.esp == x.esp && y.ctx == x.ctx) return;
            intentos.push_back(x);
        };
        if (hay_gpu && cabe_en_gpu) {
            anadir({true, hay_vision, hay_esp, ctx_pedido});
            const bool ver = hay_vision && o.vision_obligada;
            anadir({true, ver, hay_esp, ctx_pedido});
            anadir({true, ver, false, ctx_pedido});
            for (const uint32_t c : {32768u, 8192u})  // (por debajo ya no ahorra casi nada)
                if (ctx_pedido > c) anadir({true, ver, false, c});
            anadir({true, false, false, ctx_pedido});  // (mejor sin ver que sin abrirse)
            if (ctx_pedido > 8192) anadir({true, false, false, 8192});
        }
        if (cabe_en_ram) {
            if (!hay_gpu || !cabe_en_gpu) anadir({false, hay_vision, hay_esp, ctx_pedido});
            anadir({false, hay_vision && o.vision_obligada, false, ctx_pedido});
        }
        if (intentos.empty()) {
            err = !cabe_en_gpu ? no_en_gpu
                          : "without a graphics card Magnitude needs the whole model in RAM: " + gb(pesos) + ", and there are " + gb(e.ram_libre) + " free";
            return false;
        }
        // 📝 Lo que funcionó la otra vez va primero, y lo que no cupo no se repite (cada intento tarda), salvo que ahora haya
        // bastante más memoria libre.
        const fs::path nota = carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + ".magnitude.json");
        const uint64_t libre = e.ram_libre + (e.memoria_unificada ? 0 : e.vram_libre());
        size_t primero = 0;
        if (std::string t; leer_archivo(nota, t)) try {
            const auto j = nlohmann::json::parse(t);
            const uint64_t antes = j.value("libre", (uint64_t) 0), faltaba = j.value("falta", (uint64_t) 0);
            if (j.value("version", std::string()) == kMagnitudeVersion && j.value("ctx_pedido", 0u) == ctx_pedido && j.value("borrador", std::string()) == ruta_txt(dflash.filename()) && j.value("vision_pedida", false) == hay_vision && j.value("obligada", false) == o.vision_obligada && j.value("gpu", false) == hay_gpu) {
                if (faltaba > 0 && libre < antes + faltaba) {
                    err = "it needs " + gb(faltaba) + " more of free memory (close other programs to use Magnitude with this model)";
                    return false;
                }
                if (faltaba == 0 && libre < antes + 700000000ull)
                    for (size_t i = 0; i < intentos.size(); ++i)
                        if (intentos[i].gpu == hay_gpu && intentos[i].vision == j.value("vision", false) && intentos[i].esp == j.value("esp", false) &&
                            intentos[i].ctx == j.value("ctx", 0u)) primero = i;
            }
        } catch (...) {}
        const auto apuntar = [&](uint64_t falta) {
            fs::create_directories(nota.parent_path(), ec);
            escribir_archivo(nota, nlohmann::json({{"version", kMagnitudeVersion}, {"gpu", hay_gpu}, {"vision_pedida", hay_vision}, {"obligada", o.vision_obligada}, {"ctx_pedido", ctx_pedido}, {"libre", libre},
                                                   {"borrador", ruta_txt(dflash.filename())}, {"falta", falta}, {"vision", vision_}, {"esp", !espec_.empty()}, {"ctx", ctx_}}).dump());
        };
        bool vision_rara = false;  // (no la entiende: no es que falte memoria)
        for (size_t intento = primero; intento < intentos.size(); ++intento) {
            const bool con_gpu = intentos[intento].gpu, con_esp = intentos[intento].esp;
            ctx_ = intentos[intento].ctx;
            std::vector<std::string> args = {"--host", "127.0.0.1", "--port", "0", "--served-model", "local", "--context-tokens",
                                             std::to_string(ctx_), "--cache-dir", ruta_txt(cache), "--device", con_gpu ? "auto" : "cpu",
                                             // Sus trazas van a un recolector local (127.0.0.1:27686) que aquí no hay: cada una
                                             // sería un intento de conexión (en Windows, ~2 s).  Una dirección no válida las apaga.
                                             "--telemetry", "off (no traces)"};
            for (const auto & f : m.archivos) { args.push_back("--model"); args.push_back(ruta_txt(f)); }  // (todas las partes)
            vision_ = intentos[intento].vision;
            if (vision_) { args.push_back("--projector"); args.push_back(ruta_txt(m.mmproj)); }
            else args.push_back("--no-projector");
            espec_.clear();
            if (con_esp && !dflash.empty()) {
                args.insert(args.end(), {"--draft", ruta_txt(dflash), "--method", "auto"});
                espec_ = borrador::leer(dflash).v2 ? "DFlash-2" : "DFlash";
            } else if (con_esp && m.capas_mtp > 0) {
                args.insert(args.end(), {"--method", "auto"});
                espec_ = "the model's MTP";
            } else {
                args.insert(args.end(), {"--method", "plain"});
            }
            std::printf("%s   🌋 Magnitude loading the model%s%s%s%s…%s\n", TENUE, con_gpu ? " (GPU + RAM + SSD)" : " (CPU + SSD)",
                        espec_.empty() ? "" : (" · speculative " + espec_).c_str(), vision_ ? " · 👁 vision" : "",
                        m.engram ? " · 📖 Engram on the SSD" : "", RESET);
            std::printf("%s      (the first time, and after an update, it compiles itself for your computer: up to 20 minutes)%s\n", TENUE, RESET);
            std::fflush(stdout);
            fase_ = std::string("🌋 Magnitude") + (con_gpu ? "" : " (CPU)");
            const int r = arrancar(ruta_magnitude(), args, 3, o.espera_s, err);
            if (r == 1) {
                gpu_ = con_gpu;
                apuntar(0);
                break;
            }
            if (r == -4) return false;
            if (r == -2) { parar(); err = "loading interrupted"; return false; }
            uint64_t falta = 0;
            const std::string por_que = motivo(cola_registro(registro_, 1), falta);
            parar();
            fs::copy_file(registro_, carpeta_datos() / "registros" / fmt("magnitude-%d.log", (int) intento + 1),
                          fs::copy_options::overwrite_existing, ec);  // (el siguiente intento lo pisa)
            const std::string pq = minus(cola_registro(registro_, 6, false, 20000));
            if (con_esp && falta == 0 && !dflash.empty() && r != -3 && (contiene(pq, "draft") || contiene(pq, "dflash"))) {
                std::printf("%s   ⚠ Magnitude can't use this drafter (%s): trying %s%s\n", AMARILLO, cortar(por_que, 200).c_str(),
                            m.capas_mtp > 0 ? "the model's MTP head" : "without it", RESET);
                apuntar_no(m, "magnitude", kMagnitudeVersion, "borrador", ruta_txt(dflash.filename()));
                dflash.clear();
                for (auto & x : intentos) x.esp = x.esp && m.capas_mtp > 0;
                --intento;
                continue;
            }
            // 👁 Lo que no entiende es la visión del modelo: se abre sin ella.
            if (vision_ && falta == 0 && r == -1 && (contiene(pq, "projector") || contiene(pq, "mmproj") || contiene(pq, "clip.") ||
                                                     contiene(pq, "weight \"v.") || contiene(pq, "weight \"mm."))) {
                std::printf("%s   👁 Magnitude can't use this model's vision (%s): opening it without vision%s\n", AMARILLO, cortar(por_que, 160).c_str(), RESET);
                apuntar_no(m, "magnitude", kMagnitudeVersion, "vision", cortar(por_que, 200));
                for (auto & x : intentos) x.vision = false;
                vision_rara = true;
                --intento;
                continue;
            }
            // Lo que dice de los pesos o los datos del modelo es igual con la gráfica que con la CPU.
            const bool no_lo_lee = falta == 0 && (contiene(pq, "architecture") || contiene(pq, "is not \"") || contiene(pq, "unsupported") ||
                                                  contiene(pq, "not a gguf") || contiene(pq, "magic") || contiene(pq, "weight \"") ||
                                                  contiene(pq, "weight roles") || contiene(pq, "metadata") ||
                                                  contiene(pq, "outside the admitted") || contiene(pq, "must be "));
            if (no_lo_lee && r == -1) apuntar_no(m, "magnitude", kMagnitudeVersion, "modelo", cortar(por_que, 200));
            // Si es por memoria, directo al primer paso que puede ahorrar lo que falta (cada intento tarda unos segundos).
            size_t sig = intento + 1;
            if (falta > 0 && con_gpu && vision_ && sig + 1 < intentos.size() && !intentos[sig].vision && intentos[sig].esp && intentos[sig + 1].gpu) {
                std::error_code ec2;
                if (falta > (uint64_t) fs::file_size(m.mmproj, ec2) * 3 / 2) ++sig;
            }
            // Y si no es por memoria, quitar cosas de una en una no ayuda: lo más simple con la gráfica y, si no, la CPU.
            if (falta == 0 && con_gpu)
                while (sig < intentos.size() && intentos[sig].gpu && (intentos[sig].esp || intentos[sig].ctx != ctx_)) ++sig;
            while (vision_rara && sig < intentos.size() && intentos[sig].gpu == con_gpu && intentos[sig].esp == con_esp && intentos[sig].ctx == ctx_) ++sig;  // (sería repetir)
            if (sig >= intentos.size() || r == -3 || no_lo_lee) {
                if (falta > 0) apuntar(falta);
                err = "Magnitude couldn't load the model" + (por_que.empty() ? std::string() : ": " + por_que) + " (log: " + ruta_txt(registro_) + ")";
                return false;
            }
            const Intento & x = intentos[sig];
            std::printf("%s   ⚠ Magnitude didn't start like that (%s): trying %s%s\n", AMARILLO, cortar(por_que, 200).c_str(),
                        !x.gpu ? "with the CPU only" : x.ctx < ctx_ ? "with a shorter context" : !x.esp && con_esp ? "without speculative decoding or vision"
                                                                                               : "without vision", RESET);
            intento = sig - 1;
        }
        if (hay_vision && !vision_ && gpu_ && !vision_rara)
            std::printf("%s   👁 Without vision this time: there isn't enough free memory for it.%s\n", TENUE, RESET);
        conectar(proveedor_magnitude());
        desc_ = "Magnitude (reads and writes) · " + m.arch + " · " + m.tipo_principal + " · context " + std::to_string(ctx_) +
                (gpu_ ? " · GPU + RAM + SSD" : " · CPU + SSD") + (espec_.empty() ? "" : " · speculative " + espec_) +
                (vision_ ? " · 👁 sees images" : "") + (m.engram ? " · 📖 Engram on the SSD" : "");
        return true;
    }

  private:
    // Su última línea dice qué pasó.  Si es de memoria, en GB y con palabras.
    // ⏳ Por dónde va (lo escribe en su registro): la primera vez compila más de cien programas para la gráfica y puede tardar
    // 18 minutos (medido en un portátil); sin decirlo, parece colgado.
    std::string paso() const override {
        std::string t;
        if (!leer_archivo(registro_, t)) return "";
        const std::string p = "magnitude-engine: load ";
        const size_t i = t.rfind(p);
        if (i == std::string::npos) return "";
        const std::string l = t.substr(i + p.size(), 24);
        if (empieza(l, "Preparing")) return "deciding what goes in the GPU, the RAM and the SSD";
        if (empieza(l, "Compiling")) return "compiling itself for your computer (only the first time: up to 20 minutes)";
        if (empieza(l, "Tuning")) return "looking for the fastest settings (only the first time)";
        if (empieza(l, "ImportingWeights")) return "reading the model";
        if (empieza(l, "Finalizing")) return "almost ready";
        return "opening its programs";
    }

    static std::string motivo(std::string l, uint64_t & falta) {
        if (const std::string p = "magnitude-engine: "; l.rfind(p, 0) == 0) l = l.substr(p.size());
        std::smatch x;
        if (std::regex_search(l, x, std::regex("([0-9]{4,18}) bytes are required but ([0-9]{1,18}) are available"))) {
            const uint64_t pide = std::stoull(x[1]), hay = std::stoull(x[2]);
            falta = pide > hay ? pide - hay : 0;
            return "it needs " + gb(std::stoull(x[1])) + " of memory and there are " + gb(std::stoull(x[2])) + " free";
        }
        return l;
    }
    bool gpu_ = false;
};

}  // namespace cece
