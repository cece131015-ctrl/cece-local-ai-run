// motor_magnitude.hpp - 🌋 Magnitude (github.com/magnitudedev/magnitude, Apache 2.0) como motor.
//
// Magnitude reparte el modelo entre la gráfica, la RAM y el SSD: los expertos más usados en la VRAM, los siguientes en la
// RAM y el resto en el SSD, y adivina y trae antes de tiempo los que van a hacer falta.  Afina sus núcleos para tu chip la
// primera vez que abre cada modelo y usa la gráfica con Vulkan (también las NVIDIA), CUDA (sin el CUDA Toolkit) o Metal.  La tabla Engram de
// los modelos que la traen (Qwen4, DeepSeek V4.1) se queda en el SSD y se lee como un diccionario: solo las filas de los
// n-gramas de cada token.
//
// Va en su propio programa (cece-magnitude: su `magnitude-engine`, compilado del código de GitHub por el instalador).
// Se arranca en 127.0.0.1 con un puerto libre y se le habla con la API de OpenAI, como a ik_llama.cpp.
#pragma once

#include "motor_ik.hpp"
#include "nvrtc.hpp"

#include <regex>
#include <set>
#include <string>
#include <vector>

namespace cece {

inline fs::path ruta_magnitude() {
    for (const char * v : {"CECE_GIGANT", "CECE_MAGNITUDE"})
        if (const std::string e = entorno(v); !e.empty()) return ruta(e);
#if defined(_WIN32)
    const char * const exe = ".exe";
#else
    const char * const exe = "";
#endif
    std::error_code ec;
    const fs::path nuevo = carpeta_del_programa() / (std::string("cece-gigant") + exe), viejo = carpeta_del_programa() / (std::string("cece-magnitude") + exe);
    return !fs::exists(nuevo, ec) && fs::exists(viejo, ec) ? viejo : nuevo;  // (hasta la 6.2 se llamaba de otra forma)
}

inline bool magnitude_disponible(std::string * por_que = nullptr) {
    std::error_code ec;
    if (fs::exists(ruta_magnitude(), ec)) return true;
    if (por_que)
        *por_que = "cece-gigant isn't next to the program: run the installer again (it builds it from the code on "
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
    static const Proveedor p{"magnitude", "Cece Gigant Model Motor", FormaApi::OpenAI, "http://127.0.0.1", "", "", "", "local", 131072, 262144};
    return p;
}

struct OpcionesMagnitude {
    bool vision = true;        // con su proyector (mmproj), si lo tiene
    bool vision_obligada = false;  // no quitarla aunque falte memoria (hay una imagen que mirar)
    bool especulativa = true;  // MTP del modelo o un borrador DFlash de su carpeta (Magnitude elige: --method auto)
    bool gpu = true;           // --device auto; si no, la CPU
    int espera_s = 3600;       // la primera vez afina los núcleos para tu chip: puede tardar
};

inline constexpr const char * kMagnitudeVersion = "ca1c1d1-2";  // (0.3.54: el commit de CMakeLists.txt, y cuántas veces ha cambiado lo que puede con magnitude.patch)

// 🎮 Las gráficas tal como las ve Magnitude («cece-magnitude --list-devices»): cada una por su selector («vulkan:<uuid>»), que es
// con lo que se eligen.  Una NVIDIA sale dos veces, por CUDA y por Vulkan.
struct GraficaMagnitude {
    std::string selector, nombre, backend, por_que_no;
    bool cpu = false;
};
// 🟩 Si la biblioteca de NVIDIA está en la carpeta de los datos y no junto al programa, se le dice dónde.
inline void usar_nvrtc() {
    if (!entorno("SEISMIC_NVRTC_DIRECTORY").empty() || nvrtc::lista(carpeta_del_programa().parent_path() / "runtime")) return;
    if (nvrtc::lista(nvrtc::carpeta())) poner_entorno("SEISMIC_NVRTC_DIRECTORY", ruta_txt(nvrtc::carpeta()));
}
// (Se pregunta una vez por minuto como mucho: abre los controladores.)  Vacío: no lo sabe decir (una copia de antes de la 5.5).
inline std::vector<GraficaMagnitude> graficas_magnitude(bool otra_vez = false) {
    static std::mutex mu;
    static std::vector<GraficaMagnitude> v;
    static std::chrono::steady_clock::time_point cuando{};
    std::lock_guard<std::mutex> l(mu);
    const auto ahora_mismo = std::chrono::steady_clock::now();
    if (!otra_vez && !v.empty() && ahora_mismo - cuando < std::chrono::minutes(1)) return v;
    v.clear();
    usar_nvrtc();
    const fs::path f = carpeta_datos() / "registros" / "gigant-graficas.log";
    std::string err, t;
    {
        ProcesoHijo p;
        if (!p.arrancar(ruta_magnitude(), {"--list-devices"}, f, err)) return v;
        while (p.vivo() && std::chrono::steady_clock::now() - ahora_mismo < std::chrono::seconds(30) && !hay_que_parar())
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!leer_archivo(f, t)) return v;
    const size_t i = t.find("{\"devices\"");
    if (i == std::string::npos) return v;
    const auto j = nlohmann::json::parse(t.substr(i, t.find('\n', i) == std::string::npos ? std::string::npos : t.find('\n', i) - i), nullptr, false);
    if (!j.is_object()) return v;
    for (const auto & x : j.value("devices", nlohmann::json::array())) {
        GraficaMagnitude g;
        g.selector = x.value("selector", "");
        g.nombre = x.value("name", "");
        g.backend = x.value("backend", "");
        g.cpu = x.value("kind", "") == "cpu";
        if (x.contains("unusable") && x["unusable"].is_string()) g.por_que_no = x["unusable"].get<std::string>();
        if (!g.selector.empty()) v.push_back(g);
    }
    cuando = ahora_mismo;
    return v;
}

inline bool es_nvidia(const Gpu & g) {
    const std::string n = minus(g.descripcion + " " + g.nombre);
    return contiene(n, "nvidia") || contiene(n, "geforce") || contiene(n, "cuda");
}
// 🌋 Las NVIDIA van con Vulkan aunque tengan CUDA; con CUDA, solo si Vulkan no puede con ellas (o CECE_GIGANT_CUDA=1).
inline bool gigant_con_cuda() { return entorno("CECE_GIGANT_CUDA") == "1"; }

// El selector de una tarjeta de Cece: por su uuid o, si no se sabe, por el nombre (y su orden, si hay dos iguales).  Vacío: no
// puede usarla, y por qué.
inline std::string selector_magnitude(const Equipo & e, const Gpu & g, const std::vector<GraficaMagnitude> & v, std::string & por_que) {
    por_que = "it doesn't see it";
    std::string elegido;
    int mejor = 9;
    const auto limpio = [](const std::string & n) { Gpu x; x.descripcion = n; return minus(nombre_gpu(x)); };
    size_t mia = 0;  // cuál es de las que se llaman igual
    for (const Gpu & x : e.vistas) {
        if (x.n == g.n) break;
        if (nombre_gpu(x) == nombre_gpu(g)) ++mia;
    }
    std::map<std::string, size_t> van;
    for (const auto & x : v) {
        if (x.cpu) continue;
        const bool igual = limpio(x.nombre) == minus(nombre_gpu(g));
        const size_t n = igual ? van[x.backend]++ : 0;
        if (g.uuid.empty() ? !(igual && n == mia) : !termina(minus(x.selector), ":" + minus(g.uuid))) continue;
        if (!x.por_que_no.empty()) { if (elegido.empty()) por_que = x.por_que_no; continue; }
        const int p = x.backend == "metal" ? 1 : x.backend == "vulkan" ? 2 : gigant_con_cuda() ? 0 : 3;
        if (p < mejor) { mejor = p; elegido = x.selector; }
    }
    return elegido;
}

class MotorMagnitude : public MotorLocal {
  public:
    // ¿Ya se vio que esta versión no puede con este modelo?  Por qué, o vacío.
    static std::string no_puede(const InfoModelo & m) { return recordar(m, "magnitude", kMagnitudeVersion, "modelo"); }
    // 🧱 Solo los expertos se pueden quedar fuera de la gráfica: lo demás tiene que caber en ella (o entre todas, si son varias).  Un
    // modelo denso más grande no arranca por muchos intentos que se hagan (y cada uno tarda).  Por qué no cabe, o vacío.
    static std::string no_cabe(const InfoModelo & m, const Equipo & e) { return no_cabe(m, e.gpus, e); }
    static std::string no_cabe(const InfoModelo & m, const std::vector<Gpu> & gs, const Equipo & e) {
        const uint64_t vram = memoria_graficas(gs, e);
        const bool varias = gs.size() > 1;
        // Además de los pesos: la conversación y las cuentas, y con varias, en cada una.
        const uint64_t hace_falta = m.bytes_densos() + (varias ? kMasPorGrafica * gs.size() : std::min<uint64_t>(400000000, vram / 20));
        if (vram == 0 || hace_falta <= vram) return "";
        std::string integrada;
        for (const auto & g : gs) if (g.integrada && varias) integrada = nombre_gpu(g);
        return "Cece Gigant Model Motor needs about " + gb(hace_falta) + " in the graphics card" + (varias ? "s" : "") + " for this model, and there are " + gb(vram) + " free" +
               (integrada.empty() ? "" : " (the " + integrada + " uses the RAM: close other programs to free " + gb(hace_falta - vram) + " more)");
    }
    static constexpr uint64_t kMasPorGrafica = 600000000;  // (en cada una: su parte de la conversación, las cuentas y la tabla de palabras, que va en todas)
    // Lo que pueden guardar esas gráficas.  Una integrada usa la RAM: cuenta la que hay libre, dejando algo para lo demás.  0: no se sabe
    // (solo integradas: Magnitude decide).
    static uint64_t memoria_graficas(const std::vector<Gpu> & gs, const Equipo & e) {
        const char * prueba = std::getenv("CECE_PRUEBA_GPU");  // (> 1: los MB de una gráfica de mentira)
        if (prueba && std::atoll(prueba) > 1) return (uint64_t) std::atoll(prueba) * 1000000;
        uint64_t s = 0;
        bool dedicada = false, integrada = false;
        for (const auto & g : gs) (g.integrada ? integrada : dedicada) = true;
        if (!dedicada) return 0;
        for (const auto & g : gs) if (!g.integrada) s += g.libre;
        if (integrada && e.ram_libre > 1500000000ull) s += e.ram_libre - 1500000000ull;
        return s;
    }

