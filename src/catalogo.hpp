// catalogo.hpp - el catálogo de modelos que se actualiza solo: si un modelo no está, lo busca en Hugging Face,
// elige el GGUF que cabe en tu equipo, lo añade al catálogo y lo descarga.
#pragma once

#include "hardware.hpp"
#include "optimizar.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <regex>
#include <set>
#include <thread>

namespace cece {

using json = nlohmann::ordered_json;

// ------------------------------------------------------------------ catálogo de serie
// `repo` es el GGUF recomendado; si falla se prueban `alternativas` y después la búsqueda `buscar`.
inline json catalogo_de_serie() {
    return json::parse(R"JSON([
  {"id": "qwen3.8-27b", "nombre": "Qwen3.8 27B", "tipo": "dense 27B",
   "repo": "unsloth/Qwen3.8-27B-GGUF", "alternativas": ["bartowski/Qwen3.8-27B-GGUF"], "buscar": "Qwen3.8-27B",
   "nota": "Coding and general use. With 8 GB of VRAM and 16 GB of RAM it fits at about 3 bits."},
  {"id": "qwen3.5-9b", "nombre": "Qwen3.5 9B", "tipo": "dense 9B · 👁 vision", "vision": true,
   "repo": "unsloth/Qwen3.5-9B-GGUF", "alternativas": ["bartowski/Qwen_Qwen3.5-9B-GGUF"], "buscar": "Qwen3.5-9B",
   "nota": "Sees images, files and the screen (agent mode). Runs well with 8 GB of VRAM or 16 GB of RAM."},
  {"id": "qwen3.5-4b", "nombre": "Qwen3.5 4B", "tipo": "dense 4B · 👁 vision", "vision": true,
   "repo": "unsloth/Qwen3.5-4B-GGUF", "alternativas": ["bartowski/Qwen_Qwen3.5-4B-GGUF"], "buscar": "Qwen3.5-4B",
   "nota": "Small and with vision: for modest computers or to try agent mode."},
  {"id": "gemma-4-12b", "nombre": "Gemma 4 12B", "tipo": "dense 12B · 👁 vision", "vision": true,
   "repo": "unsloth/gemma-4-12b-it-GGUF", "alternativas": ["ggml-org/gemma-4-12b-it-GGUF"], "buscar": "gemma-4-12b-it",
   "nota": "From Google, sees images. With 12 GB of VRAM it fits at 4-5 bits."},
  {"id": "qwen3-vl-8b", "nombre": "Qwen3-VL 8B", "tipo": "dense 8B · 👁 vision", "vision": true,
   "repo": "Qwen/Qwen3-VL-8B-Instruct-GGUF", "alternativas": ["unsloth/Qwen3-VL-8B-Instruct-GGUF"], "buscar": "Qwen3-VL-8B-Instruct",
   "nota": "Vision specialist: reads screenshots, documents and interfaces."},
  {"id": "qwen3.8-flash-next", "nombre": "Qwen3.8 Flash Next", "tipo": "MoE 125B (6B active) + n-gram table 51B",
   "repo": "ISTA-DASLab/Qwen3.8-Flash-Next-GSQ-RCO-GGUF", "alternativas": ["unsloth/Qwen3.8-Flash-Next-GGUF"],
   "buscar": "Qwen3.8-Flash-Next",
   "nota": "Experts in RAM/SSD, the most used on the GPU and the n-gram table read from the SSD."},
  {"id": "deepseek-v4.1-flash", "nombre": "DeepSeek V4.1 Flash", "tipo": "MoE 552B + Engram 196B",
   "repo": "unsloth/DeepSeek-V4.1-Flash-1017-GGUF", "alternativas": [], "buscar": "DeepSeek-V4.1-Flash",
   "nota": "The smallest GGUF is about 250 GB: with little RAM almost everything is read from the SSD (very slow)."},
  {"id": "kimi-k3.1-pro", "nombre": "Kimi K3.1 Pro", "tipo": "3T-class MoE",
   "repo": "", "alternativas": [], "buscar": "Kimi-K3.1-Pro",
   "nota": "3-trillion-parameter class: the smallest GGUFs are over 300 GB."},
  {"id": "kimi-k3", "nombre": "Kimi K3", "tipo": "MoE 2,8T",
   "repo": "unsloth/Kimi-K3-GGUF", "alternativas": ["DevQuasar/moonshotai.Kimi-K3-GGUF", "hudabey/Kimi-K3-GGUF"], "buscar": "Kimi-K3",
   "nota": "Like K3.1: huge, meant for lots of RAM or SSD and patience."},
  {"id": "gpt-oss-120b", "nombre": "gpt-oss 120B", "tipo": "MoE 117B (5.1B active)",
   "repo": "ggml-org/gpt-oss-120b-GGUF", "alternativas": ["unsloth/gpt-oss-120b-GGUF", "bartowski/openai_gpt-oss-120b-GGUF"],
   "buscar": "gpt-oss-120b",
   "nota": "Original 62 GB MXFP4 format: with 16 GB of VRAM + 32 GB of RAM it doesn't fit and runs at ~12 tok/s; at ~3 bits it does (cece-local-ai-run profile 16-32)."},
  {"id": "kimi-k2.7-code", "nombre": "Kimi K2.7 Code", "tipo": "MoE 1T (32B active)",
   "repo": "", "alternativas": [], "buscar": "Kimi-K2.7-Code",
   "nota": "A trillion parameters: with an RTX 5090 and 128 GB of RAM the rest is read from the SSD (cece-local-ai-run profile 5090-128)."},
  {"id": "qwen4-35b-a3b", "nombre": "Qwen4 35B-A3B", "tipo": "MoE 35B (3B active), 1M context, vision",
   "repo": "unsloth/Qwen4-35B-A3B-GGUF", "alternativas": ["ggml-org/Qwen4-35B-A3B-GGUF"], "buscar": "Qwen4-35B-A3B",
   "nota": "Out on Dec 4, 2026. Optional MTP. From ~21 GB (the lowest quantization) to 62 GB (8 bits)."},
  {"id": "muse-glimmer-1.5-30b", "nombre": "Muse Glimmer 1.5 30B", "tipo": "30B",
   "repo": "meta-models/Muse-Glimmer-1.5-30B-GGUF", "alternativas": ["ggml-org/Muse-Glimmer-1.5-30B-GGUF"], "buscar": "Muse-Glimmer-1.5-30B",
   "nota": "From Meta, with its own DFlash-2 drafter (1.9 GB): it's downloaded with it."},
  {"id": "qwen3.5-35b-a3b", "nombre": "Qwen3.5 35B-A3B", "tipo": "MoE 35B (3B active)",
   "repo": "", "alternativas": [], "buscar": "Qwen3.5-35B-A3B",
   "nota": "Qwen3.5 family: also 27B, 122B-A10B and 397B-A17B (use «search Qwen3.5»)."},
  {"id": "qwen3.5-122b-a10b", "nombre": "Qwen3.5 122B-A10B", "tipo": "MoE 122B (10B active)",
   "repo": "", "alternativas": [], "buscar": "Qwen3.5-122B-A10B",
   "nota": "Experts in RAM, the most used on the GPU."},
  {"id": "qwen3.5-397b-a17b", "nombre": "Qwen3.5 397B-A17B", "tipo": "MoE 397B (17B active)",
   "repo": "", "alternativas": [], "buscar": "Qwen3.5-397B-A17B",
   "nota": "Very big: needs lots of RAM or SSD."},
  {"id": "deepseek-v4-pro", "nombre": "DeepSeek V4 Pro", "tipo": "MoE 1,6T",
   "repo": "unsloth/DeepSeek-V4-Pro-0813-GGUF", "alternativas": ["batiai/DeepSeek-V4-Pro-GGUF", "teamblobfish/DeepSeek-V4-Pro-GGUF"], "buscar": "DeepSeek-V4-Pro",
   "nota": "1.6 trillion parameters (May 2026): the smallest GGUFs are several hundred GB. Some third-party quantizations need their own llama.cpp."},
  {"id": "deepseek-v4.1-pro", "nombre": "DeepSeek V4.1 Pro", "tipo": "1.6T-class MoE",
   "repo": "", "alternativas": [], "buscar": "DeepSeek-V4.1-Pro",
   "nota": "No published GGUF found yet: it's searched on Hugging Face when installing."},
  {"id": "deepseek-v4-flash", "nombre": "DeepSeek V4 Flash", "tipo": "MoE",
   "repo": "", "alternativas": [], "buscar": "DeepSeek-V4-Flash",
   "nota": "Before V4.1 Flash."},
  {"id": "deepseek-v3.2", "nombre": "DeepSeek V3.2", "tipo": "MoE 671B",
   "repo": "", "alternativas": [], "buscar": "DeepSeek-V3.2",
   "nota": "Searched on Hugging Face when installing."},
  {"id": "deepseek-r1", "nombre": "DeepSeek R1", "tipo": "MoE 671B, reasoning",
   "repo": "unsloth/DeepSeek-R1-GGUF", "alternativas": [], "buscar": "DeepSeek-R1",
   "nota": "A reasoning classic; there are small distilled ones too (search DeepSeek-R1-Distill)."},
  {"id": "kimi-k2.6", "nombre": "Kimi K2.6", "tipo": "MoE 1T (32B active)",
   "repo": "", "alternativas": [], "buscar": "Kimi-K2.6",
   "nota": "Searched on Hugging Face when installing."},
  {"id": "kimi-k2.5", "nombre": "Kimi K2.5", "tipo": "MoE 1T (32B active)",
   "repo": "", "alternativas": [], "buscar": "Kimi-K2.5",
   "nota": "Searched on Hugging Face when installing."},
  {"id": "kimi-k2", "nombre": "Kimi K2", "tipo": "MoE 1T (32B active)",
   "repo": "unsloth/Kimi-K2-Instruct-GGUF", "alternativas": [], "buscar": "Kimi-K2",
   "nota": "The first of the K2 series."},
  {"id": "qwen3.6-35b-a3b", "nombre": "Qwen3.6 35B-A3B", "tipo": "MoE 35B (3B active)",
   "repo": "unsloth/Qwen3.6-35B-A3B-GGUF", "alternativas": [], "buscar": "Qwen3.6-35B-A3B",
   "nota": "Small MoE: the one that runs best on modest computers."}
])JSON");
}

