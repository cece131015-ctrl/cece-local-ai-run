// proveedores.hpp - ☁️ las empresas de IA que se usan por API key: cuáles hay, su clave y su modelo.
//
// Hay una lista de siempre y, además, las tuyas: cualquier servidor que hable como OpenAI, Anthropic o Google (una pasarela, un
// LM Studio de otro equipo, una empresa que aquí no sale…).  Las tuyas van en UserAndChats/proveedores.json.
#pragma once

#include "motor.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace cece {

enum class FormaApi { OpenAI, Anthropic, Google };

struct Proveedor {
    const char * id;
    const char * nombre;
    FormaApi forma;
    const char * url;          // dirección base
    const char * clave1;       // variables de entorno de la clave
    const char * clave2;
    const char * var_url;      // variable de entorno que cambia la dirección base (proxies, pasarelas, pruebas)
    const char * modelo;       // el de siempre
    int contexto;              // tokens de contexto que se cuentan por defecto
    int max_salida;            // tope de tokens de salida que se pide
    bool pago = false;         // solo de pago: «Cloud Auto» no la usa sin que lo digas
    const char * consigue = "";  // la página donde se saca la clave
    bool propio = false;       // añadida por ti (UserAndChats/proveedores.json)
};

inline const Proveedor * proveedores(size_t & n) {
    static const Proveedor t[] = {
        {"openai", "OpenAI", FormaApi::OpenAI, "https://api.openai.com/v1", "OPENAI_API_KEY", "", "OPENAI_BASE_URL", "gpt-5.5", 400000, 128000, true,
         "https://platform.openai.com/api-keys"},
        {"anthropic", "Anthropic", FormaApi::Anthropic, "https://api.anthropic.com/v1", "ANTHROPIC_API_KEY", "", "ANTHROPIC_BASE_URL",
         "claude-sonnet-5-5", 200000, 128000, true, "https://console.anthropic.com/settings/keys"},
        {"google", "Google (Gemini)", FormaApi::Google, "https://generativelanguage.googleapis.com/v1beta", "GEMINI_API_KEY", "GOOGLE_API_KEY",
         "GEMINI_BASE_URL", "gemini-3.1-pro-preview", 1000000, 65536, false, "https://aistudio.google.com/apikey"},
        {"kimi", "Kimi (Moonshot)", FormaApi::OpenAI, "https://api.moonshot.ai/v1", "MOONSHOT_API_KEY", "KIMI_API_KEY", "MOONSHOT_BASE_URL",
         "kimi-k3", 262144, 65536, true, "https://platform.moonshot.ai/console/api-keys"},
        {"deepseek", "DeepSeek", FormaApi::OpenAI, "https://api.deepseek.com", "DEEPSEEK_API_KEY", "", "DEEPSEEK_BASE_URL", "deepseek-v4-pro",
         128000, 65536, true, "https://platform.deepseek.com/api_keys"},
        {"groq", "Groq", FormaApi::OpenAI, "https://api.groq.com/openai/v1", "GROQ_API_KEY", "", "GROQ_BASE_URL", "openai/gpt-oss-120b", 131072, 32768, false,
         "https://console.groq.com/keys"},
        // Las que vienen hablan todas como OpenAI.  Sin modelo puesto: se elige el mejor de los que ve tu clave.
        {"cerebras", "Cerebras", FormaApi::OpenAI, "https://api.cerebras.ai/v1", "CEREBRAS_API_KEY", "", "CEREBRAS_BASE_URL", "", 65536, 32768, false,
         "https://cloud.cerebras.ai"},
        {"mistral", "Mistral", FormaApi::OpenAI, "https://api.mistral.ai/v1", "MISTRAL_API_KEY", "", "MISTRAL_BASE_URL", "", 128000, 32768, false,
         "https://console.mistral.ai/api-keys"},
        {"openrouter", "OpenRouter", FormaApi::OpenAI, "https://openrouter.ai/api/v1", "OPENROUTER_API_KEY", "", "OPENROUTER_BASE_URL", "", 128000, 32768, false,
         "https://openrouter.ai/keys"},
        {"nvidia", "NVIDIA", FormaApi::OpenAI, "https://integrate.api.nvidia.com/v1", "NVIDIA_API_KEY", "", "NVIDIA_BASE_URL", "", 128000, 32768, false,
         "https://build.nvidia.com"},
        {"cohere", "Cohere", FormaApi::OpenAI, "https://api.cohere.ai/compatibility/v1", "COHERE_API_KEY", "CO_API_KEY", "COHERE_BASE_URL", "", 128000, 8192, false,
         "https://dashboard.cohere.com/api-keys"},
        {"zai", "Z.ai (GLM)", FormaApi::OpenAI, "https://api.z.ai/api/paas/v4", "ZAI_API_KEY", "ZHIPU_API_KEY", "ZAI_BASE_URL", "", 128000, 32768, false,
         "https://z.ai/manage-apikey/apikey-list"},
        {"huggingface", "Hugging Face", FormaApi::OpenAI, "https://router.huggingface.co/v1", "HF_TOKEN", "", "HF_ROUTER_BASE_URL", "", 128000, 32768, false,
         "https://huggingface.co/settings/tokens"},
        {"opencode", "OpenCode Zen", FormaApi::OpenAI, "https://opencode.ai/zen/v1", "OPENCODE_API_KEY", "", "OPENCODE_BASE_URL", "", 128000, 32768, false,
         "https://opencode.ai/auth"},
        {"ollama-cloud", "Ollama Cloud", FormaApi::OpenAI, "https://ollama.com/v1", "OLLAMA_API_KEY", "", "OLLAMA_CLOUD_BASE_URL", "", 128000, 32768, false,
         "https://ollama.com/settings/keys"},
        {"siliconflow", "SiliconFlow", FormaApi::OpenAI, "https://api.siliconflow.com/v1", "SILICONFLOW_API_KEY", "", "SILICONFLOW_BASE_URL", "", 128000, 32768, true,
         "https://cloud.siliconflow.com/account/ak"},
        {"xai", "xAI (Grok)", FormaApi::OpenAI, "https://api.x.ai/v1", "XAI_API_KEY", "", "XAI_BASE_URL", "", 128000, 32768, true,
         "https://console.x.ai"},
    };
    n = sizeof t / sizeof t[0];
    return t;
}

