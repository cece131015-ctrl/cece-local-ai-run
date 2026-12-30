// api_ia.hpp - 🌐 traducción entre las API de IA (OpenAI Chat Completions, OpenAI Responses y Anthropic Messages) y
// lo que entienden los motores (mensajes, instrucciones de sistema, nivel de razonamiento y herramientas).
//
// Herramientas: los modelos locales no tienen una forma común de llamar funciones, así que se describen en las
// instrucciones de sistema con el formato de Hermes/Qwen (el que más modelos abiertos conocen):
//
//   <tool_call>
//   {"name": "NOMBRE", "arguments": {...}}
//   </tool_call>
//
// y se buscan esos bloques en la respuesta.  Los resultados vuelven como <tool_response>…</tool_response>.
#pragma once

#include "chats.hpp"
#include "motor.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <cctype>
#include <cstring>
#include <memory>
#include <random>
#include <set>

namespace cece {

using jsonv = nlohmann::json;

struct HerramientaAPI {
    std::string nombre, descripcion;
    jsonv parametros = jsonv::object();
    bool libre = false;  // Responses "custom": la herramienta recibe un texto libre (se pasa como {"input": "..."})
    std::string corta;   // lo que hace, en una línea (para cuando van resumidas; vacío: la primera frase de la descripción)
};

struct LlamadaAPI {
    std::string id, nombre;
    jsonv args = jsonv::object();
    bool libre = false;
};

// Una petición ya traducida, venga de la API que venga.
struct PeticionIA {
    std::string api;               // "openai", "anthropic", "responses"
    std::string modelo;            // el que pidió el cliente
    std::string sistema;
    std::vector<Mensaje> mensajes; // user / assistant
    std::vector<HerramientaAPI> herramientas;
    std::set<std::string> pedidas; // 🧰 las que ha pedido con «mas_herramientas»
    bool sin_herramientas = false; // tool_choice "none"
    bool solo_web = false;         // sus herramientas son solo las de internet (una charla normal, no un agente que programa)
    std::string nivel;             // vacío: el de siempre
    int max_tokens = 0;
    double temp = -1, top_p = -1;
    std::vector<std::string> paradas;
    bool stream = false, con_uso = false, con_razon = false;
    std::string cambia;            // 📌 lo de las instrucciones que cambia de una charla a otra (la carpeta, la fecha, lo que recuerda): detrás de lo fijo
    std::string charla;            // el chat del panel del que es (vacío: de otro programa)
    std::string nivel_charla;      // un recado sin pensar lleva escrito el nivel de su charla (motor_remoto.hpp)
    bool recado = false;           // 🏷 el título, las notas: al acabar, la charla sigue por donde iba
    std::string usuario;           // para separar conversaciones (opcional)
    std::shared_ptr<void> sitio;   // 🚥 (el servidor) su sitio en la cola del modelo, hasta que empieza
};

inline std::string id_aleatorio(const char * prefijo, int n = 24) {
    static thread_local std::mt19937_64 g{std::random_device{}() ^ (uint64_t) std::chrono::steady_clock::now().time_since_epoch().count()};
    static const char * a = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::string r = prefijo;
    for (int i = 0; i < n; ++i) r += a[g() % 62];
    return r;
}

inline int64_t segundos_unix() {
    return (int64_t) std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

// ------------------------------------------------------------------ herramientas en el prompt
inline std::string bloque_herramientas(const std::vector<HerramientaAPI> & hs) {
    if (hs.empty()) return "";
    std::string s =
        "# Tools\n\nYou may call one or more functions to assist with the user query.\n\n"
        "You are provided with function signatures within <tools></tools> XML tags:\n<tools>\n";
    for (const auto & h : hs) {
        jsonv f = {{"type", "function"}, {"function", {{"name", h.nombre}, {"description", h.descripcion}, {"parameters", h.parametros}}}};
        s += f.dump() + "\n";
    }
    s += "</tools>\n\nFor each function call, return a json object with function name and arguments within <tool_call></tool_call> "
         "XML tags:\n<tool_call>\n{\"name\": <function-name>, \"arguments\": <args-json-object>}\n</tool_call>\n"
         "After the calls, stop and wait: the results come back inside <tool_response></tool_response>.";
    return s;
}

// La primera frase de una descripción (sin pasarse).
inline std::string primera_frase(const std::string & d_in, size_t max) {
    std::string d = d_in;
    for (char & c : d) if (c == '\n' || c == '\t') c = ' ';
    d = recortar(d);
    for (size_t i = 0; i + 1 < d.size() && i < max; ++i)
        if ((d[i] == '.' || d[i] == ';') && d[i + 1] == ' ') return d.substr(0, i);
    return d.size() <= max ? d : cortar(d, max);
}
// Una herramienta en una línea: «leer_archivo(ruta, desde?: int, accion: abrir|leer)».  Lo obligatorio, sin «?».
inline std::string firma_herramienta(const HerramientaAPI & h) {
    std::string s = h.nombre + "(";
    const jsonv & p = h.parametros;
    if (p.is_object() && p.contains("properties") && p["properties"].is_object()) {
        const auto obligatorio = [&](const std::string & k) {
            if (p.contains("required") && p["required"].is_array()) for (const auto & r : p["required"]) if (r == k) return true;
            return false;
        };
        bool primero = true;
        for (const auto & [k, v] : p["properties"].items()) {
            s += (primero ? "" : ", ") + k + (obligatorio(k) ? "" : "?");
            primero = false;
            if (!v.is_object()) continue;
            if (v.contains("enum") && v["enum"].is_array()) {
                std::string e;
                size_t n = 0;
                for (const auto & x : v["enum"]) if (++n <= 20) e += (e.empty() ? "" : "|") + (x.is_string() ? x.get<std::string>() : x.dump());
                s += ": " + e;
            } else if (v.contains("type") && v["type"].is_string() && v["type"] != "string") {
                const std::string t = v["type"].get<std::string>();
                s += t == "integer" ? ": int" : t == "boolean" ? ": bool" : ": " + t;
            }
        }
    }
    return s + ")";
}

// 🧰 Las herramientas, a la medida del sitio que hay (`max_letras`): enteras; si no caben, cada una en una línea con lo que hace; las
// de los plugins solo con su nombre (y «mas_herramientas» para verlas); y, como mucho, las `basicas`.  Leer las instrucciones
// también cuesta: un modelo de este equipo tarda minutos con las de cinco plugins, y a un plan gratis no le caben.
inline constexpr const char * kMasHerramientas = "mas_herramientas";
inline std::string bloque_a_medida(const std::vector<HerramientaAPI> & hs, size_t max_letras, int * modo = nullptr) {
    if (modo) *modo = 0;
    if (hs.empty()) return "";
    const std::string entero = bloque_herramientas(hs);
    if (entero.size() <= max_letras) return entero;
    static const std::string cab = "# Tools\n\nYou can call these tools (name(arguments): what it does; «?» = optional, the rest are text unless they say otherwise):\n";
    static const std::string pie = "\nTo call one, write a JSON object inside <tool_call></tool_call> tags, exactly like this:\n<tool_call>\n{\"name\": \"tool\", \"arguments\": {\"key\": \"value\"}}\n</tool_call>\n"
                                   "After the calls, stop and wait: the results come back inside <tool_response></tool_response>.";
    const auto de_plugin = [](const HerramientaAPI & h) { return empieza(h.nombre, "plugin_"); };
    std::string s;
    for (const size_t frase : {(size_t) 200, (size_t) 90}) {
        s = cab;
        for (const auto & h : hs) s += "- " + firma_herramienta(h) + ": " + (h.corta.empty() ? primera_frase(h.descripcion, frase) : h.corta) + "\n";
        s += pie;
        if (modo) *modo = 1;
        if (s.size() <= max_letras) return s;
    }
    // Las de los plugins, por su nombre.
    std::string otras;
    for (const auto & h : hs) if (de_plugin(h)) otras += (otras.empty() ? "" : ", ") + h.nombre;
    for (const size_t frase : {(size_t) 90, (size_t) 45}) {
        s = cab;
        for (const auto & h : hs) if (!de_plugin(h)) s += "- " + firma_herramienta(h) + ": " + (h.corta.empty() || h.corta.size() > frase * 3 ? primera_frase(h.descripcion, frase) : h.corta) + "\n";
        if (!otras.empty())
            s += std::string("- ") + kMasHerramientas + "(nombres): how to use the plugin tools (several names separated by commas). They are: " + cortar(otras, max_letras / 4) + "\n";
        s += pie;
        if (modo) *modo = 2;
        if (s.size() <= max_letras) return s;
    }
    s = cab;
    for (const auto & h : hs) if (!de_plugin(h)) s += "- " + firma_herramienta(h) + "\n";
    if (modo) *modo = 3;
    return s + pie;
}
// Lo que contesta «mas_herramientas».
inline std::string explicar_herramientas(const std::vector<HerramientaAPI> & hs, const std::string & nombres) {
    std::string r;
    for (std::string n : partir(nombres, ',')) {
        n = recortar(n);
        for (const auto & h : hs)
            if (!n.empty() && (h.nombre == n || h.nombre == "plugin_" + n)) r += h.nombre + ": " + h.descripcion + "\narguments: " + h.parametros.dump() + "\n\n";
    }
    return r.empty() ? "ERROR: there's no tool with that name." : recortar(r);
}

inline std::string texto_llamada(const std::string & nombre, const jsonv & args) {
    return "<tool_call>\n" + jsonv({{"name", nombre}, {"arguments", args}}).dump() + "\n</tool_call>";
}

inline std::string texto_resultado(const std::string & contenido) { return "<tool_response>\n" + contenido + "\n</tool_response>"; }

// Lee un objeto JSON aunque traiga texto alrededor o le falte el final.
inline bool json_de_trozo(const std::string & s, jsonv & j) {
    const size_t a = s.find('{');
    if (a == std::string::npos) return false;
    size_t b = s.rfind('}');
    while (b != std::string::npos && b > a) {
        j = jsonv::parse(s.substr(a, b - a + 1), nullptr, false);
        if (!j.is_discarded()) return true;
        b = b == 0 ? std::string::npos : s.rfind('}', b - 1);
    }
    return false;
}

// Saca las llamadas a herramientas de una respuesta; `resto` es el texto sin ellas.
inline std::vector<LlamadaAPI> extraer_llamadas(const std::string & texto, std::string & resto, const std::vector<HerramientaAPI> & hs) {
    std::vector<LlamadaAPI> r;
    resto.clear();
    static const std::pair<const char *, const char *> marcas[] = {{"<tool_call>", "</tool_call>"}, {"<herramienta>", "</herramienta>"}};
    size_t i = 0;
    while (i < texto.size()) {
        size_t mejor = std::string::npos;
        const char * ini = nullptr, * fin = nullptr;
        for (const auto & m : marcas) {
            const size_t p = texto.find(m.first, i);
            if (p != std::string::npos && p < mejor) { mejor = p; ini = m.first; fin = m.second; }
        }
        if (mejor == std::string::npos) { resto += texto.substr(i); break; }
        resto += texto.substr(i, mejor - i);
        const size_t a = mejor + std::strlen(ini);
        size_t b = texto.find(fin, a);
        const std::string cuerpo = texto.substr(a, b == std::string::npos ? std::string::npos : b - a);
        i = b == std::string::npos ? texto.size() : b + std::strlen(fin);
        jsonv j;
        if (!json_de_trozo(cuerpo, j) || !j.is_object()) { resto += texto.substr(mejor, i - mejor); continue; }
        LlamadaAPI ll;
        ll.nombre = j.value("name", j.value("nombre", std::string()));
        jsonv args = j.contains("arguments") ? j["arguments"] : j.contains("parameters") ? j["parameters"] : j.contains("args") ? j["args"] : jsonv::object();
        if (args.is_string()) {  // algunos modelos mandan los argumentos como texto JSON
            jsonv x = jsonv::parse(args.get<std::string>(), nullptr, false);
            if (!x.is_discarded()) args = x;
        }
        ll.args = args.is_null() ? jsonv::object() : args;
        if (ll.nombre.empty()) { resto += texto.substr(mejor, i - mejor); continue; }
        for (const auto & h : hs) if (h.nombre == ll.nombre) ll.libre = h.libre;
        ll.id = id_aleatorio("call_");
        r.push_back(std::move(ll));
    }
    resto = recortar(resto);
    return r;
}

// En streaming: deja pasar el texto pero se guarda lo que podría ser el principio de una llamada a herramienta (y
// corta en las secuencias de parada).  Lo de dentro de las llamadas no se enseña: se manda al final, ya interpretado.
class FiltroSalida {
  public:
    FiltroSalida(bool con_herramientas, std::vector<std::string> paradas) : herr_(con_herramientas), paradas_(std::move(paradas)) {}

    // Devuelve false si hay que parar (secuencia de parada).
    template <class F> bool meter(const std::string & trozo, F && emitir) {
        if (parado_) return false;
        if (en_llamada_) return true;
        pend_ += trozo;
        for (const auto & p : paradas_) {
            const size_t x = p.empty() ? std::string::npos : pend_.find(p);
            if (x != std::string::npos) {
                emitir(pend_.substr(0, x));
                pend_.clear();
                parado_ = true;
                parada_ = p;
                return false;
            }
        }
        if (herr_) {
            for (const char * m : {"<tool_call>", "<herramienta>"}) {
                const size_t x = pend_.find(m);
                if (x != std::string::npos) {
                    emitir(pend_.substr(0, x));
                    pend_.clear();
                    en_llamada_ = true;
                    return true;
                }
            }
        }
        // Lo que pueda ser el principio de una marca o de una parada, se queda esperando.
        size_t guarda = 0;
        auto prefijo_al_final = [&](const std::string & m) {
            for (size_t n = std::min(m.size() - 1, pend_.size()); n > 0; --n)
                if (pend_.compare(pend_.size() - n, n, m, 0, n) == 0) return n;
            return (size_t) 0;
        };
        if (herr_) for (const char * m : {"<tool_call>", "<herramienta>"}) guarda = std::max(guarda, prefijo_al_final(m));
        for (const auto & p : paradas_) if (!p.empty()) guarda = std::max(guarda, prefijo_al_final(p));
        // Sin partir un carácter UTF-8.
        size_t corte = pend_.size() - guarda;
        while (corte > 0 && corte < pend_.size() && ((unsigned char) pend_[corte] & 0xC0) == 0x80) --corte;
        if (corte > 0) {
            emitir(pend_.substr(0, corte));
            pend_ = pend_.substr(corte);
        }
        return true;
    }
    template <class F> void terminar(F && emitir) {
        if (!en_llamada_ && !parado_ && !pend_.empty()) emitir(pend_);
        pend_.clear();
    }
    bool parado() const { return parado_; }
    const std::string & parada() const { return parada_; }

  private:
    bool herr_;
    std::vector<std::string> paradas_;
    std::string pend_, parada_;
    bool en_llamada_ = false, parado_ = false;
};

// Corta un texto en la primera secuencia de parada.
inline bool cortar_en_paradas(std::string & t, const std::vector<std::string> & paradas) {
    size_t mejor = std::string::npos;
    for (const auto & p : paradas) {
        if (p.empty()) continue;
        const size_t x = t.find(p);
        if (x < mejor) mejor = x;
    }
    if (mejor == std::string::npos) return false;
    t = t.substr(0, mejor);
    return true;
}

// ------------------------------------------------------------------ de las API a mensajes
// 🖼 Una parte de imagen de cualquiera de las API → guardada en adjuntos (su ruta), o "" si no se pudo.
//   OpenAI: {"type":"image_url","image_url":{"url":"data:…"}} · Responses: {"type":"input_image","image_url":"data:…"}
//   Anthropic: {"type":"image","source":{"type":"base64","media_type":"image/png","data":"…"}}
inline std::string imagen_de_parte(const jsonv & p) {
    if (p.contains("image_url")) {
        const jsonv & u = p["image_url"];
        if (u.is_string()) return adjuntos::imagen_de_api(u.get<std::string>());
        if (u.is_object() && u.contains("url") && u["url"].is_string()) return adjuntos::imagen_de_api(u["url"].get<std::string>());
    }
    if (p.contains("source") && p["source"].is_object()) {
        const jsonv & s = p["source"];
        if (s.value("type", "") == "base64" && s.contains("data") && s["data"].is_string()) return adjuntos::imagen_de_api(s["data"].get<std::string>());
        if (s.value("type", "") == "url" && s.contains("url") && s["url"].is_string()) return adjuntos::imagen_de_api(s["url"].get<std::string>());
    }
    return "";
}

// El texto de un contenido de las API.  Con `imagenes`, las imágenes se guardan y sus rutas van ahí; sin él (o si no se
// pueden leer: por URL, por ejemplo), queda una nota en el texto.
inline std::string texto_de_contenido(const jsonv & c, std::vector<std::string> * imagenes = nullptr) {
    if (c.is_string()) return c.get<std::string>();
    if (!c.is_array()) return c.is_null() ? "" : c.dump();
    std::string r;
    for (const auto & p : c) {
        if (p.is_string()) { r += p.get<std::string>(); continue; }
        if (!p.is_object()) continue;
        const std::string t = p.value("type", "");
        if (t == "text" || t == "input_text" || t == "output_text") r += p.value("text", "");
        else if (t == "image_url" || t == "image" || t == "input_image") {
            const std::string f = imagenes ? imagen_de_parte(p) : std::string();
            if (!f.empty()) imagenes->push_back(f);
            else r += imagenes ? "[an image that couldn't be read: send it in base64 (data:image/…;base64,…)]" : "[image: this model can't see images]";
        }
        else if (t == "video_url" || t == "input_video" || t == "video") {  // 🎬 {"type":"video_url","video_url":{"url":"data:video/mp4;base64,…"}}
            const char * k = p.contains("video_url") ? "video_url" : p.contains("input_video") ? "input_video" : "video";
            const jsonv u = p.contains(k) ? p[k] : jsonv();
            std::string b = u.is_string() ? u.get<std::string>() : u.is_object() ? u.value("url", u.value("data", std::string())) : std::string();
            if (empieza(b, "data:")) b = b.find(',') == std::string::npos ? "" : b.substr(b.find(',') + 1);
            std::string nota = "[video: this model can't see images]";
            if (imagenes) {
                nota = "[a video that couldn't be read: send it in base64 (data:video/mp4;base64,…)]";
                if (adjuntos::g_video_de_bytes && !b.empty()) adjuntos::g_video_de_bytes(adjuntos::desde_base64(b), nota, *imagenes);
            }
            r += (r.empty() || r.back() == '\n' ? "" : "\n") + nota + "\n";
        }
        else if (t == "tool_result") r += texto_de_contenido(p.contains("content") ? p["content"] : jsonv(), imagenes);
        else if (p.contains("text")) r += p.value("text", "");
    }
    return r;
}

inline void anadir_mensaje(std::vector<Mensaje> & v, const std::string & rol, const std::string & texto,
                           const std::vector<std::string> & imagenes = {}) {
    if (!v.empty() && v.back().rol == rol) {  // dos seguidos del mismo: se juntan (las plantillas lo prefieren)
        v.back().texto += (v.back().texto.empty() ? "" : "\n") + texto;
        v.back().imagenes.insert(v.back().imagenes.end(), imagenes.begin(), imagenes.end());
        return;
    }
    Mensaje m;
    m.rol = rol;
    m.texto = texto;
    m.imagenes = imagenes;
    v.push_back(m);
}

inline std::string nivel_de_esfuerzo(const std::string & e) {
    const std::string x = minus(e);
    if (x == "none" || x == "minimal") return "no";
    if (x == "low") return "bajo";
    if (x == "medium") return "medio";
    if (x == "high") return "alto";
    if (x == "xhigh") return "extra";
    if (x == "max") return "max";
    return "";
}

inline std::vector<HerramientaAPI> herramientas_openai(const jsonv & tools) {
    std::vector<HerramientaAPI> r;
    if (!tools.is_array()) return r;
    for (const auto & t : tools) {
        if (!t.is_object()) continue;
        const std::string tipo = t.value("type", "function");
        HerramientaAPI h;
        if (t.contains("function") && t["function"].is_object()) {  // Chat Completions
            const auto & f = t["function"];
            h.nombre = f.value("name", "");
            h.descripcion = f.value("description", "");
            if (f.contains("parameters")) h.parametros = f["parameters"];
        } else if (tipo == "function") {  // Responses
            h.nombre = t.value("name", "");
            h.descripcion = t.value("description", "");
            if (t.contains("parameters")) h.parametros = t["parameters"];
        } else if (tipo == "custom") {  // Responses: herramienta de texto libre (p. ej. apply_patch de Codex)
            h.nombre = t.value("name", "");
            h.descripcion = t.value("description", "");
            h.libre = true;
            h.parametros = {{"type", "object"}, {"properties", {{"input", {{"type", "string"}, {"description", "the raw input text"}}}}},
                            {"required", {"input"}}};
        } else {
            continue;  // web_search, file_search, local_shell…: las hace el cliente o no hay
        }
        if (!h.nombre.empty()) r.push_back(std::move(h));
    }
    return r;
}

// OpenAI Chat Completions → petición.
inline PeticionIA peticion_openai(const jsonv & j) {
    PeticionIA p;
    p.api = "openai";
    p.modelo = j.value("model", "");
    p.stream = j.value("stream", false);
    p.con_uso = j.contains("stream_options") && j["stream_options"].is_object() && j["stream_options"].value("include_usage", false);
    p.max_tokens = j.value("max_completion_tokens", j.value("max_tokens", 0));
    if (j.contains("temperature") && j["temperature"].is_number()) p.temp = j["temperature"].get<double>();
    if (j.contains("top_p") && j["top_p"].is_number()) p.top_p = j["top_p"].get<double>();
    if (j.contains("stop")) {
        if (j["stop"].is_string()) p.paradas.push_back(j["stop"]);
        else if (j["stop"].is_array()) for (const auto & s : j["stop"]) if (s.is_string()) p.paradas.push_back(s);
    }
    if (j.contains("reasoning_effort") && j["reasoning_effort"].is_string()) p.nivel = nivel_de_esfuerzo(j["reasoning_effort"]);
    p.herramientas = herramientas_openai(j.value("tools", jsonv::array()));
    if (j.contains("tool_choice") && j["tool_choice"].is_string() && j["tool_choice"] == "none") p.sin_herramientas = true;
    p.usuario = j.value("user", "");
    p.con_razon = true;
    if (!j.contains("messages") || !j["messages"].is_array()) return p;
    for (const auto & m : j["messages"]) {
        if (!m.is_object()) continue;
        const std::string rol = m.value("role", "user");
        std::vector<std::string> imgs;
        const bool de_usuario = rol != "system" && rol != "developer" && rol != "assistant";
        const std::string t = texto_de_contenido(m.contains("content") ? m["content"] : jsonv(), de_usuario ? &imgs : nullptr);
        if (rol == "system" || rol == "developer") p.sistema += (p.sistema.empty() ? "" : "\n\n") + t;
        else if (rol == "assistant") {
            std::string x = t;
            if (m.contains("tool_calls") && m["tool_calls"].is_array())
                for (const auto & tc : m["tool_calls"]) {
                    const auto & f = tc.contains("function") ? tc["function"] : tc;
                    jsonv args = f.contains("arguments") ? f["arguments"] : jsonv::object();
                    if (args.is_string()) {
                        jsonv y = jsonv::parse(args.get<std::string>(), nullptr, false);
                        args = y.is_discarded() ? jsonv::object() : y;
                    }
                    x += (x.empty() ? "" : "\n") + texto_llamada(f.value("name", ""), args);
                }
            anadir_mensaje(p.mensajes, "assistant", x);
        } else if (rol == "tool" || rol == "function") {
            anadir_mensaje(p.mensajes, "user", texto_resultado(t), imgs);
        } else {
            anadir_mensaje(p.mensajes, "user", t, imgs);
        }
    }
    return p;
}

// Anthropic Messages → petición.
inline PeticionIA peticion_anthropic(const jsonv & j) {
    PeticionIA p;
    p.api = "anthropic";
    p.modelo = j.value("model", "");
    p.stream = j.value("stream", false);
    p.max_tokens = j.value("max_tokens", 0);
    if (j.contains("temperature") && j["temperature"].is_number()) p.temp = j["temperature"].get<double>();
    if (j.contains("top_p") && j["top_p"].is_number()) p.top_p = j["top_p"].get<double>();
    if (j.contains("stop_sequences") && j["stop_sequences"].is_array())
        for (const auto & s : j["stop_sequences"]) if (s.is_string()) p.paradas.push_back(s);
    if (j.contains("system")) p.sistema = texto_de_contenido(j["system"]);
    if (j.contains("thinking") && j["thinking"].is_object()) {
        const std::string t = j["thinking"].value("type", "");
        if (t == "enabled") {
            p.con_razon = true;
            const int b = j["thinking"].value("budget_tokens", 0);
            p.nivel = b > 0 ? std::to_string(b) : "alto";
        } else if (t == "disabled") p.nivel = "no";
        else if (t == "adaptive") p.con_razon = true;
    }
    if (j.contains("output_config") && j["output_config"].is_object() && j["output_config"].contains("effort"))
        if (j["output_config"]["effort"].is_string()) p.nivel = nivel_de_esfuerzo(j["output_config"]["effort"]);
    if (j.contains("tools") && j["tools"].is_array())
        for (const auto & t : j["tools"]) {
            if (!t.is_object() || !t.contains("name")) continue;
            if (t.contains("type") && t["type"].is_string() && t["type"] != "custom" && !t.contains("input_schema")) continue;  // del servidor
            HerramientaAPI h;
            h.nombre = t.value("name", "");
            h.descripcion = t.value("description", "");
            if (t.contains("input_schema")) h.parametros = t["input_schema"];
            p.herramientas.push_back(std::move(h));
        }
    if (j.contains("tool_choice") && j["tool_choice"].is_object() && j["tool_choice"].value("type", "") == "none") p.sin_herramientas = true;
    if (j.contains("metadata") && j["metadata"].is_object()) p.usuario = j["metadata"].value("user_id", "");
    if (!j.contains("messages") || !j["messages"].is_array()) return p;
    for (const auto & m : j["messages"]) {
        if (!m.is_object()) continue;
        const std::string rol = m.value("role", "user") == "assistant" ? "assistant" : "user";
        const jsonv & c = m.contains("content") ? m["content"] : jsonv();
        if (!c.is_array()) { anadir_mensaje(p.mensajes, rol, texto_de_contenido(c)); continue; }
        std::string x;
        std::vector<std::string> imgs;
        for (const auto & b : c) {
            if (!b.is_object()) continue;
            const std::string t = b.value("type", "");
            if (t == "text") x += (x.empty() ? "" : "\n") + b.value("text", "");
            else if (t == "tool_use") x += (x.empty() ? "" : "\n") + texto_llamada(b.value("name", ""), b.value("input", jsonv::object()));
            else if (t == "tool_result") {
                std::string r = texto_de_contenido(b.contains("content") ? b["content"] : jsonv(), rol == "user" ? &imgs : nullptr);
                if (b.value("is_error", false)) r = "ERROR: " + r;
                x += (x.empty() ? "" : "\n") + texto_resultado(r);
            } else if (t == "image" && rol == "user") {
                const std::string f = imagen_de_parte(b);
                if (!f.empty()) imgs.push_back(f);
                else x += (x.empty() ? "" : "\n") + std::string("[an image that couldn't be read: send it in base64]");
            } else if (t == "document") {
                // PDF o texto en base64/texto plano: va como texto (el PDF, con pdftotext si está).
                const jsonv & s = b.contains("source") ? b["source"] : jsonv();
                std::string doc;
                if (s.is_object() && s.value("type", "") == "text") doc = s.value("data", "");
                else if (s.is_object() && s.value("type", "") == "base64" && s.value("media_type", "") == "text/plain")
                    doc = adjuntos::desde_base64(s.value("data", ""));
                x += (x.empty() ? "" : "\n") + (doc.empty() ? std::string("[attached document: send it as text]")
                                                              : "📎 " + b.value("title", std::string("documento")) + ":\n" + doc);
            }
            // thinking / redacted_thinking: no vuelven al modelo
        }
        anadir_mensaje(p.mensajes, rol, x, imgs);
    }
    return p;
}

// OpenAI Responses → petición.
inline PeticionIA peticion_responses(const jsonv & j) {
    PeticionIA p;
    p.api = "responses";
    p.modelo = j.value("model", "");
    p.stream = j.value("stream", false);
    p.max_tokens = j.value("max_output_tokens", 0);
    if (j.contains("temperature") && j["temperature"].is_number()) p.temp = j["temperature"].get<double>();
    if (j.contains("top_p") && j["top_p"].is_number()) p.top_p = j["top_p"].get<double>();
    if (j.contains("instructions") && j["instructions"].is_string()) p.sistema = j["instructions"];
    if (j.contains("reasoning") && j["reasoning"].is_object() && j["reasoning"].contains("effort") && j["reasoning"]["effort"].is_string())
        p.nivel = nivel_de_esfuerzo(j["reasoning"]["effort"]);
    p.herramientas = herramientas_openai(j.value("tools", jsonv::array()));
    if (j.contains("tool_choice") && j["tool_choice"].is_string() && j["tool_choice"] == "none") p.sin_herramientas = true;
    p.con_razon = true;
    const jsonv & in = j.contains("input") ? j["input"] : jsonv();
    if (in.is_string()) { anadir_mensaje(p.mensajes, "user", in.get<std::string>()); return p; }
    if (!in.is_array()) return p;
    for (const auto & it : in) {
        if (!it.is_object()) continue;
        const std::string tipo = it.value("type", it.contains("role") ? "message" : "");
        if (tipo == "message") {
            const std::string rol = it.value("role", "user");
            std::vector<std::string> imgs;
            const bool de_usuario = rol != "system" && rol != "developer" && rol != "assistant";
            const std::string t = texto_de_contenido(it.contains("content") ? it["content"] : jsonv(), de_usuario ? &imgs : nullptr);
            if (rol == "system" || rol == "developer") p.sistema += (p.sistema.empty() ? "" : "\n\n") + t;
            else anadir_mensaje(p.mensajes, rol == "assistant" ? "assistant" : "user", t, imgs);
        } else if (tipo == "function_call") {
            jsonv args = jsonv::parse(it.value("arguments", "{}"), nullptr, false);
            anadir_mensaje(p.mensajes, "assistant", texto_llamada(it.value("name", ""), args.is_discarded() ? jsonv::object() : args));
        } else if (tipo == "custom_tool_call") {
            anadir_mensaje(p.mensajes, "assistant", texto_llamada(it.value("name", ""), {{"input", it.value("input", "")}}));
        } else if (tipo == "function_call_output" || tipo == "custom_tool_call_output") {
            const jsonv & o = it.contains("output") ? it["output"] : jsonv();
            std::vector<std::string> imgs;
            anadir_mensaje(p.mensajes, "user", texto_resultado(o.is_string() ? o.get<std::string>() : texto_de_contenido(o, &imgs)), imgs);
        }
        // reasoning, local_shell_call…: no vuelven al modelo
    }
    return p;
}

// ------------------------------------------------------------------ de la respuesta a las API
struct ResultadoIA {
    Respuesta r;
    std::string texto;                 // sin las llamadas
    std::vector<LlamadaAPI> llamadas;
    std::string fin = "stop";          // stop | length | tool_calls
    std::string parada;                // la secuencia de parada que cortó, si alguna
    int tok_entrada = 0;
};

inline jsonv uso_openai(const ResultadoIA & x) {
    return {{"prompt_tokens", x.tok_entrada}, {"completion_tokens", x.r.tokens}, {"total_tokens", x.tok_entrada + x.r.tokens}};
}

inline jsonv respuesta_openai(const ResultadoIA & x, const std::string & modelo, const std::string & id) {
    jsonv msg = {{"role", "assistant"}, {"content", x.texto.empty() && !x.llamadas.empty() ? jsonv() : jsonv(x.texto)}};
    if (!x.r.razonamiento.empty()) msg["reasoning_content"] = x.r.razonamiento;
    if (!x.llamadas.empty()) {
        msg["tool_calls"] = jsonv::array();
        for (const auto & ll : x.llamadas)
            msg["tool_calls"].push_back({{"id", ll.id}, {"type", "function"}, {"function", {{"name", ll.nombre}, {"arguments", ll.args.dump()}}}});
    }
    return {{"id", id}, {"object", "chat.completion"}, {"created", segundos_unix()}, {"model", modelo},
            {"choices", jsonv::array({{{"index", 0}, {"message", msg}, {"finish_reason", x.fin}}})}, {"usage", uso_openai(x)}};
}

inline std::string fin_anthropic(const ResultadoIA & x) {
    if (!x.llamadas.empty()) return "tool_use";
    if (!x.parada.empty()) return "stop_sequence";
    return x.fin == "length" ? "max_tokens" : "end_turn";
}

inline jsonv respuesta_anthropic(const ResultadoIA & x, const std::string & modelo, const std::string & id, bool con_razon) {
    jsonv c = jsonv::array();
    if (con_razon && !x.r.razonamiento.empty()) c.push_back({{"type", "thinking"}, {"thinking", x.r.razonamiento}, {"signature", ""}});
    if (!x.texto.empty() || x.llamadas.empty()) c.push_back({{"type", "text"}, {"text", x.texto}});
    for (const auto & ll : x.llamadas) c.push_back({{"type", "tool_use"}, {"id", "toolu_" + ll.id.substr(5)}, {"name", ll.nombre}, {"input", ll.args}});
    return {{"id", id}, {"type", "message"}, {"role", "assistant"}, {"model", modelo}, {"content", c}, {"stop_reason", fin_anthropic(x)},
            {"stop_sequence", x.parada.empty() ? jsonv() : jsonv(x.parada)},
            {"usage", {{"input_tokens", x.tok_entrada}, {"output_tokens", x.r.tokens}}}};
}

inline jsonv salida_responses(const ResultadoIA & x, const std::string & id_msg) {
    jsonv out = jsonv::array();
    if (!x.r.razonamiento.empty())
        out.push_back({{"type", "reasoning"}, {"id", "rs_" + id_msg.substr(4)}, {"summary", jsonv::array({{{"type", "summary_text"}, {"text", x.r.razonamiento}}})}});
    if (!x.texto.empty() || x.llamadas.empty())
        out.push_back({{"type", "message"}, {"id", id_msg}, {"status", "completed"}, {"role", "assistant"},
                       {"content", jsonv::array({{{"type", "output_text"}, {"text", x.texto}, {"annotations", jsonv::array()}}})}});
    for (const auto & ll : x.llamadas) {
        if (ll.libre)
            out.push_back({{"type", "custom_tool_call"}, {"id", "ctc_" + ll.id.substr(5)}, {"call_id", ll.id}, {"name", ll.nombre},
                           {"input", ll.args.value("input", std::string())}, {"status", "completed"}});
        else
            out.push_back({{"type", "function_call"}, {"id", "fc_" + ll.id.substr(5)}, {"call_id", ll.id}, {"name", ll.nombre},
                           {"arguments", ll.args.dump()}, {"status", "completed"}});
    }
    return out;
}

inline jsonv respuesta_responses(const ResultadoIA & x, const std::string & modelo, const std::string & id, const std::string & id_msg,
                                 const std::string & estado = "completed") {
    return {{"id", id}, {"object", "response"}, {"created_at", segundos_unix()}, {"status", estado}, {"model", modelo},
            {"output", estado == "completed" ? salida_responses(x, id_msg) : jsonv::array()},
            {"usage", {{"input_tokens", x.tok_entrada}, {"output_tokens", x.r.tokens}, {"total_tokens", x.tok_entrada + x.r.tokens}}}};
}

}  // namespace cece