inline fs::path ruta_catalogo() { return carpeta_datos() / "catalogo.json"; }

inline json cargar_catalogo() {
    json cat;
    std::string txt;
    if (leer_archivo(ruta_catalogo(), txt)) {
        try { cat = json::parse(txt); } catch (...) { cat = json(); }
    }
    if (!cat.is_object() || !cat.contains("modelos") || !cat["modelos"].is_array())
        cat = json{{"version", 1}, {"actualizado", ""}, {"modelos", json::array()}};
    // Las versiones anteriores guardaban los modelos en <datos>/modelos: las rutas pasan a la carpeta de ahora (solo
    // cambia algo donde mayúsculas y minúsculas se distinguen, como en Linux).
    {
        const std::string viejo = ruta_txt(carpeta_datos() / "modelos"), nuevo = ruta_txt(carpeta_modelos_normal());
        bool cambiado = false;
        std::error_code ec;
        if (viejo != nuevo)
            for (auto & m : cat["modelos"]) {
                if (!m.contains("instalado") || !m["instalado"].is_object()) continue;
                for (const char * k : {"archivo", "mtp", "original"}) {
                    if (!m["instalado"].contains(k) || !m["instalado"][k].is_string()) continue;
                    const std::string r = m["instalado"][k].get<std::string>();
                    if (!empieza(r, viejo) || fs::exists(ruta(r), ec)) continue;
                    const std::string n = nuevo + r.substr(viejo.size());
                    if (fs::exists(ruta(n), ec)) { m["instalado"][k] = n; cambiado = true; }
                }
            }
        if (cambiado) escribir_archivo(ruta_catalogo(), cat.dump(2));
    }
    // Lo de serie que falte se añade; lo que ya está (y lo que añadió el usuario) se respeta.
    for (const auto & base : catalogo_de_serie()) {
        bool esta = false;
        for (const auto & m : cat["modelos"])
            if (m.value("id", "") == base["id"]) esta = true;
        if (!esta) cat["modelos"].push_back(base);
    }
    return cat;
}

