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
    bool especulativa = true;  // MTP del modelo o un borrador DFlash de su carpeta (Magnitude elige: --method auto)
    bool gpu = true;           // --device auto; si no, la CPU
    int espera_s = 3600;       // la primera vez afina los núcleos para tu chip: puede tardar
};

class MotorMagnitude : public MotorLocal {
  public:
    bool cargar(const InfoModelo & m, const Plan & p, const Equipo & e, std::string & err, const OpcionesMagnitude & o = {}) {
        if (!magnitude_disponible(&err)) return false;
        muestreo_de_familia(muestreo, m.arch);  // 🔁 (Qwen: presence_penalty 1.5 contra los bucles)
        ctx_ = std::max<uint32_t>(2048, p.cp.n_ctx > 0 ? p.cp.n_ctx : 8192);
        registro_ = carpeta_datos() / "registros" / "magnitude.log";
        const fs::path cache = carpeta_datos() / "magnitude";  // núcleos afinados para este equipo (se reutilizan)
        std::error_code ec;
        fs::create_directories(cache, ec);
        const fs::path dflash = o.especulativa ? buscar_dflash(m) : fs::path();
        const bool hay_gpu = o.gpu && !e.gpus.empty();
        // Dos intentos: con la gráfica (y todo lo demás); solo la CPU, sin especulativa ni visión.
        for (int intento = 0; intento < 2; ++intento) {
            const bool con_gpu = hay_gpu && intento == 0, con_esp = o.especulativa && intento == 0;
            std::vector<std::string> args = {"--host", "127.0.0.1", "--port", "0", "--served-model", "local", "--context-tokens",
                                             std::to_string(ctx_), "--cache-dir", ruta_txt(cache), "--device", con_gpu ? "auto" : "cpu",
                                             // Sus trazas van a un recolector local (127.0.0.1:27686) que aquí no hay: cada una
                                             // sería un intento de conexión (en Windows, ~2 s).  Una dirección no válida las apaga.
                                             "--telemetry", "off (no traces)"};
            for (const auto & f : m.archivos) { args.push_back("--model"); args.push_back(ruta_txt(f)); }  // (todas las partes)
            vision_ = o.vision && !m.mmproj.empty() && intento == 0;
            if (vision_) { args.push_back("--projector"); args.push_back(ruta_txt(m.mmproj)); }
            else args.push_back("--no-projector");
            espec_.clear();
            if (con_esp && !dflash.empty()) {
                args.insert(args.end(), {"--draft", ruta_txt(dflash), "--method", "auto"});
                espec_ = "DFlash (" + ruta_txt(dflash.filename()) + ")";
            } else if (con_esp && m.capas_mtp > 0) {
                args.insert(args.end(), {"--method", "auto"});
                espec_ = "the model's MTP";
            } else {
                args.insert(args.end(), {"--method", con_esp ? "auto" : "plain"});
            }
            std::printf("%s   🌋 Magnitude loading the model%s%s%s%s…%s\n", TENUE, con_gpu ? " (GPU + RAM + SSD)" : " (CPU + SSD)",
                        espec_.empty() ? "" : (" · speculative " + espec_).c_str(), vision_ ? " · 👁 vision" : "",
                        m.engram ? " · 📖 Engram on the SSD" : "", RESET);
            std::printf("%s      (the first time it tunes its kernels for your computer: it can take a few minutes)%s\n", TENUE, RESET);
            std::fflush(stdout);
            const int r = arrancar(ruta_magnitude(), args, 3, o.espera_s, err);
            if (r == 1) {
                gpu_ = con_gpu;
                break;
            }
            if (r == -4) return false;
            if (r == -2) { parar(); err = "loading interrupted"; return false; }
            const std::string por_que = motivo(cola_registro(registro_, 1));
            parar();
            const std::string pq = minus(por_que);
            const bool no_lo_lee = contiene(pq, "architecture") || contiene(pq, "is not \"") || contiene(pq, "unsupported") ||
                                   contiene(pq, "not a gguf") || contiene(pq, "magic");
            if (intento == 1 || !con_gpu || r == -3 || no_lo_lee) {  // (lo que no es por la gráfica no cambia con la CPU)
                err = "Magnitude couldn't load the model" + (por_que.empty() ? std::string() : ": " + por_que) + " (log: " + ruta_txt(registro_) + ")";
                return false;
            }
            std::printf("%s   ⚠ Magnitude didn't start like that (%s): trying with the CPU only%s\n", AMARILLO, cortar(por_que, 200).c_str(), RESET);
        }
        conectar(proveedor_magnitude());
        desc_ = "Magnitude (reads and writes) · " + m.arch + " · " + m.tipo_principal + " · context " + std::to_string(ctx_) +
                (gpu_ ? " · GPU + RAM + SSD" : " · CPU + SSD") + (espec_.empty() ? "" : " · speculative " + espec_) +
                (vision_ ? " · 👁 sees images" : "") + (m.engram ? " · 📖 Engram on the SSD" : "");
        return true;
    }

  private:
    // Su última línea dice qué pasó.  Si es de memoria, en GB y con palabras.
    static std::string motivo(std::string l) {
        if (const std::string p = "magnitude-engine: "; l.rfind(p, 0) == 0) l = l.substr(p.size());
        std::smatch x;
        if (std::regex_search(l, x, std::regex("([0-9]{4,18}) bytes are required but ([0-9]{1,18}) are available")))
            return "it needs " + gb(std::stoull(x[1])) + " of memory and there are " + gb(std::stoull(x[2])) + " free";
        return l;
    }
    bool gpu_ = false;
};

}  // namespace cece
