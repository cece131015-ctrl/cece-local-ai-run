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

// ------------------------------------------------------------------ 🔗 un enlace pegado
// Lo que se pega para instalar: «gguf: https://huggingface.co/user/repo/tree/main», un enlace de Markdown
// «[título](https://…)», con <> o comillas, sin https://…  Queda el enlace (o el nombre) solo.
inline std::string limpiar_pegado(const std::string & texto) {
    std::string t = recortar(texto);
    for (bool sigue = true; sigue;) {
        sigue = false;
        for (const char * p : {"gguf:", "url:", "gguf"}) {
            const std::string q = p;
            if (!empieza(minus(t), q)) continue;
            if (q.back() != ':' && t.size() > q.size() && t[q.size()] != ' ') continue;  // («gguf-algo» es un nombre)
            t = recortar(t.substr(q.size()));
            sigue = true;
            break;
        }
    }
    const std::string m = minus(t);
    const size_t i = std::max(m.rfind("https://") == std::string::npos ? 0 : m.rfind("https://") + 1,
                              m.rfind("http://") == std::string::npos ? 0 : m.rfind("http://") + 1);
    if (i > 0) {  // (el último: en «[https://x](https://x)» es el de verdad)
        std::string u;
        int abiertos = 0;
        for (size_t k = i - 1; k < t.size(); ++k) {
            const char c = t[k];
            if ((unsigned char) c <= ' ' || c == '<' || c == '>' || c == '"' || c == '\'' || c == '`' || c == ']' || c == '[') break;
            if (c == '(') ++abiertos;
            if (c == ')' && --abiertos < 0) break;
            u += c;
        }
        while (!u.empty() && std::strchr(".,;:!", u.back())) u.pop_back();
        return u;
    }
    for (const char * h : {"huggingface.co/", "www.huggingface.co/", "hf.co/"})
        if (empieza(m, h)) return "https://" + t;
    return t;
}

inline std::string url_decodificar(const std::string & s) {
    std::string r;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char) s[i + 1]) && std::isxdigit((unsigned char) s[i + 2])) {
            r += (char) std::stoi(s.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else r += s[i];
    }
    return r;
}

// Un repo puede llevar la rama detrás: «user/repo@rama» (sin ella, main).
inline std::pair<std::string, std::string> partir_rama(const std::string & repo) {
    const size_t i = repo.find('@');
    return i == std::string::npos ? std::make_pair(repo, std::string("main")) : std::make_pair(repo.substr(0, i), repo.substr(i + 1));
}

struct EnlaceHF {
    bool es = false;        // es una página de Hugging Face
    std::string repo;       // user/repo o user/repo@rama
    std::string carpeta;    // solo lo de esa carpeta («Q4_K_M/»)
    std::string archivo;    // justo ese archivo (o el modelo partido del que es un trozo)
    std::string error;
    // El mismo enlace, sin adornos.
    std::string limpio() const {
        const auto [r, rama] = partir_rama(repo);
        std::string u = hf_base() + "/" + r;
        if (!archivo.empty()) return u + "/blob/" + rama + "/" + archivo;
        if (!carpeta.empty() || rama != "main") u += "/tree/" + rama + (carpeta.empty() ? "" : "/" + carpeta.substr(0, carpeta.size() - 1));
        return u;
    }
};