inline bool guardar_catalogo(const json & cat) { return escribir_archivo(ruta_catalogo(), cat.dump(2)); }

inline std::string normalizar(const std::string & s);

// Nombre con el que se usa un .gguf suelto: el del archivo, sin «-00001-of-00003» si es la primera parte de uno partido.
inline std::string nombre_suelto(const fs::path & p) {
    std::string n = ruta_txt(p.stem());
    const size_t k = n.size();
    if (k > 15 && n.compare(k - 15, 1, "-") == 0 && n.compare(k - 9, 4, "-of-") == 0) {
        bool cifras = true;
        for (size_t i : {k - 14, k - 13, k - 12, k - 11, k - 10, k - 5, k - 4, k - 3, k - 2, k - 1})
            cifras = cifras && std::isdigit((unsigned char) n[i]);
        if (cifras) n.resize(k - 15);
    }
    return n;
}

// Los .gguf que hay en la carpeta Modelos y no están en el catálogo (los que el usuario deja ahí a mano).  De un modelo
// partido solo cuenta el primer trozo; las cabezas MTP sueltas no son modelos.
inline std::vector<fs::path> modelos_sueltos(const json & cat) {
    std::vector<fs::path> r;
    std::vector<std::string> conocidos;
    for (const auto & m : cat["modelos"])
        if (m.contains("instalado") && m["instalado"].is_object())
            for (const char * k : {"archivo", "mtp", "original"})
                if (m["instalado"].contains(k) && m["instalado"][k].is_string())
                    conocidos.push_back(normalizar(m["instalado"][k].get<std::string>()));
    for (const fs::path & dir : carpetas_modelos()) {  // 💽 (en cada disco que se haya usado)
        std::error_code ec;
        fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), fin;
        const size_t antes = r.size();
        for (; !ec && it != fin; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_regular_file(e2)) continue;
            const std::string n = minus(ruta_txt(it->path().filename()));
            if (!termina(n, ".gguf") || es_acompanante(n)) continue;
            if (contiene(n, "-of-") && !contiene(n, "-00001-of-")) continue;
            if (std::find(conocidos.begin(), conocidos.end(), normalizar(ruta_txt(it->path()))) != conocidos.end()) continue;
            r.push_back(it->path());
        }
        std::sort(r.begin() + (std::ptrdiff_t) antes, r.end());
    }
    return r;
}