// ------------------------------------------------------------------ las tuyas
// UserAndChats/proveedores.json: {"mi-servidor": {"nombre", "url", "forma": openai|anthropic|google, "contexto"}}
struct ProveedorPropio {
    std::string id, nombre, url, variable;
    Proveedor p{};
    bool quitado = false;  // (otros guardan su puntero: no se borra, se esconde)
};
inline std::recursive_mutex & mu_propios() { static std::recursive_mutex m; return m; }
inline fs::path ruta_propios() { return carpeta_usuario() / "proveedores.json"; }

inline const char * nombre_forma(FormaApi f) { return f == FormaApi::Anthropic ? "anthropic" : f == FormaApi::Google ? "google" : "openai"; }

// ¿Vale como nombre corto?  Tres letras o más (una sola sería un disco: «C:\\…») y que no sea ya de otra cosa.
inline bool id_de_proveedor_vale(const std::string & id) {
    if (id.size() < 3 || id.size() > 32 || id.front() == '-' || id.back() == '-') return false;
    for (char c : id) if (!(std::islower((unsigned char) c) || std::isdigit((unsigned char) c) || c == '-')) return false;
    for (const char * x : {"http", "https", "file", "gguf", "agente", "agent", "auto", "cloud", "magnitude", "gigant", "localmaxxer", "gpt", "chatgpt", "claude", "gemini", "moonshot", "ollama", "local", "voice"})
        if (id == x) return false;
    size_t n = 0;
    const Proveedor * t = proveedores(n);
    for (size_t i = 0; i < n; ++i) if (id == t[i].id) return false;
    return true;
}
inline std::string id_de_nombre(const std::string & nombre) {
    std::string r;
    for (char c : minus(nombre)) {
        if (std::isalnum((unsigned char) c) && (unsigned char) c < 128) r += c;
        else if (!r.empty() && r.back() != '-') r += '-';
    }
    while (!r.empty() && r.back() == '-') r.pop_back();
    if (r.size() > 24) r.resize(24);
    while (!r.empty() && r.back() == '-') r.pop_back();
    if (!id_de_proveedor_vale(r)) r = "my-" + (r.empty() ? std::string("ai") : r);
    return r;
}
// La dirección base, tal como se copia de la documentación (quizá con «/chat/completions» detrás).  Vacía si no vale.
inline std::string limpiar_url_api(std::string u) {
    u = recortar(u);
    if (!u.empty() && u.find("://") == std::string::npos) u = (empieza(u, "localhost") || empieza(u, "127.") || empieza(u, "192.168.") || empieza(u, "10.") ? "http://" : "https://") + u;
    if (const size_t q = u.find_first_of("?#"); q != std::string::npos) u.resize(q);
    const auto quitar = [&](const std::string & f) {
        while (!u.empty() && u.back() == '/') u.pop_back();
        if (u.size() > f.size() && u.compare(u.size() - f.size(), f.size(), f) == 0) u.resize(u.size() - f.size());
    };
    for (const char * f : {"/chat/completions", "/completions", "/responses", "/messages", "/models"}) quitar(f);
    quitar("/");
    if (!empieza(u, "https://") && !empieza(u, "http://")) return "";
    const size_t h = u.find("://") + 3, fin = std::min(u.find('/', h), u.size());
    if (fin <= h || u.size() > 300) return "";
    for (unsigned char c : u) if (c <= ' ' || c >= 127 || c == '"' || c == '\\' || c == '@') return "";
    return u;
}