inline EnlaceHF leer_enlace_hf(const std::string & url) {
    EnlaceHF e;
    std::string resto;
    const std::string m = minus(url);
    for (const std::string & b : {minus(hf_base()), std::string("https://huggingface.co"), std::string("http://huggingface.co"),
                                  std::string("https://www.huggingface.co"), std::string("https://hf.co"), std::string("http://hf.co")})
        if (empieza(m, b) && (m.size() == b.size() || std::strchr("/?#", m[b.size()]))) { e.es = true; resto = url.substr(b.size()); break; }
    if (!e.es) return e;
    resto = resto.substr(0, resto.find('#'));
    std::string consulta;
    if (const size_t q = resto.find('?'); q != std::string::npos) { consulta = resto.substr(q + 1); resto = resto.substr(0, q); }
    std::vector<std::string> p;
    std::stringstream ss(resto);
    for (std::string x; std::getline(ss, x, '/');) if (!x.empty()) p.push_back(url_decodificar(x));
    if (p.size() >= 2 && p[0] == "api" && p[1] == "models") p.erase(p.begin(), p.begin() + 2);
    static const std::set<std::string> otras = {"datasets", "spaces", "collections", "docs", "blog", "papers", "models", "api", "learn", "settings", "join", "login"};
    if (p.empty() || otras.count(p[0])) { e.error = "that Hugging Face page isn't a model"; return e; }
    if (p.size() < 2) { e.error = "that's the page of " + p[0] + ", not of one of its models: open the model and copy its link"; return e; }
    e.repo = p[0] + "/" + p[1];
    for (const auto & x : p) if (x == ".." || x == ".") { e.error = "that link isn't valid"; return e; }
    if (p.size() >= 4 && (p[2] == "tree" || p[2] == "blob" || p[2] == "resolve" || p[2] == "raw")) {
        if (p[3] != "main") e.repo += "@" + p[3];
        std::string r;
        for (size_t i = 4; i < p.size(); ++i) r += (r.empty() ? "" : "/") + p[i];
        if (!r.empty()) {
            if (termina(minus(r), ".gguf")) e.archivo = r;
            else if (p[2] == "tree") e.carpeta = r + "/";
            // (otro archivo del repo, su README o un .safetensors: lo que se quiere es el modelo)
        }
    }
    // (al pulsar un .gguf en la página del repo, el enlace lleva ?show_file_info=archivo.gguf)
    if (const size_t i = consulta.find("show_file_info="); i != std::string::npos && e.archivo.empty()) {
        const std::string f = consulta.substr(i + 15);
        const std::string a = url_decodificar(f.substr(0, f.find('&')));
        if (termina(minus(a), ".gguf") && !contiene(a, "..")) e.archivo = a;
    }
    return e;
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
        err = rc == -1 ? "I can't find `curl` (it's needed to download)"
            : rc == 22 ? "Hugging Face doesn't show it: the name is wrong, or it's private or asks you to accept its licence (then, set HF_TOKEN)"
            : fmt("Hugging Face didn't answer (curl %d)", rc);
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

inline bool cuantizador_conocido(const std::string & id) {
    for (const char * c : {"unsloth/", "bartowski/", "ggml-org/", "lmstudio-community/", "mradermacher/", "ista-daslab/", "qwen/", "deepseek-ai/", "moonshotai/"})
        if (empieza(minus(id), c)) return true;
    return false;
}

// Repos GGUF que encajan con el texto, los mejores primero.
inline std::vector<RepoEncontrado> hf_buscar(const std::string & texto, std::string & err, int limite = 30) {
    std::vector<RepoEncontrado> r;
    json j;
    const std::string url = hf_base() + "/api/models?search=" + url_codificar(texto, false) +
                            "&filter=gguf&sort=downloads&direction=-1&limit=" + std::to_string(limite);
    if (!hf_json(url, j, err) || !j.is_array()) return r;
    const std::string q = normalizar(texto);
    for (const auto & m : j) {
        RepoEncontrado e;
        e.id = m.value("id", m.value("modelId", ""));
        if (e.id.empty()) continue;
        e.descargas = m.value("downloads", 0LL);
        const std::string nid = normalizar(e.id.substr(e.id.find('/') + 1));
        e.puntos = std::log10(1.0 + (double) e.descargas);
        if (contiene(nid, q)) e.puntos += 4;              // el nombre buscado está entero en el repo
        if (contiene(nid, q + "gguf") || nid == q + "gguf") e.puntos += 2;
        if (cuantizador_conocido(e.id)) e.puntos += 3;    // cuantizadores de confianza
        r.push_back(e);
    }
    std::sort(r.begin(), r.end(), [](const auto & a, const auto & b) { return a.puntos > b.puntos; });
    return r;
}

struct ArchivoRepo {
    std::string ruta;
    uint64_t bytes = 0;
};

inline bool hf_archivos(const std::string & repo, std::vector<ArchivoRepo> & out, std::string & err, json * ficha = nullptr) {
    json j;
    const auto [r, rama] = partir_rama(repo);
    if (!hf_json(hf_base() + "/api/models/" + url_codificar(r, true) + (rama == "main" ? "" : "/revision/" + url_codificar(rama, false)) + "?blobs=true", j, err)) return false;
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
    if (ficha) { j.erase("siblings"); *ficha = j; }
    return true;
}

// ------------------------------------------------------------------ cuantizaciones
struct Cuant {
    std::string nombre;  // UD-Q4_K_XL, IQ3_XXS...
    uint64_t bytes = 0;
    std::vector<std::string> archivos;  // en el repo, la parte 1 primero
    uint64_t bajado = 0;                // lo que ya está en el disco de una descarga a medias
    uint64_t falta() const { return bytes > bajado ? bytes - bajado : 0; }
};

inline std::string etiqueta_cuant(const std::string & ruta_repo) {
    static const std::regex re(
        R"((UD-)?(IQ[1-4]_(XXS|XS|NL|S|M)|Q[1-8]_K(_(XL|L|M|S))?|Q[1-8]_[01]|MXFP4(_MOE)?|NVFP4|TQ[12]_0|BF16|F16|F32))",
        std::regex::icase);
    // El nombre del archivo manda; si no dice nada, la carpeta (repos que guardan cada cuant en su carpeta).
    // «…-IQ2_XS-Engram-Q2_K»: la de los pesos es la primera; la otra es la de su tabla Engram.
    const auto sin_tabla = [](const std::string & x) { return x.substr(0, minus(x).rfind("-engram-")); };
    const std::string base = sin_tabla(ruta_repo.substr(ruta_repo.rfind('/') == std::string::npos ? 0 : ruta_repo.rfind('/') + 1));
    std::string mejor;
    for (const std::string & s : {base, sin_tabla(ruta_repo)}) {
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
    // Primero, cada modelo con sus trozos (…-00001-of-00007.gguf); después, el nombre.
    static const std::regex trozo(R"(-\d{5}-of-\d{5}$)", std::regex::icase);
    std::map<std::string, Cuant> modelos;  // ruta sin el trozo ni .gguf → sus archivos
    for (const auto & a : archivos) {
        const std::string n = minus(a.ruta);
        if (!termina(n, ".gguf")) continue;
        if (n.find_first_of("\\:*?\"<>|") != std::string::npos || contiene(n, "..")) continue;  // (su nombre acaba siendo una carpeta y un archivo tuyos)
        if (es_acompanante(n)) continue;  // (mmproj, MTP suelto, LoRA, borradores DFlash/EAGLE3/DSpark: no son el modelo)
        auto & c = modelos[std::regex_replace(a.ruta.substr(0, a.ruta.size() - 5), trozo, "")];
        c.bytes += a.bytes;
        c.archivos.push_back(a.ruta);
    }
    const auto base_de = [](const std::string & x) { return x.substr(x.rfind('/') == std::string::npos ? 0 : x.rfind('/') + 1); };
    // El mismo modelo repetido en la raíz y en una carpeta: uno basta (el de la raíz).
    std::map<std::string, std::string> vistos;
    for (auto it = modelos.begin(); it != modelos.end();) {
        const std::string k = base_de(it->first) + fmt(":%llu:%zu", (unsigned long long) it->second.bytes, it->second.archivos.size());
        auto [v, nuevo] = vistos.emplace(k, it->first);
        if (nuevo || it->second.bytes == 0) { ++it; continue; }
        if (contiene(v->second, "/") && !contiene(it->first, "/")) { modelos.erase(v->second); v->second = it->first; ++it; }
        else it = modelos.erase(it);
    }
    // El nombre: su cuantización.  Si varios modelos del repo comparten una (Q2_K y Q2_K-Fast), con lo que los distingue.
    std::map<std::string, std::vector<std::string>> por_nombre;
    const auto repartir = [&](const std::function<std::string(const std::string &)> & nombre) {
        std::map<std::string, std::vector<std::string>> nuevo;
        for (auto & [n, rutas] : por_nombre)
            for (const auto & x : rutas) nuevo[rutas.size() > 1 ? nombre(x) : n].push_back(x);
        por_nombre = nuevo;
    };
    for (auto & [k, c] : modelos) {
        std::string e = etiqueta_cuant(k);
        if (const size_t t = minus(base_de(k)).rfind("-engram-"); !e.empty() && t != std::string::npos) {
            const std::string cola = etiqueta_cuant(base_de(k).substr(t + 8));
            if (!cola.empty()) e += "-ENGRAM-" + cola;
        }
        por_nombre[e.empty() ? "GGUF" : e].push_back(k);
    }
    repartir([&](const std::string & x) {
        const std::string b = base_de(x), e = etiqueta_cuant(x);
        const size_t i = e.empty() ? std::string::npos : minus(b).rfind(minus(e));
        return i == std::string::npos ? b : e + b.substr(i + e.size());
    });
    repartir(base_de);
    repartir([](const std::string & x) { std::string y = x; std::replace(y.begin(), y.end(), '/', '-'); return y; });
    std::vector<Cuant> r;
    for (auto & [n, rutas] : por_nombre) {
        Cuant c = modelos[rutas[0]];
        c.nombre = n;
        std::sort(c.archivos.begin(), c.archivos.end());
        r.push_back(c);
    }
    std::sort(r.begin(), r.end(), [](const Cuant & a, const Cuant & b) { return a.bytes < b.bytes; });
    return r;
}

// Con cuánta memoria contar para un modelo que se va a quedar: la del equipo, no la que haya libre en este momento (con el
// navegador abierto tocaría siempre la peor).  Se deja sitio para el sistema y los programas, y cuenta la gráfica que un portátil
// apaga con la batería.
struct Sitio {
    double ram = 0, vram = 0;
    std::string apagada;  // la gráfica que cuenta aunque ahora no se vea
    double pesos() const { return std::max(0.0, ram + vram - 1.5e9); }  // (menos el contexto y lo del motor)
    std::string texto() const {
        return gb((uint64_t) ram) + " of RAM" + (vram > 0 ? " + " + gb((uint64_t) vram) + " of graphics card" : "") + (apagada.empty() ? "" : " (counting the " + apagada + ", which is off now)");
    }
};
inline Sitio sitio_para_modelos(const Equipo & e) {
    Sitio s;
    const double total = (double) e.ram_total;
    s.ram = std::max({(double) e.ram_libre * 0.85, total - std::max(6e9, total * 0.25), total * 0.4});
    for (const auto & g : e.gpus) if (!g.integrada) s.vram += std::max((double) g.libre, (double) g.total * 0.9);
    if (!e.gpus_a_mano || !e.gpus_que_faltan.empty())
        for (const auto & p : e.paradas) if (!p.integrada && p.vram > 0) { s.vram += (double) p.vram * 0.9; s.apagada = p.nombre; }
    return s;
}

// La mayor que quepa en la memoria rápida (VRAM + RAM); si ninguna cabe, la más pequeña (irá desde el SSD).
// `tabla`: lo que del archivo se lee del disco y no ocupa memoria (ver tabla_de).
inline const Cuant * elegir_cuant(const std::vector<Cuant> & cs, const Equipo & e, uint64_t disco, const std::string & pedida,
                                  bool & desde_ssd, std::string & motivo, uint64_t tabla = 0) {
    desde_ssd = false;
    if (cs.empty()) { motivo = "there are no GGUF files"; return nullptr; }
    if (!pedida.empty()) {
        const std::string p = minus(pedida);
        for (const auto & c : cs)
            if (minus(c.nombre) == p || minus(c.nombre) == "ud-" + p) {
                motivo = "the one you asked for";
                return &c;
            }
        for (const auto & c : cs)
            if (empieza(minus(c.nombre), p + "-")) { motivo = "the closest to the one you asked for"; return &c; }
        motivo = "there's no quantization " + pedida;
        return nullptr;
    }
    const Sitio sitio = sitio_para_modelos(e);
    const double rapida = sitio.pesos() + (double) tabla;
    const Cuant * mejor = nullptr;
    for (const auto & c : cs) {
        if ((double) c.falta() * 1.03 > (double) disco) continue;
        if (bits_cuant(c.nombre) > 8.6) continue;  // BF16/F32 no compensan
        if ((double) c.bytes <= rapida) mejor = &c;  // van ordenadas de menor a mayor
    }
    if (mejor) {
        motivo = "the best that fits in this computer: " + sitio.texto() + (tabla ? "; its table of " + gb(tabla) + " stays on the disk" : "");
        return mejor;
    }
    for (const auto & c : cs)
        if ((double) c.falta() * 1.03 <= (double) disco && bits_cuant(c.nombre) <= 8.6) {
            desde_ssd = true;
            motivo = "none fits in VRAM + RAM: the smallest, and the rest will be read from the SSD";
            return &c;
        }
    for (const auto & c : cs)
        if ((double) c.falta() * 1.03 <= (double) disco) {  // (el repo solo lo tiene sin comprimir)
            desde_ssd = (double) c.bytes > rapida;
            motivo = "the repo only has it uncompressed";
            return &c;
        }
    motivo = fmt("no disk space (%s left and the smallest needs %s)", gb(disco).c_str(), gb(cs[0].falta()).c_str());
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
    // 🤫 Cuando no hay red, se pregunta sin ruido si ya ha vuelto antes de seguir bajando (curl escribiría un error cada vez).
    std::vector<std::string> pregunta = a;
#if defined(_WIN32)
    const char * const nada = "NUL";
#else
    const char * const nada = "/dev/null";
#endif
    for (const char * x : {"-s", "-I", "--connect-timeout", "15", "--max-time", "30", "-o", nada}) pregunta.push_back(x);
    pregunta.push_back(url);
    // (--speed-*: una conexión muerta que no se cierra cuenta como cortada a los 20 segundos)
    a.push_back(g_color || g_barra ? "-#" : "-s");  // (la barra, solo en una terminal o para el panel: en un registro son miles de líneas)
    for (const char * x : {"-C", "-", "--connect-timeout", "15", "--speed-limit", "1000", "--speed-time", "20", "--keepalive-time", "15", "-o"}) a.push_back(x);
    a.push_back(ruta_txt(parte));
    fs::path cabeceras = parte;  // lo que contesta el servidor: para distinguir un 404 de un fallo pasajero
    cabeceras += ".http";
    a.push_back("-D");
    a.push_back(ruta_txt(cabeceras));
    a.push_back(url);
    static const std::set<int> de_red = {5, 6, 7, 16, 18, 28, 35, 52, 55, 56, 92, 95, 96};
    const bool prueba = std::getenv("CECE_PRUEBA_SIN_ESPERA") != nullptr;
    int sin_avance = 0, del_servidor = 0, sin_nombre = 0;
    bool de_cero = false, avisado = false;
    const auto empezo = std::chrono::steady_clock::now();
    auto ultima_vez = empezo;
    for (;;) {
        std::error_code ec;
        const uint64_t antes = tam();
        if (esperado > 0 && antes == esperado) return true;  // ya estaba entero
        if (esperado > 0 && antes > esperado) fs::remove(parte, ec);
        int rc;
        {
            const optimizar::Despierto no_dormir;
            std::vector<std::string> mas;
            // (6: no encuentra el servidor.  Si es el DNS del router lo que falla, y no Internet, se pregunta a otro)
            if (sin_nombre >= 2 && sin_nombre % 2 == 0) mas = {"--doh-url", "https://1.1.1.1/dns-query"};
            if (sin_avance >= 2 && sin_avance % 2 == 1) mas.push_back("--http1.1");
            const auto con = [&](std::vector<std::string> v) { v.insert(v.begin() + 1, mas.begin(), mas.end()); return ejecutar(v); };
            // (una de cada tres, sin preguntar: a un servidor raro que no conteste a la pregunta también se le baja)
            rc = sin_avance > 0 && sin_avance % 3 != 0 ? con(pregunta) : 0;
            if (de_red.count(rc) == 0) rc = con(a);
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
        sin_nombre = rc == 6 ? sin_nombre + 1 : 0;
        if (avanzo) { sin_avance = 0; avisado = false; ultima_vez = std::chrono::steady_clock::now(); }
        else ++sin_avance;
        if (sin_avance > 90) {
            err = fmt("no Internet for a long time (curl %d): what was downloaded is saved; run it again to go on", rc);
            return false;
        }
        // Un corte suelto no se cuenta: se sigue y ya está.  Si dura, se dice una vez (y otra cada cinco minutos), sin asustar.
        static const int pausas[] = {1, 2, 3, 5, 10, 15, 20, 30};
        const int espera = pausas[std::min(sin_avance, 7)];
        const auto parado = std::chrono::duration_cast<std::chrono::minutes>(std::chrono::steady_clock::now() - ultima_vez).count();
        if ((sin_avance >= 2 && !avisado) || (sin_avance > 2 && sin_avance % 12 == 0)) {
            avisado = true;
            std::printf("\n   📶 %s: %s are saved and the download goes on by itself when it's back%s\n",
                        rc == 22 ? fmt("The server is busy (HTTP %d)", codigo).c_str() : "There's no Internet right now", gb(hay).c_str(),
                        parado >= 2 ? fmt(" (%d minutes waiting)", (int) parado).c_str() : "");
            std::fflush(stdout);
        }
        if (!prueba) std::this_thread::sleep_for(std::chrono::seconds(espera));
    }
}

// ⚡ Cuántas conexiones a la vez para una descarga grande (los servidores limitan cada una: varias juntas llenan mejor la línea).
// Ajuste «conexiones» (1 a 16; sin él, 6).  «--conexiones» en la orden manda, y luego CECE_CONEXIONES.
inline int g_conexiones_orden = 0;  // «--conexiones N» en la orden (0: el ajuste guardado o CECE_CONEXIONES)
inline int conexiones_descarga() {
    if (g_conexiones_orden > 0) return std::clamp(g_conexiones_orden, 1, 16);
    if (const std::string e = entorno("CECE_CONEXIONES"); !e.empty()) return std::clamp(std::atoi(e.c_str()), 1, 16);
    std::string t;
    if (leer_archivo(carpeta_usuario() / "config.json", t)) try {
        const json c = json::parse(t);
        const json o = c.value("opciones", json::object());
        if (o.contains("conexiones")) {  // (se guarda como número o como texto, según quién lo ponga)
            const int n = o["conexiones"].is_number() ? o["conexiones"].get<int>() : o["conexiones"].is_string() ? std::atoi(o["conexiones"].get<std::string>().c_str()) : 0;
            if (n > 0) return std::clamp(n, 1, 16);
        }
    } catch (...) {}
    return 6;
}

// Lo que contestó el servidor, de las cabeceras que guarda curl (-D): la última respuesta (antes puede haber redirecciones).
struct RespuestaHttp {
    int codigo = 0;
    uint64_t desde = 0, total = 0;  // «Content-Range: bytes desde-hasta/total»
};
inline RespuestaHttp respuesta_http(const std::string & cabeceras) {
    RespuestaHttp r;
    std::istringstream in(cabeceras);
    for (std::string l; std::getline(in, l);) {
        if (empieza(l, "HTTP/")) {  // (al principio de la línea: «Server: BaseHTTP/0.6» no es una respuesta)
            r = RespuestaHttp{};
            const size_t hueco = l.find(' ');
            r.codigo = hueco == std::string::npos ? 0 : std::atoi(l.c_str() + hueco);
        } else if (empieza(minus(l), "content-range:")) {
            unsigned long long a = 0, b = 0, t = 0;
            if (std::sscanf(minus(l).c_str(), "content-range: bytes %llu-%llu/%llu", &a, &b, &t) == 3) { r.desde = a; r.total = t; }
        }
    }
    return r;
}

// curl sin nada que enseñar.  En Windows no hereda lo que Cece tenga abierto: varios a la vez se quedarían con los trozos de los demás
// cogidos, y no se podrían renombrar ni borrar.
inline int ejecutar_mudo(const std::vector<std::string> & args) {
#if defined(_WIN32)
    std::wstring linea;
    for (const auto & a : args) linea += (linea.empty() ? L"" : L" ") + citar(wide_de(a));
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, linea.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD codigo = 1;
    GetExitCodeProcess(pi.hProcess, &codigo);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int) codigo;
#else
    return ejecutar(args);
#endif
}

inline uint64_t tam_archivo(const fs::path & p) {
    std::error_code e;
    const auto n = fs::file_size(p, e);
    return e ? 0 : (uint64_t) n;
}
// Los archivos de una descarga por trozos a medias: «modelo.gguf.part.c2of6-123456…» (el 2 de 6 de un archivo de 123456 bytes; con
// «.PID.t» y «.PID.h», lo que curl está escribiendo y lo que contestó el servidor).
inline std::vector<fs::path> restos_de(const fs::path & parte) {
    std::vector<fs::path> v;
    std::error_code ec;
    const std::string pre = ruta_txt(parte.filename()) + ".c";
    for (fs::directory_iterator it(parte.parent_path(), ec), fin; !ec && it != fin; it.increment(ec))
        if (empieza(ruta_txt(it->path().filename()), pre)) v.push_back(it->path());
    return v;
}
// Cuánto hay ya de una descarga a medias (de una vez o por trozos).
inline uint64_t bajado_de(const fs::path & destino) {
    fs::path parte = destino;
    parte += ".part";
    uint64_t n = tam_archivo(parte);
    for (const auto & r : restos_de(parte)) if (r.extension() != ".h") n += tam_archivo(r);
    return n;
}

// Añade a `a` lo que hay en `de`, desde `salta` y como mucho `tope` bytes.  false: no se pudo escribir (disco lleno).
inline bool anadir_a(const fs::path & a, const fs::path & de, uint64_t salta, uint64_t tope) {
    std::ifstream g(de, std::ios::binary);
    std::ofstream f(a, std::ios::binary | std::ios::app);
    if (!g || !f) return false;
    g.seekg((std::streamoff) salta);
    std::vector<char> b(4 << 20);
    while (tope > 0 && g) {
        g.read(b.data(), (std::streamsize) std::min<uint64_t>(b.size(), tope));
        const auto n = g.gcount();
        if (n <= 0) break;
        if (!f.write(b.data(), n)) return false;
        tope -= (uint64_t) n;
    }
    f.flush();
    return (bool) f;
}

struct Multi {  // lo que comparten las conexiones de una descarga
    std::vector<std::string> base;
    std::string url;
    fs::path parte;
    uint64_t esperado = 0;
    bool prisa = false;
    std::atomic<bool> parar{false}, sin_rangos{false}, sin_red{false};
};

// Un trozo [desde, desde+quiere) en su propio archivo.  Sigue por donde iba (también tras cerrar el programa) y aguanta cortes.
inline bool bajar_trozo(Multi & m, const fs::path & trozo, uint64_t desde, uint64_t quiere, std::string & err) {
    static const std::set<int> de_red = {5, 6, 7, 16, 18, 28, 35, 52, 55, 56, 92, 95, 96};
    static const int pausas[] = {1, 2, 3, 5, 10, 15, 20, 30};
    const bool prueba = std::getenv("CECE_PRUEBA_SIN_ESPERA") != nullptr;
#if defined(_WIN32)
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = (unsigned long) getpid();
#endif
    std::error_code ec;
    // Lo que dejó curl en `tmp` pasa al trozo, solo si el servidor dijo que era justo lo que sigue.
    const auto recoger = [&](const fs::path & tmp, const fs::path & cab, RespuestaHttp & r) {
        std::string http;
        leer_archivo(cab, http);
        r = respuesta_http(http);
        bool bien = true;
        const uint64_t hay = tam_archivo(trozo), trae = tam_archivo(tmp);
        if (r.codigo == 206 && r.desde == desde + hay && r.total == m.esperado && trae > 0 && hay < quiere) bien = anadir_a(trozo, tmp, 0, quiere - hay);
        fs::remove(tmp, ec);
        fs::remove(cab, ec);
        return bien;
    };
    if (tam_archivo(trozo) > quiere) fs::remove(trozo, ec);
    for (const auto & r : restos_de(m.parte)) {  // (de una vez anterior, cortada)
        const std::string n = ruta_txt(r.filename());
        if (!empieza(n, ruta_txt(trozo.filename()) + ".") || r.extension() != ".t") continue;
        RespuestaHttp x;
        if (!recoger(r, ruta(ruta_txt(r).substr(0, ruta_txt(r).size() - 2) + ".h"), x)) { err = "the download couldn't be written: is the disk full?"; return false; }
    }
    const fs::path tmp = ruta(ruta_txt(trozo) + fmt(".%lu.t", pid)), cab = ruta(ruta_txt(trozo) + fmt(".%lu.h", pid));
    int sin_avance = 0, del_servidor = 0, enteros = 0, sin_nombre = 0;
    for (;;) {
        if (m.parar.load() || m.sin_rangos.load()) return false;
        const uint64_t hay = tam_archivo(trozo);
        if (hay == quiere) return true;
        std::vector<std::string> a = m.base;
        // (6: no encuentra el servidor.  Si es el DNS del router lo que falla, y no Internet, se pregunta a otro)
        if (sin_nombre >= 2 && sin_nombre % 2 == 0) for (const char * x : {"--doh-url", "https://1.1.1.1/dns-query"}) a.push_back(x);
        if (sin_avance >= 2 && sin_avance % 2 == 1) a.push_back("--http1.1");
        for (const char * x : {"-s", "--connect-timeout", "15", "--speed-limit", "1000", "--speed-time", "20", "--keepalive-time", "15"}) a.push_back(x);
        // (--max-filesize: si el servidor manda el archivo entero en vez del trozo, se corta al empezar.  El MB de más, para lo que diga una redirección)
        for (const std::string & x : {std::string("--max-filesize"), std::to_string(quiere - hay + (1u << 20)), std::string("-r"),
                                      fmt("%llu-%llu", (unsigned long long) (desde + hay), (unsigned long long) (desde + quiere - 1)),
                                      std::string("-D"), ruta_txt(cab), std::string("-o"), ruta_txt(tmp), m.url}) a.push_back(x);
        int rc;
        {
            const optimizar::Despierto no_dormir;
            rc = ejecutar_mudo(a);
        }
        RespuestaHttp r;
        const bool escrito = recoger(tmp, cab, r);
        const uint64_t ahora_hay = tam_archivo(trozo);
        if (!escrito || rc == 23) { err = "the download couldn't be written: is the disk full?"; return false; }
        if (ahora_hay == quiere) return true;
        if (rc < 0) { err = "I can't find `curl`, or the download was stopped; run it again to resume"; return false; }
        const bool avanzo = ahora_hay > hay;
        if (avanzo) sin_avance = del_servidor = enteros = sin_nombre = 0;
        else ++sin_avance;
        sin_nombre = rc == 6 ? sin_nombre + 1 : 0;
        if (rc == 22) {
            if (r.codigo == 416) { m.sin_rangos = true; return false; }
            const bool no = r.codigo == 401 || r.codigo == 403 || r.codigo == 404 || r.codigo == 410;
            if (++del_servidor > (no ? 2 : 8)) {  // (un 403 suelto puede ser un enlace firmado que caducó: se pide otro)
                err = r.codigo == 404 || r.codigo == 410 ? fmt("that file isn't on the server (HTTP %d)", r.codigo)
                    : no ? fmt("the server doesn't allow this download (HTTP %d). If the model asks you to accept its license on Hugging Face, do it and set HF_TOKEN", r.codigo)
                         : fmt("the server keeps failing (HTTP %d); run it again later to resume", r.codigo);
                return false;
            }
        } else if (rc == 63 || (!avanzo && (rc == 0 || r.codigo == 200))) {  // manda otra cosa: el archivo entero, u otro archivo
            if (++enteros >= 3) { m.sin_rangos = true; return false; }
        } else if (rc != 0 && de_red.count(rc) == 0) {
            err = fmt("the download failed (curl %d); run it again to resume", rc);
            return false;
        }
        if (m.prisa && !avanzo) { err = fmt("no connection now (curl %d)", rc); return false; }
        if (sin_avance > 90) {
            err = fmt("no Internet for a long time (curl %d): what was downloaded is saved; run it again to go on", rc);
            return false;
        }
        if (!prueba) for (int i = 0; i < 10 * pausas[std::min(sin_avance, 7)] && !m.parar.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

// ⚡ Descarga en varias conexiones: el archivo se parte y los trozos bajan a la vez.  1: ya está entero en `parte`; -1: falló (`err`; lo
// bajado queda guardado y la próxima vez sigue por ahí); 0: no se puede repartir (pequeño, sin sitio, un servidor que no sabe…).
inline int bajar_multi(const std::vector<std::string> & a, const std::string & url, const fs::path & parte, uint64_t esperado, int conexiones, std::string & err) {
    std::error_code ec;
    const char * tmin = std::getenv("CECE_MULTI_MIN");  // (para las pruebas)
    const uint64_t minimo = tmin ? (uint64_t) std::atoll(tmin) : (48ull << 20), por_trozo = tmin ? std::max<uint64_t>(1, minimo / 4) : (16ull << 20);
    // ¿Quedó a medias?  Se sigue con el mismo reparto, aunque hayas cambiado el ajuste.
    int n = 0;
    for (const auto & r : restos_de(parte)) {
        int i = 0, de = 0;
        unsigned long long total = 0;
        const std::string x = ruta_txt(r.filename()).substr(ruta_txt(parte.filename()).size());
        if (std::sscanf(x.c_str(), ".c%dof%d-%llu", &i, &de, &total) == 3 && total == esperado && de >= 2 && de <= 16 && i >= 0 && i < de && (n == 0 || n == de)) n = de;
        else fs::remove(r, ec);  // (de otro archivo, o de otro reparto)
    }
    const bool seguia = n > 0;
    if (!seguia) {
        if (esperado < minimo || conexiones < 2 || tam_archivo(parte) > 0) return 0;  // (si ya había una descarga de una sola a medias, sigue así)
        n = (int) std::min<uint64_t>((uint64_t) conexiones, esperado / por_trozo);
        if (n < 2) return 0;
        // Al juntar los trozos hace falta sitio para uno más.
        const uint64_t libre = disco_libre(parte.parent_path());
        if (libre > 0 && libre < esperado + esperado / n + (64ull << 20)) return 0;
    }
    const uint64_t t = esperado / n;
    const auto ini = [&](int i) { return (uint64_t) i * t; };
    const auto fin = [&](int i) { return i == n - 1 ? esperado : ini(i + 1); };
    const auto trozo = [&](int i) { return ruta(ruta_txt(parte) + fmt(".c%dof%d-%llu", i, n, (unsigned long long) esperado)); };
    Multi m;
    m.base = a;
    m.url = url;
    m.parte = parte;
    m.esperado = esperado;
    m.prisa = g_con_prisa;
    const auto limpiar = [&] { for (const auto & r : restos_de(parte)) fs::remove(r, ec); };
    {   // ¿Sabe el servidor mandar solo un trozo, y es este archivo?  (Se pregunta con un byte.)
        const fs::path cab = ruta(ruta_txt(parte) + ".c.h");
        std::vector<std::string> q = a;
#if defined(_WIN32)
        const char * const nada = "NUL";
#else
        const char * const nada = "/dev/null";
#endif
        for (const char * x : {"-s", "-r", "0-0", "--max-filesize", "1048576", "--connect-timeout", "15", "--max-time", "40", "-o", nada, "-D"}) q.push_back(x);
        q.push_back(ruta_txt(cab));
        q.push_back(url);
        const int rc = ejecutar_mudo(q);
        std::string http;
        leer_archivo(cab, http);
        fs::remove(cab, ec);
        const RespuestaHttp r = respuesta_http(http);
        if (rc < 0) return 0;
        const bool sabe = r.codigo == 206 && r.desde == 0 && r.total == esperado;
        const bool no_se_sabe = r.codigo == 0 || r.codigo == 429 || r.codigo >= 500;  // (sin red, u ocupado: se intenta)
        if (!sabe && !no_se_sabe) {
            if (r.codigo == 200 || r.codigo == 206) limpiar();  // (lo que hubiera ya no vale: o no sabe seguir, o el archivo es otro)
            return 0;
        }
        if (!sabe && !seguia) return 0;
    }
    const uint64_t junto = tam_archivo(parte);  // (si se cortó al juntarlos, lo que ya estaba junto)
    std::printf("%s   ⚡ %d connections at once%s%s\n", TENUE, n, seguia ? " (it goes on where it was)" : "", RESET);
    std::fflush(stdout);
    std::vector<std::string> errores((size_t) n);
    std::atomic<int> vivos{n}, malos{0};
    std::vector<std::thread> hilos;
    for (int i = 0; i < n; ++i)
        hilos.emplace_back([&, i] {
            if (junto < fin(i) && !bajar_trozo(m, trozo(i), ini(i), fin(i) - ini(i), errores[(size_t) i])) { ++malos; m.parar = true; }
            --vivos;
        });
    // El avance: en una terminal, y para el panel (que lee el «%»).
    const auto cuanto = [&] {
        uint64_t s = 0;
        for (const auto & r : restos_de(parte)) if (r.extension() != ".h") s += tam_archivo(r);
        return std::min(esperado, s + junto);
    };
    const bool ver = g_color || g_barra;
    uint64_t antes = cuanto(), ultimo = antes;
    auto t_antes = std::chrono::steady_clock::now(), t_ultimo = t_antes;
    double vel = 0;
    bool avisado = false;
    for (int k = 1; vivos.load() > 0; ++k) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (k % 10) continue;
        const uint64_t hay = cuanto();
        const auto t_hay = std::chrono::steady_clock::now();
        const double s = std::chrono::duration<double>(t_hay - t_antes).count();
        const double v = hay > antes ? (double) (hay - antes) / std::max(0.001, s) : 0;
        vel = vel == 0 ? v : 0.7 * vel + 0.3 * v;
        antes = hay;
        t_antes = t_hay;
        if (hay != ultimo) { ultimo = hay; t_ultimo = t_hay; avisado = false; }
        else if (!avisado && t_hay - t_ultimo > std::chrono::seconds(25)) {
            avisado = true;
            std::printf("\n   📶 There's no Internet right now: %s are saved and the download goes on by itself when it's back\n", gb(hay).c_str());
        }
        if (ver) {
            const double f = (double) hay / (double) esperado;
            const int queda = vel > 1000 ? (int) ((double) (esperado - hay) / vel) : -1;
            std::string b;
            for (int i = 0; i < 24; ++i) b += i < (int) (f * 24) ? '#' : '.';
            std::printf("\r   [%s] %5.1f%%  %s of %s · %.0f MB/s%s      ", b.c_str(), std::min(99.9, 100 * f), gb(hay).c_str(), gb(esperado).c_str(), vel / 1e6,
                        queda >= 0 ? fmt(" · %d:%02d left", queda / 60, queda % 60).c_str() : "");
        }
        std::fflush(stdout);
    }
    for (auto & h : hilos) h.join();
    if (ver) std::printf("\r%-90s\r", "");
    if (m.sin_rangos.load()) { limpiar(); if (junto > 0) fs::remove(parte, ec); return 0; }
    if (malos.load() > 0) {
        err = "the download was stopped; run it again to resume";
        for (const auto & e : errores) if (!e.empty()) { err = e; break; }
        return -1;
    }
    // Se juntan en orden, borrando cada trozo al pasarlo: `parte` es siempre el principio del archivo, y si se corta se sigue por ahí.
    for (int i = 0; i < n; ++i) {
        const uint64_t p = tam_archivo(parte);
        if (p < fin(i)) {
            bool bien = p >= ini(i) && tam_archivo(trozo(i)) == fin(i) - ini(i);
            if (bien && p == 0) {
                fs::remove(parte, ec);
                fs::rename(trozo(i), parte, ec);
                bien = !ec;
            } else if (bien) bien = anadir_a(parte, trozo(i), p - ini(i), fin(i) - p);
            if (!bien || tam_archivo(parte) != fin(i)) { err = "the pieces couldn't be put together: is the disk full? They are saved; run it again to finish"; return -1; }
        }
        fs::remove(trozo(i), ec);
        if (ver && esperado > (2ull << 30)) { std::printf("\r   Putting it together… %d of %d ", i + 1, n); std::fflush(stdout); }
    }
    if (ver && esperado > (2ull << 30)) std::printf("\r%-60s\r", "");
    if (tam_archivo(parte) != esperado) { fs::remove(parte, ec); err = "the file came out with another size; run it again"; return -1; }
    limpiar();
    return 1;
}

inline bool descargar_de(std::vector<std::string> a, const std::string & url, const fs::path & destino, uint64_t esperado, std::string & err) {
    std::error_code ec;
    if (fs::exists(destino, ec) && fs::file_size(destino, ec) > 0) return true;  // ya estaba
    fs::create_directories(destino.parent_path(), ec);
    fs::path parte = destino;
    parte += ".part";
    const int multi = esperado > 0 ? bajar_multi(a, url, parte, esperado, conexiones_descarga(), err) : 0;
    if (multi < 0 || (multi == 0 && !bajar_a_parte(std::move(a), url, parte, esperado, err))) return false;
    for (const auto & r : restos_de(parte)) fs::remove(r, ec);
    fs::rename(parte, destino, ec);
    if (ec) { err = "couldn't rename " + ruta_txt(parte); return false; }
    return true;
}

// (esperado: lo que pesa según el repo, o 0 si no se sabe)
inline bool descargar(const std::string & repo, const std::string & archivo, const fs::path & destino, uint64_t esperado, std::string & err) {
    const auto [r, rama] = partir_rama(repo);
    return descargar_de(args_curl(), hf_base() + "/" + url_codificar(r, true) + "/resolve/" + url_codificar(rama, false) + "/" + url_codificar(archivo, true) + "?download=true",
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