inline std::string normalizar(const std::string & s) {
    std::string r;
    for (unsigned char c : s)
        if (std::isalnum(c)) r += (char) std::tolower(c);
    return r;
}

inline json * buscar_entrada(json & cat, const std::string & nombre) {
    const std::string n = normalizar(nombre);
    for (auto & m : cat["modelos"])
        if (normalizar(m.value("id", "")) == n || normalizar(m.value("nombre", "")) == n) return &m;
    for (auto & m : cat["modelos"]) {  // por el repo, con o sin el usuario delante
        const std::string repo = m.value("repo", "");
        if (repo.empty()) continue;
        if (normalizar(repo) == n || normalizar(repo.substr(repo.find('/') + 1)) == n) return &m;
    }
    return nullptr;
}

// ------------------------------------------------------------------ Hugging Face (con curl, que traen Windows 10+, macOS y Linux)
inline std::string hf_base() {
    if (const char * e = std::getenv("HF_ENDPOINT"); e && *e) return e;
    return "https://huggingface.co";
}

inline std::string url_codificar(const std::string & s, bool deja_barras) {
    std::string r;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || (deja_barras && c == '/')) r += (char) c;
        else r += fmt("%%%02X", c);
    }
    return r;
}

inline std::vector<std::string> args_curl() {
    std::vector<std::string> a = {"curl", "-L", "--fail", "-A", "cece-local-ai-run"};
    const char * tok = std::getenv("HF_TOKEN");
    if (tok && *tok) {
        a.push_back("-H");
        a.push_back(std::string("Authorization: Bearer ") + tok);
    }
    return a;
}

