// catalogo.hpp - el catálogo de modelos que se actualiza solo: si un modelo no está, lo busca en Hugging Face,
// elige el GGUF que cabe en tu equipo, lo añade al catálogo y lo descarga.
#pragma once

#include "hardware.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <map>
#include <regex>

namespace cece {

using json = nlohmann::ordered_json;

// ------------------------------------------------------------------ catálogo de serie
// `repo` es el GGUF recomendado; si falla se prueban `alternativas` y después la búsqueda `buscar`.
inline json catalogo_de_serie() {
    return json::parse(R"JSON([
  {"id": "qwen3.8-27b", "nombre": "Qwen3.8 27B", "tipo": "denso 27B",
   "repo": "unsloth/Qwen3.8-27B-GGUF", "alternativas": ["bartowski/Qwen3.8-27B-GGUF"], "buscar": "Qwen3.8-27B",
   "nota": "Programación y uso general. Con 8 GB de VRAM y 16 GB de RAM entra a unos 3 bits."},
  {"id": "qwen3.5-9b", "nombre": "Qwen3.5 9B", "tipo": "denso 9B · 👁 visión", "vision": true,
   "repo": "unsloth/Qwen3.5-9B-GGUF", "alternativas": ["bartowski/Qwen_Qwen3.5-9B-GGUF"], "buscar": "Qwen3.5-9B",
   "nota": "Ve imágenes, archivos y la pantalla (modo agente). Va bien con 8 GB de VRAM o 16 GB de RAM."},
  {"id": "qwen3.5-4b", "nombre": "Qwen3.5 4B", "tipo": "denso 4B · 👁 visión", "vision": true,
   "repo": "unsloth/Qwen3.5-4B-GGUF", "alternativas": ["bartowski/Qwen_Qwen3.5-4B-GGUF"], "buscar": "Qwen3.5-4B",
   "nota": "Pequeño y con visión: para equipos modestos o para probar el modo agente."},
  {"id": "gemma-4-12b", "nombre": "Gemma 4 12B", "tipo": "denso 12B · 👁 visión", "vision": true,
   "repo": "unsloth/gemma-4-12b-it-GGUF", "alternativas": ["ggml-org/gemma-4-12b-it-GGUF"], "buscar": "gemma-4-12b-it",
   "nota": "De Google, ve imágenes. Con 12 GB de VRAM entra a 4-5 bits."},
  {"id": "qwen3-vl-8b", "nombre": "Qwen3-VL 8B", "tipo": "denso 8B · 👁 visión", "vision": true,
   "repo": "Qwen/Qwen3-VL-8B-Instruct-GGUF", "alternativas": ["unsloth/Qwen3-VL-8B-Instruct-GGUF"], "buscar": "Qwen3-VL-8B-Instruct",
   "nota": "Especialista en visión: lee capturas, documentos e interfaces."},
  {"id": "qwen3.8-flash-next", "nombre": "Qwen3.8 Flash Next", "tipo": "MoE 125B (6B activos) + tabla n-grama 51B",
   "repo": "ISTA-DASLab/Qwen3.8-Flash-Next-GSQ-RCO-GGUF", "alternativas": ["unsloth/Qwen3.8-Flash-Next-GGUF"],
   "buscar": "Qwen3.8-Flash-Next",
   "nota": "Expertos en RAM/SSD, los más usados en la GPU y la tabla n-grama leída del SSD."},
  {"id": "deepseek-v4.1-flash", "nombre": "DeepSeek V4.1 Flash", "tipo": "MoE 552B + Engram 196B",
   "repo": "unsloth/DeepSeek-V4.1-Flash-1017-GGUF", "alternativas": [], "buscar": "DeepSeek-V4.1-Flash",
   "nota": "El GGUF más pequeño ronda 250 GB: con poca RAM casi todo se lee del SSD (muy lento)."},
  {"id": "kimi-k3.1-pro", "nombre": "Kimi K3.1 Pro", "tipo": "MoE clase 3T",
   "repo": "", "alternativas": [], "buscar": "Kimi-K3.1-Pro",
   "nota": "Clase 3 billones de parámetros: los GGUF más pequeños pasan de 300 GB."},
  {"id": "kimi-k3", "nombre": "Kimi K3", "tipo": "MoE 2,8T",
   "repo": "unsloth/Kimi-K3-GGUF", "alternativas": ["DevQuasar/moonshotai.Kimi-K3-GGUF", "hudabey/Kimi-K3-GGUF"], "buscar": "Kimi-K3",
   "nota": "Igual que K3.1: enorme, pensado para mucha RAM o mucho SSD y paciencia."},
  {"id": "gpt-oss-120b", "nombre": "gpt-oss 120B", "tipo": "MoE 117B (5,1B activos)",
   "repo": "ggml-org/gpt-oss-120b-GGUF", "alternativas": ["unsloth/gpt-oss-120b-GGUF", "bartowski/openai_gpt-oss-120b-GGUF"],
   "buscar": "gpt-oss-120b",
   "nota": "Formato original MXFP4 de 62 GB: con 16 GB de VRAM + 32 GB de RAM no cabe y va a ~12 tok/s; a ~3 bits sí (cece-local-ai-run perfil 16-32)."},
  {"id": "kimi-k2.7-code", "nombre": "Kimi K2.7 Code", "tipo": "MoE 1T (32B activos)",
   "repo": "", "alternativas": [], "buscar": "Kimi-K2.7-Code",
   "nota": "Un billón de parámetros: con una RTX 5090 y 128 GB de RAM lo que sobra se lee del SSD (cece-local-ai-run perfil 5090-128)."},
  {"id": "qwen4-35b-a3b", "nombre": "Qwen4 35B-A3B", "tipo": "MoE 35B (3B activos), contexto 1M, visión",
   "repo": "unsloth/Qwen4-35B-A3B-GGUF", "alternativas": ["ggml-org/Qwen4-35B-A3B-GGUF"], "buscar": "Qwen4-35B-A3B",
   "nota": "Sale el 4-dic-2026. Con MTP opcional. Desde ~21 GB (la cuantización más baja) hasta 62 GB (8 bits)."},
  {"id": "qwen3.5-35b-a3b", "nombre": "Qwen3.5 35B-A3B", "tipo": "MoE 35B (3B activos)",
   "repo": "", "alternativas": [], "buscar": "Qwen3.5-35B-A3B",
   "nota": "Familia Qwen3.5: también 27B, 122B-A10B y 397B-A17B (usa «buscar Qwen3.5»)."},
  {"id": "qwen3.5-122b-a10b", "nombre": "Qwen3.5 122B-A10B", "tipo": "MoE 122B (10B activos)",
   "repo": "", "alternativas": [], "buscar": "Qwen3.5-122B-A10B",
   "nota": "Expertos en RAM, los más usados en la GPU."},
  {"id": "qwen3.5-397b-a17b", "nombre": "Qwen3.5 397B-A17B", "tipo": "MoE 397B (17B activos)",
   "repo": "", "alternativas": [], "buscar": "Qwen3.5-397B-A17B",
   "nota": "Muy grande: necesita mucha RAM o SSD."},
  {"id": "deepseek-v4-pro", "nombre": "DeepSeek V4 Pro", "tipo": "MoE 1,6T",
   "repo": "unsloth/DeepSeek-V4-Pro-0813-GGUF", "alternativas": ["batiai/DeepSeek-V4-Pro-GGUF", "teamblobfish/DeepSeek-V4-Pro-GGUF"], "buscar": "DeepSeek-V4-Pro",
   "nota": "1,6 billones de parámetros (mayo 2026): los GGUF más pequeños pasan de varios cientos de GB. Alguna cuantización de terceros pide un llama.cpp propio."},
  {"id": "deepseek-v4.1-pro", "nombre": "DeepSeek V4.1 Pro", "tipo": "MoE clase 1,6T",
   "repo": "", "alternativas": [], "buscar": "DeepSeek-V4.1-Pro",
   "nota": "No he encontrado todavía un GGUF publicado: se busca en Hugging Face al instalar."},
  {"id": "deepseek-v4-flash", "nombre": "DeepSeek V4 Flash", "tipo": "MoE",
   "repo": "", "alternativas": [], "buscar": "DeepSeek-V4-Flash",
   "nota": "Anterior al V4.1 Flash."},
  {"id": "deepseek-v3.2", "nombre": "DeepSeek V3.2", "tipo": "MoE 671B",
   "repo": "", "alternativas": [], "buscar": "DeepSeek-V3.2",
   "nota": "Se busca en Hugging Face al instalar."},
  {"id": "deepseek-r1", "nombre": "DeepSeek R1", "tipo": "MoE 671B, razonamiento",
   "repo": "unsloth/DeepSeek-R1-GGUF", "alternativas": [], "buscar": "DeepSeek-R1",
   "nota": "Clásico de razonamiento; también hay destilados pequeños (buscar DeepSeek-R1-Distill)."},
  {"id": "kimi-k2.6", "nombre": "Kimi K2.6", "tipo": "MoE 1T (32B activos)",
   "repo": "", "alternativas": [], "buscar": "Kimi-K2.6",
   "nota": "Se busca en Hugging Face al instalar."},
  {"id": "kimi-k2.5", "nombre": "Kimi K2.5", "tipo": "MoE 1T (32B activos)",
   "repo": "", "alternativas": [], "buscar": "Kimi-K2.5",
   "nota": "Se busca en Hugging Face al instalar."},
  {"id": "kimi-k2", "nombre": "Kimi K2", "tipo": "MoE 1T (32B activos)",
   "repo": "unsloth/Kimi-K2-Instruct-GGUF", "alternativas": [], "buscar": "Kimi-K2",
   "nota": "El primero de la serie K2."},
  {"id": "qwen3.6-35b-a3b", "nombre": "Qwen3.6 35B-A3B", "tipo": "MoE 35B (3B activos)",
   "repo": "unsloth/Qwen3.6-35B-A3B-GGUF", "alternativas": [], "buscar": "Qwen3.6-35B-A3B",
   "nota": "MoE pequeño: el que mejor corre en equipos modestos."}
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
        const std::string viejo = ruta_txt(carpeta_datos() / "modelos"), nuevo = ruta_txt(carpeta_modelos());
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
    std::error_code ec;
    fs::recursive_directory_iterator it(carpeta_modelos(), fs::directory_options::skip_permission_denied, ec), fin;
    for (; !ec && it != fin; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        const std::string n = minus(ruta_txt(it->path().filename()));
        if (!termina(n, ".gguf") || es_acompanante(n)) continue;
        if (contiene(n, "-of-") && !contiene(n, "-00001-of-")) continue;
        if (std::find(conocidos.begin(), conocidos.end(), normalizar(ruta_txt(it->path()))) != conocidos.end()) continue;
        r.push_back(it->path());
    }
    std::sort(r.begin(), r.end());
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

inline bool hf_json(const std::string & url, json & out, std::string & err) {
    const fs::path tmp = carpeta_datos() / "tmp" / fmt("api-%llu.json", (unsigned long long) std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ec;
    fs::create_directories(tmp.parent_path(), ec);
    auto a = args_curl();
    for (const char * x : {"-sS", "--max-time", "60", "-o"}) a.push_back(x);
    a.push_back(ruta_txt(tmp));
    a.push_back(url);
    const int rc = ejecutar(a);
    std::string txt;
    const bool leido = leer_archivo(tmp, txt);
    fs::remove(tmp, ec);
    if (rc != 0 || !leido) {
        err = rc == -1 ? "no encuentro `curl` (hace falta para descargar)" : fmt("Hugging Face no respondió (curl %d)", rc);
        return false;
    }
    try {
        out = json::parse(txt);
    } catch (const std::exception & e) {
        err = std::string("respuesta inválida: ") + e.what();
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
        err = "el repo no tiene archivos";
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
    if (cs.empty()) { motivo = "no hay archivos GGUF"; return nullptr; }
    if (!pedida.empty()) {
        const std::string p = minus(pedida);
        for (const auto & c : cs)
            if (minus(c.nombre) == p || minus(c.nombre) == "ud-" + p) {
                motivo = "la que pediste";
                return &c;
            }
        motivo = "no existe la cuantización " + pedida;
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
        motivo = fmt("la mayor que cabe en tu memoria rápida (%s)", gb((uint64_t) std::max(0.0, rapida)).c_str());
        return mejor;
    }
    for (const auto & c : cs)
        if ((double) c.bytes * 1.03 <= (double) disco && bits_cuant(c.nombre) <= 8.6) {
            desde_ssd = true;
            motivo = "ninguna cabe en VRAM + RAM: la más pequeña, y lo que falte se leerá del SSD";
            return &c;
        }
    motivo = fmt("no hay espacio en disco (quedan %s)", gb(disco).c_str());
    return nullptr;
}

// ------------------------------------------------------------------ descarga
inline bool descargar(const std::string & repo, const std::string & archivo, const fs::path & destino, std::string & err) {
    std::error_code ec;
    if (fs::exists(destino, ec) && fs::file_size(destino, ec) > 0) return true;  // ya estaba
    fs::create_directories(destino.parent_path(), ec);
    fs::path parte = destino;
    parte += ".part";
    auto a = args_curl();
    for (const char * x : {"-#", "-C", "-", "--retry", "5", "--retry-delay", "3", "-o"}) a.push_back(x);
    a.push_back(ruta_txt(parte));
    a.push_back(hf_base() + "/" + url_codificar(repo, true) + "/resolve/main/" + url_codificar(archivo, true) + "?download=true");
    const int rc = ejecutar(a);
    if (rc != 0) {
        err = rc == -1 ? "no encuentro `curl`" : fmt("la descarga falló (curl %d); vuelve a ejecutar para continuarla", rc);
        return false;
    }
    fs::rename(parte, destino, ec);
    if (ec) { err = "no se pudo renombrar " + ruta_txt(parte); return false; }
    return true;
}

inline bool descargar_url(const std::string & url, const fs::path & destino, std::string & err) {
    std::error_code ec;
    if (fs::exists(destino, ec) && fs::file_size(destino, ec) > 0) return true;  // ya estaba
    fs::create_directories(destino.parent_path(), ec);
    fs::path parte = destino;
    parte += ".part";
    std::vector<std::string> a = {"curl", "-L", "--fail", "-#", "-C", "-", "--retry", "5", "--retry-delay", "3", "-o", ruta_txt(parte), url};
    const int rc = ejecutar(a);
    if (rc != 0) {
        err = rc == -1 ? "no encuentro `curl`" : fmt("la descarga falló (curl %d); vuelve a ejecutar para continuarla", rc);
        return false;
    }
    fs::rename(parte, destino, ec);
    if (ec) { err = "no se pudo renombrar " + ruta_txt(parte); return false; }
    return true;
}

}  // namespace cece