inline std::deque<ProveedorPropio> & propios() {
    static std::deque<ProveedorPropio> v;
    static bool leido = false;
    std::lock_guard<std::recursive_mutex> l(mu_propios());
    if (leido) return v;
    leido = true;
    std::string t;
    if (!leer_archivo(ruta_propios(), t)) return v;
    const auto j = nlohmann::ordered_json::parse(t, nullptr, false);
    if (!j.is_object()) return v;
    for (const auto & [id, x] : j.items()) {
        if (!x.is_object() || !id_de_proveedor_vale(id)) continue;
        try {
            ProveedorPropio & y = v.emplace_back();
            y.id = id;
            y.nombre = x.value("nombre", id);
            y.url = limpiar_url_api(x.value("url", std::string()));
            const std::string f = x.value("forma", std::string("openai"));
            y.p.forma = f == "anthropic" ? FormaApi::Anthropic : f == "google" ? FormaApi::Google : FormaApi::OpenAI;
            y.p.contexto = std::clamp(x.value("contexto", 128000), 2048, 10000000);
            y.p.max_salida = 32768;
            y.quitado = y.url.empty();
        } catch (...) { v.back().quitado = true; }
    }
    for (auto & y : v) {
        y.p.id = y.id.c_str(); y.p.nombre = y.nombre.c_str(); y.p.url = y.url.c_str();
        y.p.clave1 = y.p.clave2 = y.p.var_url = y.p.modelo = y.p.consigue = "";
        y.p.propio = true;
    }
    return v;
}
inline bool guardar_propios() {
    nlohmann::ordered_json j = nlohmann::ordered_json::object();
    for (const auto & y : propios())
        if (!y.quitado) j[y.id] = {{"nombre", y.nombre}, {"url", y.url}, {"forma", nombre_forma(y.p.forma)}, {"contexto", y.p.contexto}};
    return escribir_archivo(ruta_propios(), j.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
}
// Añade una (o cambia la dirección de una tuya que ya estaba).
inline const Proveedor * anadir_propio(const std::string & nombre_in, const std::string & url_in, const std::string & forma, int contexto, std::string & err) {
    const std::string nombre = recortar(nombre_in), url = limpiar_url_api(url_in);
    if (nombre.empty() || nombre.size() > 60) { err = "give it a name (60 characters at most)"; return nullptr; }
    if (url.empty()) { err = "that address isn't valid: paste the base URL, like https://api.example.com/v1"; return nullptr; }
    std::lock_guard<std::recursive_mutex> l(mu_propios());
    auto & v = propios();
    const std::string id = id_de_nombre(nombre);
    const FormaApi f = forma == "anthropic" ? FormaApi::Anthropic : forma == "google" ? FormaApi::Google : FormaApi::OpenAI;
    for (auto & y : v) if (y.id == id && !y.quitado && y.url == url && y.p.forma == f) return &y.p;
    for (auto & y : v) if (y.id == id) y.quitado = true;  // (el de antes puede estar en uso: el nuevo es otro)
    ProveedorPropio & y = v.emplace_back();
    y.id = id; y.nombre = nombre; y.url = url;
    y.p.id = y.id.c_str(); y.p.nombre = y.nombre.c_str(); y.p.url = y.url.c_str();
    y.p.clave1 = y.p.clave2 = y.p.var_url = y.p.modelo = y.p.consigue = "";
    y.p.forma = f;
    y.p.contexto = contexto > 0 ? std::clamp(contexto, 2048, 10000000) : 128000;
    y.p.max_salida = 32768;
    y.p.propio = true;
    if (!guardar_propios()) { y.quitado = true; err = "couldn't save it"; return nullptr; }
    return &y.p;
}
inline bool quitar_propio(const Proveedor & p) {
    std::lock_guard<std::recursive_mutex> l(mu_propios());
    for (auto & y : propios()) if (&y.p == &p) y.quitado = true;
    return guardar_propios();
}

// Las de siempre y, detrás, las tuyas.
inline std::vector<const Proveedor *> todos_los_proveedores() {
    std::vector<const Proveedor *> r;
    size_t n = 0;
    const Proveedor * t = proveedores(n);
    for (size_t i = 0; i < n; ++i) r.push_back(&t[i]);
    std::lock_guard<std::recursive_mutex> l(mu_propios());
    for (const auto & y : propios()) if (!y.quitado) r.push_back(&y.p);
    return r;
}

// ☁ «cloud:auto»: no es una empresa, sino la que mejor pueda contestar de las que tienen clave (ver uso_ia.hpp).
inline const Proveedor & proveedor_nube() {
    static const Proveedor p{"cloud", "Cloud Auto", FormaApi::OpenAI, "", "", "", "", "auto", 131072, 65536};
    return p;
}
inline bool es_nube_auto(const Proveedor * p) { return p == &proveedor_nube(); }

// «openai, anthropic, google, kimi, deepseek or groq», para los mensajes.
inline std::string lista_proveedores(const std::string & y = " or ", const std::string & coma = ", ") {
    const auto t = todos_los_proveedores();
    std::string r;
    for (size_t i = 0; i < t.size(); ++i) r += (i == 0 ? "" : i + 1 == t.size() ? y : coma) + t[i]->id;
    return r;
}

// openai, gpt, chatgpt · anthropic, claude · google, gemini · kimi, moonshot · deepseek, ds · groq
inline const Proveedor * proveedor_buscar(const std::string & q_in) {
    std::string q = minus(recortar(q_in));
    static const char * const alias[][2] = {{"gpt", "openai"}, {"chatgpt", "openai"}, {"claude", "anthropic"}, {"gemini", "google"},
                                            {"moonshot", "kimi"}, {"ds", "deepseek"}, {"nim", "nvidia"}, {"hf-router", "huggingface"}, {"zen", "opencode"},
                                            {"glm", "zai"}, {"grok", "xai"}, {"nube", "cloud"}};
    for (const auto & a : alias) if (q == a[0]) q = a[1];
    if (q.empty()) return nullptr;
    if (q == proveedor_nube().id) return &proveedor_nube();
    for (const Proveedor * p : todos_los_proveedores()) if (q == p->id) return p;
    return nullptr;
}

// ------------------------------------------------------------------ qué modelo de cada empresa
// UserAndChats/modelos-ia.json: {"groq": {"modelo": el que elegiste, "lista": los que ve tu clave, "cuando": segundos}}
inline std::mutex & mu_modelos_ia() { static std::mutex m; return m; }
inline nlohmann::ordered_json leer_modelos_ia() {
    std::string t;
    if (leer_archivo(carpeta_usuario() / "modelos-ia.json", t)) {
        nlohmann::ordered_json j = nlohmann::ordered_json::parse(t, nullptr, false);
        if (j.is_object()) return j;
    }
    return nlohmann::ordered_json::object();
}
// (Se consulta muchas veces seguidas, y una lista puede tener cientos de modelos: solo se vuelve a leer si el archivo cambió.)
struct ModelosLeidos {
    std::shared_ptr<const nlohmann::ordered_json> j;
    fs::file_time_type de{};
    uintmax_t tam = 0;
    std::mutex mu;
};
inline ModelosLeidos & modelos_leidos() { static ModelosLeidos m; return m; }
inline std::shared_ptr<const nlohmann::ordered_json> modelos_ia() {
    ModelosLeidos & m = modelos_leidos();
    const fs::path f = carpeta_usuario() / "modelos-ia.json";
    std::error_code e1, e2;
    const auto de = fs::last_write_time(f, e1);
    const auto tam = fs::file_size(f, e2);
    std::lock_guard<std::mutex> l(m.mu);
    if (!m.j || e1 || e2 || de != m.de || tam != m.tam) {
        m.j = std::make_shared<const nlohmann::ordered_json>(leer_modelos_ia());
        m.de = de;
        m.tam = tam;
    }
    return m.j;
}
template <class F> bool cambiar_modelos_ia(const Proveedor & p, F && f) {
    std::lock_guard<std::mutex> l(mu_modelos_ia());
    nlohmann::ordered_json j = leer_modelos_ia();
    if (!j.contains(p.id) || !j[p.id].is_object()) j[p.id] = nlohmann::ordered_json::object();
    f(j[p.id]);
    if (j[p.id].empty()) j.erase(p.id);
    const bool ok = escribir_archivo(carpeta_usuario() / "modelos-ia.json", j.dump(1, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
    std::lock_guard<std::mutex> l2(modelos_leidos().mu);
    modelos_leidos().j.reset();
    return ok;
}
// Cuánto vale un modelo para trabajar, por su nombre (0-100): la familia y, si lo dice, el tamaño.  Es una orientación para elegir
// entre los que ve una clave; el que elijas tú manda siempre.
inline int talento(const std::string & id) {
    const std::string m = minus(id);
    struct F { const char * nombre; int nota; };
    static const F familias[] = {
        {"claude-opus", 97}, {"claude-fable", 97}, {"gpt-5.5", 96}, {"claude-sonnet", 94}, {"gemini-3.1-pro", 94}, {"gemini-3-pro", 92}, {"gpt-5", 92}, {"kimi-k3", 92},
        {"deepseek-v4.1", 91}, {"deepseek-v4", 90}, {"glm-5", 90}, {"grok-4", 90}, {"qwen4", 88}, {"minimax-m3", 87}, {"kimi-k2", 86}, {"qwen3.8", 85}, {"muse-spark", 84},
        {"qwen3-coder", 84}, {"glm-4.7", 84}, {"mistral-large", 83}, {"devstral", 82}, {"mistral-medium", 82}, {"deepseek", 82}, {"gpt-oss-120b", 81}, {"gemini-3", 82}, {"minimax", 80},
        {"nemotron-3", 80}, {"claude-haiku", 80}, {"glm", 78}, {"gemini-2.5-pro", 80}, {"gemini", 74}, {"command-a", 76}, {"qwen3.5", 78}, {"qwen3", 74}, {"codestral", 74}, {"magistral", 74},
        {"grok", 78}, {"gpt-4.1", 76}, {"gpt-4", 72}, {"llama-4", 72}, {"gemma-4", 72}, {"gemma4", 72}, {"nemotron", 72}, {"mistral-small", 70}, {"command", 68}, {"gpt-oss", 68},
        {"llama-3.3", 68}, {"qwen", 66}, {"llama", 60}, {"mixtral", 58}, {"gemma", 58}, {"ministral", 56}, {"mistral", 58}, {"phi", 52}};
    int n = 50;
    for (const auto & f : familias) if (contiene(m, f.nombre)) { n = f.nota; break; }
    // «…-8b», «120b»: con pocos parámetros no llega a lo de su familia.
    double b = 0;
    for (size_t i = 0; i < m.size(); ++i)
        if (std::isdigit((unsigned char) m[i]) && (i == 0 || !(std::isalnum((unsigned char) m[i - 1]) || m[i - 1] == '.'))) {
            char * fin = nullptr;
            const double x = std::strtod(m.c_str() + i, &fin);
            const size_t k = (size_t) (fin - m.c_str());
            if (k < m.size() && m[k] == 'b' && (k + 1 == m.size() || !std::isalpha((unsigned char) m[k + 1]))) b = std::max(b, x);
            i = std::max(i, k > 0 ? k - 1 : 0);
        }
    if (b > 0) n = b < 5 ? std::min(n, 34) : b < 13 ? std::min(n, 48) : b < 40 ? std::min(n, 70) : n;
    for (const char * x : {"-lite", "-mini", "-nano", "-instant", "-flash", "-small", "-tiny"}) if (contiene(m, x)) { n -= 7; break; }
    for (const char * x : {"-preview", "-exp", "-base", "distill", "uncensored", "roleplay", "-math", "translate"}) if (contiene(m, x)) { n -= 4; break; }
    return std::clamp(n, 5, 100);
}
// De los que ve la clave, con cuál empezar: el mejor; en las que mezclan de pago y gratis, el mejor de los gratis.
inline bool modelo_gratis(const std::string & m) {
    const auto acaba = [&](const std::string & f) { return m.size() > f.size() && m.compare(m.size() - f.size(), f.size(), f) == 0; };
    return acaba(":free") || acaba("-free") || acaba("/free");
}
inline bool mezcla_de_pago(const Proveedor & p) { const std::string id = p.id; return id == "openrouter" || id == "opencode"; }
inline std::string mejor_modelo(const Proveedor & p, const std::vector<std::string> & lista) {
    std::string r;
    int nota = -1;
    for (const auto & m : lista) {
        const int n = talento(m) + (mezcla_de_pago(p) && modelo_gratis(m) ? 200 : 0);
        if (n > nota) { nota = n; r = m; }
    }
    return r;
}

struct ModelosDe {
    std::string modelo;               // el que se usa si no dices cuál (vacío: aún no se sabe, falta mirar la lista)
    std::vector<std::string> lista;   // los que ve tu clave y sirven para chatear
    int64_t cuando = 0;
    bool elegido = false;             // lo elegiste tú
    bool vieja() const { return std::time(nullptr) - cuando > 24 * 3600; }
};
inline ModelosDe modelos_de(const Proveedor & p) {
    ModelosDe r;
    const auto leido = modelos_ia();
    const nlohmann::ordered_json & j = *leido;
    try {
        if (j.contains(p.id)) {
            r.modelo = j[p.id].value("modelo", std::string());
            r.elegido = !r.modelo.empty();
            r.cuando = j[p.id].value("cuando", (int64_t) 0);
            if (j[p.id].contains("lista")) r.lista = j[p.id]["lista"].get<std::vector<std::string>>();
        }
    } catch (...) {}
    if (r.modelo.empty()) r.modelo = p.modelo;
    if (r.modelo.empty()) r.modelo = mejor_modelo(p, r.lista);
    return r;
}
inline std::string modelo_de(const Proveedor & p) { return modelos_de(p).modelo; }
inline bool nombre_de_modelo_vale(const std::string & m) {
    if (m.empty() || m.size() > 200) return false;
    for (unsigned char c : m) if (c <= ' ' || c == 127 || c == '"' || c == '\\') return false;
    return true;
}
inline bool elegir_modelo(const Proveedor & p, const std::string & modelo) {
    return cambiar_modelos_ia(p, [&](nlohmann::ordered_json & x) { if (modelo.empty()) x.erase("modelo"); else x["modelo"] = modelo; });
}

// La lista de la empresa trae de todo (voz, imágenes, buscadores, copias con fecha…): aquí, los de chatear.
inline bool modelo_de_chat(const Proveedor & p, const std::string & id) {
    const std::string m = minus(id);
    for (const char * x : {"embed", "whisper", "tts", "transcribe", "audio", "realtime", "image", "dall-e", "moderation", "sora", "babbage", "davinci",
                           "prompt-guard", "safeguard", "orpheus", "imagen", "veo-", "lyria", "aqa", "-live", "translate", "computer-use", "robotics",
                           "rerank", "reward", "bge-", "ocr", "flux", "stable-diffusion", "sdxl", "guard", "parakeet", "riva-", "voxtral", "-asr", "nv-clip", "retriev", "parse-"})
        if (contiene(m, x)) return false;
    if (std::string(p.id) == "openai")  // (estos solo van por su otra API, «responses» o «completions»)
        for (const char * x : {"codex", "deep-research", "instruct"}) if (contiene(m, x)) return false;
    if (std::string(p.id) == "openai" && (contiene(m, "-pro-") || (m.size() > 4 && m.compare(m.size() - 4, 4, "-pro") == 0))) return false;
    return true;
}
inline std::vector<std::string> modelos_para_chat(const Proveedor & p, const std::vector<std::string> & ids) {
    // «gpt-5.5-2026-04-23», «…-20250929» y «…-001» son copias fijas: sobran si también está el nombre sin fecha.
    auto sin_fecha = [](const std::string & m) {
        auto cola = [&](const char * f) {
            const size_t n = std::strlen(f);
            if (m.size() <= n) return false;
            for (size_t i = 0; i < n; ++i) {
                const char c = m[m.size() - n + i];
                if (f[i] == '#' ? !std::isdigit((unsigned char) c) : c != f[i]) return false;
            }
            return true;
        };
        for (const char * f : {"-####-##-##", "-########", "-###"}) if (cola(f)) return m.substr(0, m.size() - std::strlen(f));
        return std::string();
    };
    std::vector<std::string> r;
    for (const auto & m : ids) {
        if (!nombre_de_modelo_vale(m) || !modelo_de_chat(p, m)) continue;
        const std::string b = sin_fecha(m);
        if (!b.empty() && std::find(ids.begin(), ids.end(), b) != ids.end()) continue;
        if (std::find(r.begin(), r.end(), m) == r.end()) r.push_back(m);
    }
    return r;
}
// Lo que la empresa dice de cada modelo, si lo dice: cuánto contexto admite y si ve imágenes (1 sí, 0 no, -1 no lo dice).
struct DatoModelo { int ctx = 0, ve = -1; };
using DatosModelos = std::map<std::string, DatoModelo>;
inline void guardar_modelos(const Proveedor & p, const std::vector<std::string> & ids, const DatosModelos & datos = {}) {
    cambiar_modelos_ia(p, [&](nlohmann::ordered_json & x) {
        const auto lista = modelos_para_chat(p, ids);
        x["lista"] = lista;
        x["cuando"] = (int64_t) std::time(nullptr);
        nlohmann::ordered_json d = nlohmann::ordered_json::object();
        for (const auto & m : lista)
            if (const auto it = datos.find(m); it != datos.end() && (it->second.ctx > 0 || it->second.ve >= 0)) d[m] = {it->second.ctx, it->second.ve};
        if (d.empty()) x.erase("datos"); else x["datos"] = d;
    });
}
// 🏃 Para lo que hace Cece por su cuenta (el título, las notas): uno pequeño de la misma empresa.  Contesta antes y no gasta los tokens
// por minuto del que usas.  Vacío: no tiene, o no se sabe.
inline std::string modelo_de_recados(const Proveedor & p, const std::string & usado) {
    static const char * buenos[] = {"gpt-oss-20b", "flash-lite", "llama-3.1-8b", "haiku", "-nano", "-mini", "mistral-small", "ministral", "-flash", "-8b", "-9b"};
    const auto lista = modelos_de(p).lista;
    for (const char * b : buenos)
        for (const auto & m : lista) {
            if (!contiene(minus(m), b) || m == usado) continue;
            if (mezcla_de_pago(p) && !modelo_gratis(m)) continue;
            return m;
        }
    return "";
}
inline DatoModelo dato_de(const Proveedor & p, const std::string & modelo) {
    DatoModelo r;
    const auto leido = modelos_ia();
    const nlohmann::ordered_json & j = *leido;
    try {
        if (j.contains(p.id) && j[p.id].contains("datos") && j[p.id]["datos"].contains(modelo)) {
            const auto & d = j[p.id]["datos"][modelo];
            r.ctx = d.at(0).get<int>();
            r.ve = d.at(1).get<int>();
        }
    } catch (...) {}
    return r;
}
// 🖼 ¿Ve imágenes?  Lo que diga la empresa y, si no lo dice, por el nombre.
inline bool modelo_ve(const Proveedor & p, const std::string & modelo) {
    const std::string id = p.id, m = minus(modelo);
    if (id == "openai" || id == "anthropic" || id == "google") return true;
    if (const int v = dato_de(p, modelo).ve; v >= 0) return v == 1;
    const auto tiene = [&](std::initializer_list<const char *> l) { for (const char * x : l) if (contiene(m, x)) return true; return false; };
    if (id == "groq") return tiene({"qwen3.8", "muse-spark", "llama-4", "vision", "-vl"});
    if (id == "kimi") return tiene({"vision", "-vl", "k2.5", "k3"});
    if (id == "deepseek") return false;
    return tiene({"vision", "-vl", "pixtral", "llama-4", "gpt-4o", "gpt-4.1", "gpt-5", "claude", "gemini", "gemma-3", "gemma-4", "mistral-medium-3", "mistral-small-3", "muse-spark", "glm-4.6v",
                  "glm-5v", "qwen3.8", "kimi-k2.5", "kimi-k3", "grok-4"});
}

struct Destino {
    const Proveedor * prov = nullptr;
    std::string modelo;
    std::string id() const { return std::string(prov->id) + ":" + modelo; }
};

// «proveedor:modelo» (o «proveedor:» para el modelo de siempre).  Las rutas, hf:… y los modelos locales no cuadran.
inline bool destino_de_texto(const std::string & t, Destino & d) {
    const size_t i = t.find(':');
    if (i == std::string::npos) return false;
    const Proveedor * p = proveedor_buscar(t.substr(0, i));
    if (!p) return false;
    d.prov = p;
    d.modelo = recortar(t.substr(i + 1));
    if (d.modelo.empty()) d.modelo = modelo_de(*p);  // (el que elegiste para esa empresa)
    return true;
}

// ------------------------------------------------------------------ claves
inline fs::path ruta_claves() { return carpeta_usuario() / "claves.json"; }

inline nlohmann::ordered_json leer_claves() {
    std::string t;
    if (leer_archivo(ruta_claves(), t)) {
        try {
            nlohmann::ordered_json j = nlohmann::ordered_json::parse(t);
            if (j.is_object()) return j;
        } catch (...) {}
    }
    return nlohmann::ordered_json::object();
}

inline std::string clave_guardada(const Proveedor & p) {
    const nlohmann::ordered_json j = leer_claves();
    return j.contains(p.id) && j[p.id].is_string() ? j[p.id].get<std::string>() : std::string();
}

// La clave y de dónde sale: «variable NOMBRE» o «claves.json».  Vacía si no hay.
inline std::string clave_de(const Proveedor & p, std::string * origen = nullptr) {
    for (const char * v : {p.clave1, p.clave2}) {
        if (!v || !*v) continue;
        const std::string x = recortar(entorno(v));
        if (!x.empty()) {
            if (origen) *origen = std::string("variable ") + v;
            return x;
        }
    }
    const std::string g = recortar(clave_guardada(p));
    if (!g.empty() && origen) *origen = "claves.json";
    return g;
}
// ¿Se puede usar?  Con su clave; una tuya, también sin ella (un servidor de casa no la pide).
inline bool empresa_lista(const Proveedor & p) {
    if (es_nube_auto(&p)) {
        for (const Proveedor * x : todos_los_proveedores()) if (empresa_lista(*x)) return true;
        return false;
    }
    return p.propio || !clave_de(p).empty();
}

// Escribe claves.json de forma que solo lo lea el usuario (en POSIX, permisos 600 desde el primer byte).
inline bool escribir_claves(const nlohmann::ordered_json & j) {
#if !defined(_WIN32)
    const mode_t antes = umask(077);
#endif
    const bool ok = escribir_archivo(ruta_claves(), j.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
#if !defined(_WIN32)
    umask(antes);
    std::error_code ec;
    fs::permissions(ruta_claves(), fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
#endif
    return ok;
}

inline std::string enmascarar(const std::string & k) {
    if (k.size() <= 8) return "…" + std::string(k.size() > 4 ? k.substr(k.size() - 2) : "");
    return k.substr(0, 3) + "…" + k.substr(k.size() - 4);
}

}  // namespace cece