// Con prisa (al abrir un modelo): si la red falla no se insiste, y lo que se quedó a medias sigue otro día por donde iba.
inline thread_local bool g_con_prisa = false;
struct PocaPaciencia {
    explicit PocaPaciencia(bool si) : antes_(g_con_prisa) { g_con_prisa = si; }
    ~PocaPaciencia() { g_con_prisa = antes_; }
    bool antes_;
};

inline bool hf_json(const std::string & url, json & out, std::string & err) {
    const fs::path tmp = carpeta_datos() / "tmp" / fmt("api-%llu.json", (unsigned long long) std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ec;
    fs::create_directories(tmp.parent_path(), ec);
    auto a = args_curl();
    for (const char * x : {"-sS", "--max-time", g_con_prisa ? "12" : "60", "-o"}) a.push_back(x);
    a.push_back(ruta_txt(tmp));
    a.push_back(url);
    const int rc = ejecutar(a);
    std::string txt;
    const bool leido = leer_archivo(tmp, txt);
    fs::remove(tmp, ec);
    if (rc != 0 || !leido) {
        err = rc == -1 ? "I can't find `curl` (it's needed to download)" : fmt("Hugging Face didn't answer (curl %d)", rc);
        return false;
    }
    try {
        out = json::parse(txt);
    } catch (const std::exception & e) {
        err = std::string("invalid answer: ") + e.what();
        return false;
    }
    return true;
}

struct RepoEncontrado {
    std::string id;
    long long descargas = 0;
    double puntos = 0;
};

// Repos GGUF que encajan con el texto, los mejores primero.
inline std::vector<RepoEncontrado> hf_buscar(const std::string & texto, std::string & err, int limite = 30) {
    std::vector<RepoEncontrado> r;
    json j;
    const std::string url = hf_base() + "/api/models?search=" + url_codificar(texto, false) +
                            "&filter=gguf&sort=downloads&direction=-1&limit=" + std::to_string(limite);
    if (!hf_json(url, j, err) || !j.is_array()) return r;
    const std::string q = normalizar(texto);
    static const char * conocidos[] = {"unsloth/", "bartowski/", "ggml-org/", "lmstudio-community/", "mradermacher/",
                                       "ista-daslab/", "qwen/", "deepseek-ai/", "moonshotai/"};
    for (const auto & m : j) {
        RepoEncontrado e;
        e.id = m.value("id", m.value("modelId", ""));
        if (e.id.empty()) continue;
        e.descargas = m.value("downloads", 0LL);
        const std::string nid = normalizar(e.id.substr(e.id.find('/') + 1));
        e.puntos = std::log10(1.0 + (double) e.descargas);
        if (contiene(nid, q)) e.puntos += 4;              // el nombre buscado está entero en el repo
        if (contiene(nid, q + "gguf") || nid == q + "gguf") e.puntos += 2;
        for (const char * c : conocidos)
            if (empieza(minus(e.id), c)) e.puntos += 3;   // cuantizadores de confianza
        r.push_back(e);
    }
    std::sort(r.begin(), r.end(), [](const auto & a, const auto & b) { return a.puntos > b.puntos; });
    return r;
}

struct ArchivoRepo {
    std::string ruta;
    uint64_t bytes = 0;
};

inline bool hf_archivos(const std::string & repo, std::vector<ArchivoRepo> & out, std::string & err) {
    json j;
    if (!hf_json(hf_base() + "/api/models/" + url_codificar(repo, true) + "?blobs=true", j, err)) return false;
    if (!j.contains("siblings")) {
        err = "the repo has no files";
        return false;
    }
    for (const auto & s : j["siblings"]) {
        ArchivoRepo a;
        a.ruta = s.value("rfilename", "");
        a.bytes = s.value("size", 0ULL);
        if (s.contains("lfs") && s["lfs"].is_object()) a.bytes = s["lfs"].value("size", a.bytes);
        if (!a.ruta.empty()) out.push_back(a);
    }
    return true;
}

// ------------------------------------------------------------------ cuantizaciones
struct Cuant {
    std::string nombre;  // UD-Q4_K_XL, IQ3_XXS...
    uint64_t bytes = 0;
    std::vector<std::string> archivos;  // en el repo, la parte 1 primero
};

inline std::string etiqueta_cuant(const std::string & ruta_repo) {
    static const std::regex re(
        R"((UD-)?(IQ[1-4]_(XXS|XS|NL|S|M)|Q[1-8]_K(_(XL|L|M|S))?|Q[1-8]_[01]|MXFP4(_MOE)?|NVFP4|TQ[12]_0|BF16|F16|F32))",
        std::regex::icase);
    // El nombre del archivo manda; si no dice nada, la carpeta (repos que guardan cada cuant en su carpeta).
    const std::string base = ruta_repo.substr(ruta_repo.rfind('/') == std::string::npos ? 0 : ruta_repo.rfind('/') + 1);
    std::string mejor;
    for (const std::string & s : {base, ruta_repo}) {
        auto it = std::sregex_iterator(s.begin(), s.end(), re);
        for (; it != std::sregex_iterator(); ++it) mejor = (*it)[0].str();  // la última coincidencia es la buena
        if (!mejor.empty()) break;
    }
    std::string up;
    for (char c : mejor) up += (char) std::toupper((unsigned char) c);
    return up;
}

inline double bits_cuant(const std::string & c) {
    const std::string s = empieza(c, "UD-") ? c.substr(3) : c;
    // Sin etiqueta reconocible ("GGUF": un único archivo sin cuantización en el nombre): se supone ~4,5 bits para
    // que se pueda elegir (antes daba un número absurdo y el repo no se podía instalar).
    const bool q = s.size() >= 2 && (s[0] == 'Q' || (s[0] == 'I' && s.size() >= 3 && s[1] == 'Q'));
    if (s == "F32") return 32;
    if (s == "BF16" || s == "F16") return 16;
    if (empieza(s, "MXFP4")) return 4.25;
    if (s == "NVFP4") return 4.5;
    if (empieza(s, "TQ1")) return 1.7;
    if (empieza(s, "TQ2")) return 2.1;
    if (!q) return 4.5;
    const bool iq = empieza(s, "IQ");
    const char d = iq ? s[2] : s[1];
    if (d < '1' || d > '8') return 4.5;
    const double base = d - '0';
    return base + (iq ? 0.1 : 0.5);
}

inline std::vector<Cuant> agrupar_cuant(const std::vector<ArchivoRepo> & archivos) {
    std::map<std::string, Cuant> g;
    for (const auto & a : archivos) {
        const std::string n = minus(a.ruta);
        if (!termina(n, ".gguf")) continue;
        if (es_acompanante(n)) continue;  // (mmproj, MTP suelto, borradores DFlash/EAGLE3/DSpark: no son el modelo)
        std::string e = etiqueta_cuant(a.ruta);
        if (e.empty()) e = "GGUF";
        auto & c = g[e];
        c.nombre = e;
        c.bytes += a.bytes;
        c.archivos.push_back(a.ruta);
    }
    std::vector<Cuant> r;
    for (auto & [k, c] : g) {
        std::sort(c.archivos.begin(), c.archivos.end());
        r.push_back(c);
    }
    std::sort(r.begin(), r.end(), [](const Cuant & a, const Cuant & b) { return a.bytes < b.bytes; });
    return r;
}

// La mayor que quepa en la memoria rápida (VRAM + RAM); si ninguna cabe, la más pequeña (irá desde el SSD).
inline const Cuant * elegir_cuant(const std::vector<Cuant> & cs, const Equipo & e, uint64_t disco, const std::string & pedida,
                                  bool & desde_ssd, std::string & motivo) {
    desde_ssd = false;
    if (cs.empty()) { motivo = "there are no GGUF files"; return nullptr; }
    if (!pedida.empty()) {
        const std::string p = minus(pedida);
        for (const auto & c : cs)
            if (minus(c.nombre) == p || minus(c.nombre) == "ud-" + p) {
                motivo = "the one you asked for";
                return &c;
            }
        motivo = "there's no quantization " + pedida;
        return nullptr;
    }
    const double ram = (double) e.ram_libre * 0.85;
    const double rapida = (e.memoria_unificada ? ram : ram + (double) e.vram_libre()) - 1.5e9;
    const Cuant * mejor = nullptr;
    for (const auto & c : cs) {
        if ((double) c.bytes * 1.03 > (double) disco) continue;
        if (bits_cuant(c.nombre) > 8.6) continue;  // BF16/F32 no compensan
        if ((double) c.bytes <= rapida) mejor = &c;  // van ordenadas de menor a mayor
    }
    if (mejor) {
        motivo = fmt("the biggest that fits in your fast memory (%s)", gb((uint64_t) std::max(0.0, rapida)).c_str());
        return mejor;
    }
    for (const auto & c : cs)
        if ((double) c.bytes * 1.03 <= (double) disco && bits_cuant(c.nombre) <= 8.6) {
            desde_ssd = true;
            motivo = "none fits in VRAM + RAM: the smallest, and the rest will be read from the SSD";
            return &c;
        }
    for (const auto & c : cs)
        if ((double) c.bytes * 1.03 <= (double) disco) {  // (el repo solo lo tiene sin comprimir)
            desde_ssd = (double) c.bytes > rapida;
            motivo = "the repo only has it uncompressed";
            return &c;
        }
    motivo = fmt("no disk space (%s left)", gb(disco).c_str());
    return nullptr;
}

// ------------------------------------------------------------------ descarga
// 🔁 Una descarga grande dura horas: si se corta la red (el Wi-Fi, el PC que se durmió, el servidor…) espera y sigue sola
// por donde iba.  Se hace aquí y no con --retry de curl: curl no reintenta una conexión cortada (56) y, cuando reintenta,
// tira lo que bajó en ese intento.  Se rinde si no avanza nada en unos 40 minutos, o si el fallo no se arregla esperando.
inline bool g_barra = false;  // (--progreso: el panel lee el avance aunque no haya terminal)
inline bool bajar_a_parte(std::vector<std::string> a, const std::string & url, const fs::path & parte, uint64_t esperado, std::string & err) {
    const auto tam = [&]() -> uint64_t {
        std::error_code e;
        const auto n = fs::file_size(parte, e);
        return e ? 0 : (uint64_t) n;
    };
    // (--speed-*: una conexión muerta que no se cierra cuenta como cortada al minuto)
    a.push_back(g_color || g_barra ? "-#" : "-sS");  // (la barra, solo en una terminal o para el panel: en un registro son miles de líneas)
    for (const char * x : {"-C", "-", "--connect-timeout", "30", "--speed-limit", "1000", "--speed-time", "60", "-o"}) a.push_back(x);
    a.push_back(ruta_txt(parte));
    fs::path cabeceras = parte;  // lo que contesta el servidor: para distinguir un 404 de un fallo pasajero
    cabeceras += ".http";
    a.push_back("-D");
    a.push_back(ruta_txt(cabeceras));
    a.push_back(url);
    static const std::set<int> de_red = {5, 6, 7, 16, 18, 28, 35, 52, 55, 56, 92, 95, 96};
    const bool prueba = std::getenv("CECE_PRUEBA_SIN_ESPERA") != nullptr;
    int sin_avance = 0, del_servidor = 0;
    bool de_cero = false;
    for (;;) {
        std::error_code ec;
        const uint64_t antes = tam();
        if (esperado > 0 && antes == esperado) return true;  // ya estaba entero
        if (esperado > 0 && antes > esperado) fs::remove(parte, ec);
        int rc;
        {
            const optimizar::Despierto no_dormir;
            rc = ejecutar(a);
        }
        std::string http;
        leer_archivo(cabeceras, http);
        http.insert(0, "\n");
        fs::remove(cabeceras, ec);
        const size_t linea = http.rfind("\nHTTP/");  // (la última: puede haber redirecciones)
        const size_t hueco = linea == std::string::npos ? linea : http.find(' ', linea);
        const int codigo = hueco == std::string::npos ? 0 : std::atoi(http.c_str() + hueco);
        const uint64_t hay = tam();
        if (rc == 0 && (esperado == 0 || hay == esperado)) return true;
        if (rc == 0) rc = 18;  // (dice que bien, pero falta un trozo)
        if (rc < 0) { err = "I can't find `curl`, or the download was stopped; run it again to resume"; return false; }
        if (rc == 23) { err = "the download couldn't be written: is the disk full?"; return false; }
        if (rc == 33 && !de_cero) {  // el servidor no sabe seguir por la mitad
            de_cero = true;
            fs::remove(parte, ec);
            continue;
        }
        const bool avanzo = hay > antes;
        if (codigo == 416 && !de_cero) {  // «no hay nada a partir de ahí»: ya está entero, o lo que había no era de este archivo
            if (esperado == 0 && contiene(minus(http), fmt("bytes */%llu", (unsigned long long) hay))) return true;
            de_cero = true;
            fs::remove(parte, ec);
            continue;
        }
        if (rc == 22) {  // un error del servidor: puede ser pasajero (429, 503…) o no (401, 404)
            if (codigo == 401 || codigo == 403) {
                err = fmt("the server doesn't allow this download (HTTP %d). If the model asks you to accept its license on Hugging Face, do it and set HF_TOKEN", codigo);
                return false;
            }
            if (codigo == 404 || codigo == 410) { err = fmt("that file isn't on the server (HTTP %d)", codigo); return false; }
            if (++del_servidor > 8) { err = fmt("the server keeps failing (HTTP %d); run it again later to resume", codigo); return false; }
        } else if (de_red.count(rc) == 0) {
            err = fmt("the download failed (curl %d); run it again to resume", rc);
            return false;
        }
        if (g_con_prisa && !avanzo) { err = fmt("no connection now (curl %d)", rc); return false; }
        sin_avance = avanzo ? 0 : sin_avance + 1;
        if (sin_avance > 40) {
            err = fmt("no connection for a long time (curl %d); run it again to resume", rc);
            return false;
        }
        const int espera = std::min(60, 3 << std::min(sin_avance, 5));
        std::printf("\n   🔁 The connection was cut at %s (%s): resuming by itself in %d s…\n", gb(hay).c_str(),
                    (rc == 22 ? fmt("HTTP %d", codigo) : fmt("curl %d", rc)).c_str(), espera);
        std::fflush(stdout);
        if (!prueba) std::this_thread::sleep_for(std::chrono::seconds(espera));
    }
}

inline bool descargar_de(std::vector<std::string> a, const std::string & url, const fs::path & destino, uint64_t esperado, std::string & err) {
    std::error_code ec;
    if (fs::exists(destino, ec) && fs::file_size(destino, ec) > 0) return true;  // ya estaba
    fs::create_directories(destino.parent_path(), ec);
    fs::path parte = destino;
    parte += ".part";
    if (!bajar_a_parte(std::move(a), url, parte, esperado, err)) return false;
    fs::rename(parte, destino, ec);
    if (ec) { err = "couldn't rename " + ruta_txt(parte); return false; }
    return true;
}

// (esperado: lo que pesa según el repo, o 0 si no se sabe)
inline bool descargar(const std::string & repo, const std::string & archivo, const fs::path & destino, uint64_t esperado, std::string & err) {
    return descargar_de(args_curl(), hf_base() + "/" + url_codificar(repo, true) + "/resolve/main/" + url_codificar(archivo, true) + "?download=true",
                        destino, esperado, err);
}

inline bool descargar_url(const std::string & url, const fs::path & destino, std::string & err) {
    return descargar_de({"curl", "-L", "--fail"}, url, destino, 0, err);
}

inline uint64_t bytes_en(const std::vector<ArchivoRepo> & todos, const std::string & ruta) {
    for (const auto & f : todos) if (f.ruta == ruta) return f.bytes;
    return 0;
}

}  // namespace cece