    bool cargar(const InfoModelo & m, const Plan & p, const Equipo & e, std::string & err, const OpcionesMagnitude & o = {}) {
        if (!magnitude_disponible(&err)) return false;
        muestreo_de_familia(muestreo, m.arch);  // 🔁 (Qwen: presence_penalty 1.5 contra los bucles)
        ctx_ = std::max<uint32_t>(2048, p.cp.n_ctx > 0 ? p.cp.n_ctx : 8192);
        registro_ = carpeta_datos() / "registros" / "gigant.log";
        const fs::path cache = carpeta_datos() / "magnitude";  // núcleos afinados para este equipo (se reutilizan)
        std::error_code ec;
        fs::create_directories(cache, ec);
        fs::path dflash = o.especulativa ? borrador::instalado(m) : fs::path();  // ⚡ el DFlash-2 de este modelo, si lo tiene
        if (!dflash.empty() && recordar(m, "magnitude", kMagnitudeVersion, "borrador") == ruta_txt(dflash.filename())) dflash.clear();  // (ya se vio que no puede con él)
        const bool hay_gpu = o.gpu && (!e.gpus.empty() || std::getenv("CECE_PRUEBA_GPU"));
        esfuerzos_ = m.esfuerzos;
        if (hay_gpu) preparar_nvidia(e);
        // 🪜 De más a menos hasta que quepa: con todo; sin la visión (su proyector ocupa memoria); sin especulativa; con
        // menos contexto.  Con la gráfica solo necesita en la memoria lo que no son expertos: los demás los trae del SSD.  Con la
        // CPU necesita el modelo entero en la RAM: si no cabe, ni se intenta.
        struct Intento { bool gpu, vision, esp; uint32_t ctx; std::string disp; };
        const bool hay_vision = o.vision && !m.mmproj.empty() && recordar(m, "magnitude", kMagnitudeVersion, "vision").empty(), hay_esp = o.especulativa && (!dflash.empty() || m.capas_mtp > 0);
        const uint64_t pesos = m.bytes_total - m.bytes_tablas;
        const bool cabe_en_ram = e.ram_libre == 0 || (double) pesos * 1.05 + 1.0e9 <= (double) e.ram_libre;
        const uint32_t ctx_pedido = ctx_;
        // 🎮 Con qué gráficas: la que elija Magnitude, o las que eligió el usuario (varias se reparten el modelo; si así no va, con la
        // primera sola).
        std::vector<std::string> disp;
        if (hay_gpu && !elegir_dispositivos(e, disp, err)) return false;
        const std::string elegidas = disp.empty() || (!e.gpus_a_mano && disp.size() == 1) ? "auto" : disp[0];  // (para la nota)
        std::string no_en_gpu = hay_gpu ? no_cabe(m, e) : std::string();
        const bool cabe_en_gpu = no_en_gpu.empty();
        std::vector<Intento> intentos;
        const auto anadir = [&](Intento x) {
            for (const auto & y : intentos)
                if (y.gpu == x.gpu && y.vision == x.vision && y.esp == x.esp && y.ctx == x.ctx && y.disp == x.disp) return;
            intentos.push_back(x);
        };
        if (hay_gpu && cabe_en_gpu)
            for (size_t k = 0; k < disp.size(); ++k) {
                const std::string & d = disp[k];
                if (k > 0 && !no_cabe(m, {sola_}, e).empty()) break;  // (en una sola no cabe)
                anadir({true, hay_vision, hay_esp, ctx_pedido, d});
                const bool ver = hay_vision && o.vision_obligada;
                anadir({true, ver, hay_esp, ctx_pedido, d});
                anadir({true, ver, false, ctx_pedido, d});
                for (const uint32_t c : {32768u, 8192u})  // (por debajo ya no ahorra casi nada)
                    if (ctx_pedido > c) anadir({true, ver, false, c, d});
                anadir({true, false, false, ctx_pedido, d});  // (mejor sin ver que sin abrirse)
                if (ctx_pedido > 8192) anadir({true, false, false, 8192, d});
            }
        if (cabe_en_ram) {
            if (!hay_gpu || !cabe_en_gpu) anadir({false, hay_vision, hay_esp, ctx_pedido, "cpu"});
            anadir({false, hay_vision && o.vision_obligada, false, ctx_pedido, "cpu"});
        }
        if (intentos.empty()) {
            err = !cabe_en_gpu ? no_en_gpu
                          : "without a graphics card Cece Gigant Model Motor needs the whole model in RAM: " + gb(pesos) + ", and there are " + gb(e.ram_libre) + " free";
            return false;
        }
        // 📝 Lo que funcionó la otra vez va primero, y lo que no cupo no se repite (cada intento tarda), salvo que ahora haya
        // bastante más memoria libre.
        const fs::path nota = carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + ".magnitude.json");
        const uint64_t libre = e.ram_libre + (e.memoria_unificada ? 0 : e.vram_libre());
        size_t primero = 0;
        nlohmann::json no_cupo = nlohmann::json::object();  // 🪜 lo que no cupo, y cuánta memoria libre pide: {"vision esp 65536 auto": {"donde", "pide"}}
        const auto clave = [](const Intento & x) {
            return std::string(x.vision ? "vision " : "sin ") + (x.esp ? "esp " : "plain ") + std::to_string(x.ctx) + " " + x.disp;
        };
        const auto hay_en = [&](const std::string & donde) { const uint64_t hay = donde == "gpu" ? e.vram_libre() : donde == "ram" ? e.ram_libre : 0; return hay > 0 ? hay : libre; };
        // (con lo que hay libre ahora, ¿se sabe ya que ese intento no cabe?  Cada uno tarda de uno a cuatro minutos en decirlo)
        const auto no_cabra = [&](const Intento & x) {
            const auto it = no_cupo.find(clave(x));
            if (!x.gpu || it == no_cupo.end() || !it->is_object()) return false;
            return hay_en(it->value("donde", std::string())) < it->value("pide", (uint64_t) 0) + 100000000ull;
        };
        std::string varias_no;  // por qué no se pudo repartir entre varias gráficas (se vuelve a probar a la semana), y desde cuándo
        long long varias_desde = 0;
        if (std::string t; leer_archivo(nota, t)) try {
            const auto j = nlohmann::json::parse(t);
            const uint64_t antes = j.value("libre", (uint64_t) 0), faltaba = j.value("falta", (uint64_t) 0);
            if (j.value("version", std::string()) == kMagnitudeVersion && j.value("ctx_pedido", 0u) == ctx_pedido && j.value("borrador", std::string()) == ruta_txt(dflash.filename()) && j.value("vision_pedida", false) == hay_vision && j.value("obligada", false) == o.vision_obligada && j.value("gpu", false) == hay_gpu &&
                j.value("graficas", std::string("auto")) == elegidas) {
                if (faltaba > 0 && libre < antes + faltaba) {
                    err = "it needs " + gb(faltaba) + " more of free memory (close other programs to use Cece Gigant Model Motor with this model)";
                    return false;
                }
                if (const auto it = j.find("no_cupo"); it != j.end() && it->is_object()) no_cupo = *it;
                varias_no = j.value("varias_no", std::string());
                varias_desde = j.value("varias_desde", 0LL);
                const bool otra_vez = !varias_no.empty() && (long long) std::time(nullptr) - varias_desde > 7 * 86400;
                if (otra_vez) varias_no.clear();
                else if (faltaba == 0 && !j.value("a_medias", false) && libre < antes + 700000000ull)
                    for (size_t i = 0; i < intentos.size(); ++i)
                        if (intentos[i].gpu == hay_gpu && intentos[i].vision == j.value("vision", false) && intentos[i].esp == j.value("esp", false) &&
                            intentos[i].ctx == j.value("ctx", 0u) && (elegidas == "auto" || intentos[i].disp == j.value("disp", intentos[i].disp))) { primero = i; break; }
                // (con más memoria libre que aquella vez se prueba otra vez con más, pero solo lo que ahora puede caber)
                for (size_t i = primero; i < intentos.size(); ++i) if (!no_cabra(intentos[i])) { primero = i; break; }
            }
        } catch (...) {}
        const auto apuntar = [&](uint64_t falta, bool a_medias = false) {
            fs::create_directories(nota.parent_path(), ec);
            escribir_archivo(nota, nlohmann::json({{"version", kMagnitudeVersion}, {"gpu", hay_gpu}, {"graficas", elegidas}, {"disp", disp_}, {"varias_no", varias_no}, {"varias_desde", varias_desde}, {"vision_pedida", hay_vision}, {"obligada", o.vision_obligada}, {"ctx_pedido", ctx_pedido}, {"libre", libre},
                                                   {"borrador", ruta_txt(dflash.filename())}, {"no_cupo", no_cupo}, {"a_medias", a_medias}, {"falta", falta}, {"vision", vision_}, {"esp", !espec_.empty()}, {"ctx", ctx_}}).dump());
        };
        bool vision_rara = false;  // (no la entiende: no es que falte memoria)
        if (primero < intentos.size() && !disp.empty() && contiene(disp[0], ",") && !contiene(intentos[primero].disp, ",") && !varias_no.empty())
            std::printf("%s   🎮 With %s alone: this model couldn't be shared between your graphics cards (%s)%s\n", TENUE, nombre_gpu(sola_).c_str(),
                        varias_no.c_str(), RESET);
        for (size_t intento = primero; intento < intentos.size(); ++intento) {
            const bool con_gpu = intentos[intento].gpu, con_esp = intentos[intento].esp;
            ctx_ = intentos[intento].ctx;
            disp_ = intentos[intento].disp;
            std::vector<std::string> args = {"--host", "127.0.0.1", "--port", "0", "--served-model", "local", "--context-tokens",
                                             std::to_string(ctx_), "--cache-dir", ruta_txt(cache), "--device", disp_,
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
            std::printf("%s   🌋 Cece Gigant Model Motor loading the model%s%s%s%s…%s\n", TENUE, con_gpu ? " (GPU + RAM + SSD)" : " (CPU + SSD)",
                        espec_.empty() ? "" : (" · speculative " + espec_).c_str(), vision_ ? " · 👁 vision" : "",
                        m.engram ? " · 📖 Engram on the SSD" : "", RESET);
            std::printf("%s      (the first time, and after an update, it compiles itself for your computer: up to 20 minutes)%s\n", TENUE, RESET);
            std::fflush(stdout);
            fase_ = std::string("🌋 Cece Gigant Model Motor") + (con_gpu ? "" : " (CPU)");
            const int r = arrancar(ruta_magnitude(), args, 3, o.espera_s, err);
            if (r == 1) {
                gpu_ = con_gpu;
                apuntar(0);
                break;
            }
            if (r == -4) return false;
            if (r == -2) { parar(); err = "loading interrupted"; return false; }
            uint64_t falta = 0;
            const std::string ultima = cola_registro(registro_, 1);
            const std::string por_que = motivo(ultima, falta);
            if (falta > 0 && con_gpu) {
                const std::string donde = contiene(ultima, "device-memory") ? "gpu" : contiene(ultima, "host-ram") ? "ram" : "";
                no_cupo[clave(intentos[intento])] = {{"donde", donde}, {"pide", hay_en(donde) + falta}};
                // (si se cierra o se cambian los ajustes antes de acabar, que la próxima vez no empiece de cero)
                apuntar(0, true);
            }
            parar();
            fs::copy_file(registro_, carpeta_datos() / "registros" / fmt("gigant-%d.log", (int) intento + 1),
                          fs::copy_options::overwrite_existing, ec);  // (el siguiente intento lo pisa)
            const std::string pq = minus(cola_registro(registro_, 6, false, 20000));
            if (con_esp && falta == 0 && !dflash.empty() && r != -3 && (contiene(pq, "draft") || contiene(pq, "dflash"))) {
                std::printf("%s   ⚠ Cece Gigant Model Motor can't use this drafter (%s): trying %s%s\n", AMARILLO, cortar(por_que, 200).c_str(),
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
                std::printf("%s   👁 Cece Gigant Model Motor can't use this model's vision (%s): opening it without vision%s\n", AMARILLO, cortar(por_que, 160).c_str(), RESET);
                apuntar_no(m, "magnitude", kMagnitudeVersion, "vision", cortar(por_que, 200));
                for (auto & x : intentos) x.vision = false;
                vision_rara = true;
                --intento;
                continue;
            }
            // Lo que dice de los pesos o los datos del modelo es igual con la gráfica que con la CPU.
            const bool varias = contiene(disp_, ",");
            const bool no_lo_lee = falta == 0 && !varias && (contiene(pq, "architecture") || contiene(pq, "is not \"") || contiene(pq, "unsupported") ||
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
            while (falta > 0 && sig + 1 < intentos.size() && no_cabra(intentos[sig])) ++sig;  // (de esos ya se sabe)
            // Entre varias gráficas no va, y no es por memoria: con la primera sola, y con todo.
            if (varias && falta == 0) {
                while (sig < intentos.size() && intentos[sig].disp == disp_) ++sig;
                varias_no = cortar(por_que, 200);
                varias_desde = (long long) std::time(nullptr);
            }
            // Y si no es por memoria, quitar cosas de una en una no ayuda: lo más simple con la gráfica y, si no, la CPU.
            else if (falta == 0 && con_gpu)
                while (sig < intentos.size() && intentos[sig].gpu && (intentos[sig].esp || intentos[sig].ctx != ctx_)) ++sig;
            while (vision_rara && sig < intentos.size() && intentos[sig].gpu == con_gpu && intentos[sig].esp == con_esp && intentos[sig].ctx == ctx_) ++sig;  // (sería repetir)
            if (sig >= intentos.size() || r == -3 || no_lo_lee) {
                if (falta > 0) apuntar(falta);
                err = "Cece Gigant Model Motor couldn't load the model" + (por_que.empty() ? std::string() : ": " + por_que) + " (log: " + ruta_txt(registro_) + ")";
                return false;
            }
            const Intento & x = intentos[sig];
            std::printf("%s   ⚠ Cece Gigant Model Motor didn't start like that (%s): trying %s%s\n", AMARILLO, cortar(por_que, 200).c_str(),
                        !x.gpu ? "with the CPU only" : x.disp != disp_ ? ("with " + nombre_gpu(sola_) + " alone").c_str() : x.ctx < ctx_ ? "with a shorter context" : !x.esp && con_esp ? "without speculative decoding or vision"
                                                                                               : "without vision", RESET);
            intento = sig - 1;
        }
        const std::string reparto = gpu_ ? contar_reparto(e, contiene(disp_, ",")) : std::string();
        if (hay_vision && !vision_ && gpu_ && !vision_rara)
            std::printf("%s   👁 Without vision this time: there isn't enough free memory for it.%s\n", TENUE, RESET);
        conectar(proveedor_magnitude());
        desc_ = "Cece Gigant Model Motor (reads and writes) · " + m.arch + " · " + m.tipo_principal + " · context " + std::to_string(ctx_) +
                (gpu_ ? " · GPU + RAM + SSD" : " · CPU + SSD") + (reparto.empty() ? "" : " · 🎮 " + reparto) + (espec_.empty() ? "" : " · speculative " + espec_) +
                (vision_ ? " · 👁 sees images" : "") + (m.engram ? " · 📖 Engram on the SSD" : "");
        return true;
    }

  private:
    // 🟩 Una NVIDIA sin la biblioteca con la que se preparan sus programas iría por Vulkan, bastante más lenta: se consigue (una vez).
    void preparar_nvidia(const Equipo & e) {
        usar_nvrtc();
        if (!nvrtc::paquete() || !entorno("SEISMIC_NVRTC_DIRECTORY").empty() || nvrtc::lista(carpeta_del_programa().parent_path() / "runtime")) return;
        const bool nvidia = std::any_of(e.gpus.begin(), e.gpus.end(), es_nvidia);
        if (!nvidia && entorno("CECE_PRUEBA_NVRTC").empty()) return;
        // (si no pudo, no se insiste en cada apertura: mañana)
        const fs::path nota = carpeta_datos() / "perfiles" / "nvrtc.txt";
        std::string t;
        if (leer_archivo(nota, t) && std::time(nullptr) - std::atoll(t.c_str()) < 86400) return;
        const auto v = graficas_magnitude();
        // (con Vulkan no hace falta: solo si no puede, o si se pide CUDA)
        const bool vulkan = std::any_of(v.begin(), v.end(), [](const GraficaMagnitude & g) {
            return g.backend == "vulkan" && g.por_que_no.empty() && (contiene(minus(g.nombre), "nvidia") || contiene(minus(g.nombre), "geforce"));
        });
        if (vulkan && !gigant_con_cuda()) return;
        if (std::none_of(v.begin(), v.end(), [](const GraficaMagnitude & g) { return contiene(minus(g.por_que_no), "nvrtc"); }) && entorno("CECE_PRUEBA_NVRTC").empty()) return;
        std::printf("%s   🟩 Vulkan can't use your card: getting NVIDIA's library to use it with CUDA (80 MB, only this once)…%s\n", TENUE, RESET);
        std::fflush(stdout);
        fase_ = "🟩 Getting NVIDIA's library for your card (80 MB, only this once)";
        const std::string mal = nvrtc::conseguir();
        if (!mal.empty()) {
            std::error_code ec;
            fs::create_directories(nota.parent_path(), ec);
            escribir_archivo(nota, std::to_string((long long) std::time(nullptr)));
            std::printf("%s   ⚠ I couldn't get it (%s): going on without CUDA, and I'll try again tomorrow%s\n", AMARILLO, mal.c_str(), RESET);
            return;
        }
        usar_nvrtc();
        graficas_magnitude(true);
        std::printf("%s   ✓ NVIDIA's library is ready: your card goes with CUDA%s\n", VERDE, RESET);
    }

    std::string disp_ = "auto";
    std::map<std::string, std::string> nombres_;  // selector → el nombre de la tarjeta
    Gpu sola_;                                    // la que va si no se puede con varias

    // 🎮 Con qué gráficas probar, por orden (lo que va en --device).  Con una sola en el equipo, «auto».  Con más, siempre se le dice
    // cuál: por su cuenta coge la primera que ve, y en algunos portátiles esa es la integrada.  false: ninguna de las elegidas le vale.
    bool elegir_dispositivos(const Equipo & equipo, std::vector<std::string> & disp, std::string & err) {
        disp = {"auto"};
        nombres_.clear();
        const bool nvidia = std::any_of(equipo.gpus.begin(), equipo.gpus.end(), es_nvidia);  // (con «auto» cogería CUDA)
        if (equipo.gpus.empty() || (!equipo.gpus_a_mano && equipo.vistas.size() < 2 && !nvidia)) return true;
        Equipo e = equipo;
        identificar_gpus(e);
        const std::vector<GraficaMagnitude> v = graficas_magnitude();
        if (v.empty()) {  // (una copia de Magnitude de antes: coge la mejor, que casi siempre es la primera de la lista)
            if (e.gpus_a_mano && (e.gpus.size() > 1 || e.gpus[0].n != 0))
                std::printf("%s   ⚠ This copy of Cece Gigant Model Motor can't be told which graphics card to use: it takes the best one. Update Cece to choose it.%s\n", AMARILLO, RESET);
            return true;
        }
        std::vector<std::string> s;
        std::string no;
        for (const Gpu & g : e.gpus) {
            std::string por_que;
            const std::string x = selector_magnitude(e, g, v, por_que);
            if (x.empty()) {
                no += (no.empty() ? "" : " · ") + nombre_gpu(g) + ": " + cortar(por_que, 160);
                continue;
            }
            if (s.empty()) sola_ = g;
            s.push_back(x);
            nombres_[x] = nombre_gpu(g);
        }
        if (s.empty()) {
            if (!e.gpus_a_mano) return true;
            err = "Cece Gigant Model Motor can't use the graphics card you chose (" + no + ")";
            return false;
        }
        if (!no.empty()) std::printf("%s   ⚠ Cece Gigant Model Motor can't use %s%s\n", AMARILLO, no.c_str(), RESET);
        disp.clear();
        if (s.size() > 1) {
            std::string todas;
            for (const auto & x : s) todas += (todas.empty() ? "" : ",") + x;
            disp.push_back(todas);
        }
        disp.push_back(s[0]);
        return true;
    }

    // 🎮 Con qué gráficas ha quedado y cuánto del modelo guarda cada una (lo dice al abrirse).  Si se pidieron varias y usa una sola,
    // también por qué: Magnitude lo mide y, si repartirlo es más lento, no lo reparte.
    std::string contar_reparto(const Equipo & e, bool pedidas_varias) {
        std::string t;
        if (nombres_.empty() || !leer_archivo(registro_, t)) return "";
        const auto linea = [&](const std::string & p) {
            const size_t i = t.rfind("magnitude-engine: " + p);
            if (i == std::string::npos) return std::string();
            const size_t a = i + 18 + p.size(), b = t.find('\n', a);
            return recortar(t.substr(a, b == std::string::npos ? b : b - a));
        };
        const std::string d = linea("devices ");
        const size_t k = d.find(" split ");
        if (k == std::string::npos) return "";
        const auto cuales = partir(d.substr(0, k), ','), partes = partir(d.substr(k + 7), ',');
        std::string r;
        for (size_t i = 0; i < cuales.size(); ++i) {
            const auto it = nombres_.find(cuales[i]);
            r += (r.empty() ? "" : " + ") + (it == nombres_.end() ? cuales[i] : it->second) + (cuales.size() > 1 && i < partes.size() ? " " + partes[i] + "%" : "");
        }
        if (pedidas_varias && cuales.size() == 1) {
            const std::string q = linea("one device: ");
            std::printf("%s   🎮 Only %s: %s%s\n", AMARILLO, r.c_str(),
                        contiene(q, "not supported") ? "Cece Gigant Model Motor can't share this kind of model between graphics cards"
                        : contiene(q, "slower")      ? "the model fits in it, and sharing it with the other card would be slower"
                                                     : "Cece Gigant Model Motor measured your cards and it's faster with one", RESET);
        }
        (void) e;
        return r;
    }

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
