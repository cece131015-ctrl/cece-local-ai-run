// chats.hpp - la IA guarda los chats: un JSON por conversación en <datos>/UserAndChats/chats/.
#pragma once

#include "imagenes.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <map>
#include <mutex>

namespace cece {

struct Mensaje {
    std::string rol;  // system | user | assistant
    std::string texto, razonamiento, hora;
    double tok_s = 0;
    std::vector<std::string> imagenes;  // 🖼 imágenes que van con el mensaje: adjuntas o capturas de pantalla (rutas)
    size_t adjunto = 0;                 // 📎 los primeros bytes de `texto` que son de lo adjunto (lo que se escribió va detrás)
    bool local = false;                 // 🔒 dicho a (o por) un modelo de este equipo: no se manda a ninguna empresa
};

// ☁️ Lo que se prepara en este hilo es para un modelo por API: solo puede llevar lo que ya se habló con ellos.
inline thread_local bool g_para_nube = false;
struct ParaNube {
    explicit ParaNube(bool si) : antes_(g_para_nube) { g_para_nube = si; }
    ~ParaNube() { g_para_nube = antes_; }
    ParaNube(const ParaNube &) = delete;
    ParaNube & operator=(const ParaNube &) = delete;
  private:
    bool antes_;
};

// Llega una captura nueva: las anteriores dejan de ir al modelo (siguen en el disco).  Las imágenes adjuntas se quedan.
inline void quitar_capturas(std::vector<Mensaje> & v) {
    for (auto & m : v)
        m.imagenes.erase(std::remove_if(m.imagenes.begin(), m.imagenes.end(), [](const std::string & f) { return adjuntos::es_captura(f); }),
                         m.imagenes.end());
}

// 👁 Las imágenes que llegan al modelo.  Si no ve imágenes: ninguna (una nota en su lugar, para que sepa que estaban).
// Si ve: la última captura de pantalla y las `max_img` imágenes adjuntas más recientes (cada imagen ocupa cientos o
// miles de tokens); de las que ya no van queda una nota.  Las que ya no existen en el disco, fuera.
inline void preparar_imagenes(std::vector<Mensaje> & v, bool ve, size_t max_img = 4) {
    size_t adjuntas = 0;
    bool captura = false, ultima = true;  // (en el último mensaje con imágenes caben seis: dos vídeos)
    for (auto it = v.rbegin(); it != v.rend(); ++it) {
        if (it->imagenes.empty()) continue;
        std::vector<std::string> quedan;
        size_t fuera = 0;
        const size_t caben = ultima && std::any_of(it->imagenes.begin(), it->imagenes.end(), [](const std::string & f) { return !adjuntos::es_captura(f); }) ? std::max<size_t>(max_img, 6) : max_img;
        if (caben > max_img) ultima = false;
        for (auto k = it->imagenes.rbegin(); k != it->imagenes.rend(); ++k) {
            const bool cap = adjuntos::es_captura(*k);
            if (!adjuntos::existe_imagen(*k)) continue;
            if (ve && (cap ? !captura : adjuntas < caben)) {
                quedan.insert(quedan.begin(), *k);
                if (cap) captura = true;
                else ++adjuntas;
            } else if (!cap) {
                ++fuera;
            }
        }
        it->imagenes = quedan;
        if (fuera > 0 && it->rol == "user")
            it->texto += ve ? (fuera == 1 ? "\n[an earlier image that isn't shown any more]" : "\n[" + std::to_string(fuera) + " earlier images that aren't shown any more]")
                            : (fuera == 1 ? "\n[attached an image, but this model can't see images]"
                                          : "\n[attached " + std::to_string(fuera) + " images, but this model can't see images]");
    }
}

struct Chat {
    std::string id, titulo, modelo, creado, actualizado, sistema;
    std::vector<Mensaje> mensajes;
    int olvidados = 0;  // mensajes (desde `resumidos`) que ya no caben en el contexto (se siguen dejando fuera)
    // 🗜 Compactación (como Hermes Agent): los `resumidos` primeros mensajes ya no van al modelo tal cual, sino resumidos
    // en `resumen`.  Se siguen guardando y enseñando enteros.
    std::string resumen;
    int resumidos = 0, compactaciones = 0;
    bool resumen_local = false;  // 🔒 el resumen cuenta algo que se habló con un modelo de este equipo
    // 🧭 La sesión del agente: cómo trabaja (estandar, plan o nada), en qué carpeta, con qué permiso y por dónde va su lista.
    std::string modo, carpeta, acceso;
    nlohmann::ordered_json tareas = nlohmann::ordered_json::array();
    bool titulo_ia = false;  // 🏷 el título ya lo puso la IA (titulos.hpp)
    int anotados = 0;        // 🧠 los mensajes que ya se miraron para la memoria (notas.hpp)
};

inline fs::path carpeta_chats() { return carpeta_usuario() / "chats"; }

// Corta un texto UTF-8 sin partir un carácter.
inline std::string cortar(const std::string & s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max;
    while (n > 0 && ((unsigned char) s[n] & 0xC0) == 0x80) --n;
    return s.substr(0, n) + "…";
}

inline std::string titulo_de(const std::string & primer_mensaje) {
    std::string t = primer_mensaje;
    std::replace(t.begin(), t.end(), '\n', ' ');
    return cortar(recortar(t), 60);
}

inline nlohmann::ordered_json chat_a_json(const Chat & c) {
    nlohmann::ordered_json j;
    j["id"] = c.id;
    j["titulo"] = c.titulo;
    if (c.titulo_ia) j["titulo_ia"] = true;
    j["modelo"] = c.modelo;
    j["creado"] = c.creado;
    j["actualizado"] = c.actualizado;
    j["sistema"] = c.sistema;
    if (!c.modo.empty()) j["modo"] = c.modo;
    if (!c.carpeta.empty()) j["carpeta"] = c.carpeta;
    if (!c.acceso.empty()) j["acceso"] = c.acceso;
    if (c.tareas.is_array() && !c.tareas.empty()) j["tareas"] = c.tareas;
    if (c.olvidados > 0) j["olvidados"] = c.olvidados;
    if (!c.resumen.empty()) {
        j["resumen"] = c.resumen;
        j["resumidos"] = c.resumidos;
        j["compactaciones"] = c.compactaciones;
        if (c.resumen_local) j["resumen_local"] = true;
    }
    if (c.anotados > 0) j["anotados"] = c.anotados;
    j["privacidad"] = 1;  // (cada mensaje dice si fue con un modelo de este equipo)
    j["mensajes"] = nlohmann::ordered_json::array();
    for (const auto & m : c.mensajes) {
        nlohmann::ordered_json x;
        x["rol"] = m.rol;
        x["texto"] = m.texto;
        if (!m.razonamiento.empty()) x["razonamiento"] = m.razonamiento;
        x["hora"] = m.hora;
        if (m.tok_s > 0) x["tok_s"] = std::round(m.tok_s * 10) / 10;
        std::vector<std::string> guardadas;  // (lo que vio en directo no se guarda)
        for (const auto & f : m.imagenes) if (!adjuntos::es_memoria(f)) guardadas.push_back(f);
        if (!guardadas.empty()) x["imagenes"] = guardadas;
        if (m.adjunto > 0 && m.adjunto < m.texto.size()) x["adjunto"] = m.adjunto;
        if (m.local) x["local"] = true;
        j["mensajes"].push_back(x);
    }
    return j;
}

inline bool escribir_chat(const Chat & c) {
    // dump con reemplazo: un texto con UTF-8 roto no rompe el guardado
    return escribir_archivo(carpeta_chats() / (c.id + ".json"),
                            chat_a_json(c).dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
}

// 🏷 Los títulos puestos mientras se seguía hablando: quien tenga el chat abierto no los pisa al guardar.
inline std::recursive_mutex & mu_chats() { static std::recursive_mutex m; return m; }
inline std::map<std::string, std::pair<std::string, bool>> & titulos_puestos() { static std::map<std::string, std::pair<std::string, bool>> t; return t; }

inline bool guardar_chat(Chat & c) {
    if (c.mensajes.empty()) return true;
    std::lock_guard<std::recursive_mutex> l(mu_chats());
    c.actualizado = ahora();
    if (c.creado.empty()) c.creado = c.actualizado;
    if (c.id.empty()) {
        std::string primero;
        for (const auto & m : c.mensajes)
            if (m.rol == "user") { primero = m.adjunto < m.texto.size() ? m.texto.substr(m.adjunto) : m.texto; break; }
        c.id = ahora("%Y%m%d-%H%M%S") + "-" + slug(primero, 32);
        std::error_code ec;
        for (int n = 2; fs::exists(carpeta_chats() / (c.id + ".json"), ec) && n < 1000; ++n)  // dos chats en el mismo segundo
            c.id = ahora("%Y%m%d-%H%M%S") + "-" + slug(primero, 32) + "-" + std::to_string(n);
        c.titulo = titulo_de(primero);
    }
    if (const auto it = titulos_puestos().find(c.id); it != titulos_puestos().end()) { c.titulo = it->second.first; c.titulo_ia = it->second.second; }
    return escribir_chat(c);
}

// ¿El nombre de un modelo por API?  Los chats de antes de la 6.4 no decían de quién era cada mensaje: ante la duda, de este equipo.
inline bool nombre_de_nube(const std::string & modelo) {
    for (const char * p : {"cloud:", "openai:", "anthropic:", "google:", "kimi:", "deepseek:", "groq:", "cerebras:", "mistral:", "openrouter:", "nvidia:", "cohere:", "zai:", "huggingface:", "opencode:",
                           "ollama-cloud:", "siliconflow:", "xai:"})
        if (empieza(modelo, p)) return true;
    return false;
}

inline bool cargar_chat(const std::string & id, Chat & c) {
    std::string txt;
    if (!leer_archivo(carpeta_chats() / (id + ".json"), txt)) return false;
    try {
        const auto j = nlohmann::ordered_json::parse(txt);
        c = Chat{};
        c.id = j.value("id", id);
        c.titulo = j.value("titulo", "");
        c.titulo_ia = j.value("titulo_ia", false);
        c.modelo = j.value("modelo", "");
        c.creado = j.value("creado", "");
        c.actualizado = j.value("actualizado", "");
        c.sistema = j.value("sistema", "");
        c.modo = j.value("modo", "");
        c.carpeta = j.value("carpeta", "");
        c.acceso = j.value("acceso", "");
        if (j.contains("tareas") && j["tareas"].is_array()) c.tareas = j["tareas"];
        c.olvidados = std::max(0, j.value("olvidados", 0));
        c.resumen = j.value("resumen", "");
        c.resumidos = std::max(0, j.value("resumidos", 0));
        c.compactaciones = std::max(0, j.value("compactaciones", 0));
        const bool de_antes = !j.contains("privacidad"), era_local = de_antes && !nombre_de_nube(c.modelo);
        c.resumen_local = de_antes ? era_local : j.value("resumen_local", false);
        c.anotados = std::max(0, j.value("anotados", 0));
        for (const auto & x : j.value("mensajes", nlohmann::ordered_json::array())) {
            Mensaje m;
            m.rol = x.value("rol", "user");
            m.texto = x.value("texto", "");
            m.razonamiento = x.value("razonamiento", "");
            m.hora = x.value("hora", "");
            m.tok_s = x.value("tok_s", 0.0);
            m.adjunto = x.value("adjunto", (size_t) 0);
            m.local = de_antes ? era_local : x.value("local", false);
            if (x.contains("imagenes") && x["imagenes"].is_array())
                for (const auto & i : x["imagenes"]) if (i.is_string()) m.imagenes.push_back(i.get<std::string>());
            c.mensajes.push_back(m);
        }
        if (c.resumen.empty() || c.resumidos > (int) c.mensajes.size()) c.resumen.clear(), c.resumidos = 0;
        return true;
    } catch (...) {
        return false;
    }
}

// Los chats, el más reciente primero (solo cabecera: id, título, modelo, fecha, nº de mensajes).
inline std::vector<Chat> listar_chats() {
    std::vector<std::pair<fs::file_time_type, Chat>> v;
    std::error_code ec;
    for (const auto & f : fs::directory_iterator(carpeta_chats(), ec)) {
        if (f.path().extension() != ".json") continue;
        Chat c;
        std::error_code e2;
        if (cargar_chat(ruta_txt(f.path().stem()), c)) v.push_back({f.last_write_time(e2), c});
    }
    // El más reciente primero; dentro del mismo segundo, por la hora del archivo (más fina).
    std::sort(v.begin(), v.end(), [](const auto & a, const auto & b) {
        return a.second.actualizado != b.second.actualizado ? a.second.actualizado > b.second.actualizado : a.first > b.first;
    });
    std::vector<Chat> r;
    for (auto & x : v) r.push_back(std::move(x.second));
    return r;
}

// "3" (posición en la lista), "ultimo" o el id (o su comienzo).
inline bool resolver_chat(const std::string & ref, std::string & id) {
    const auto lista = listar_chats();
    if (lista.empty()) return false;
    if (ref == "ultimo" || ref == "último" || ref.empty()) { id = lista[0].id; return true; }
    if (ref.find_first_not_of("0123456789") == std::string::npos) {
        const size_t n = (size_t) std::stoul(ref);
        if (n >= 1 && n <= lista.size()) { id = lista[n - 1].id; return true; }
        return false;
    }
    for (const auto & c : lista)
        if (empieza(c.id, ref)) { id = c.id; return true; }
    return false;
}

// 🔎 Busca en lo que se dijo en las conversaciones guardadas (todas las palabras, sin mirar mayúsculas).
struct HalladoChat { Chat chat; std::string trozo; };
inline std::vector<HalladoChat> buscar_en_chats(const std::string & q, size_t max = 30) {
    std::vector<std::string> palabras;
    std::istringstream in(minus(q));
    for (std::string x; in >> x;) palabras.push_back(x);
    std::vector<HalladoChat> r;
    if (palabras.empty()) return r;
    for (auto & c : listar_chats()) {
        if (r.size() >= max) break;
        std::string todo = minus(c.titulo), trozo;
        if (g_para_nube && std::any_of(c.mensajes.begin(), c.mensajes.end(), [](const Mensaje & m) { return m.local; })) { todo.clear(); c.titulo = "(a conversation)"; }
        for (const auto & m : c.mensajes) {
            if (g_para_nube && m.local) continue;  // 🔒
            const std::string t = minus(m.texto);
            todo += "\n" + t;
            const size_t i = t.find(palabras[0]);
            if (trozo.empty() && i != std::string::npos && m.texto.find("<tool_response>") == std::string::npos) {
                size_t a = i > 80 ? i - 80 : 0;
                while (a < m.texto.size() && ((unsigned char) m.texto[a] & 0xC0) == 0x80) ++a;
                trozo = cortar(m.texto.substr(std::min(a, m.texto.size())), 240);
            }
        }
        bool si = true;
        for (const auto & p : palabras) si = si && contiene(todo, p);
        if (si) r.push_back({std::move(c), trozo});
    }
    return r;
}

// 📌 Lo que el motor rápido guarda ya leído de una charla (o de todas, «*»): cmake/fast/cece_leido.rs.
inline fs::path carpeta_leido() { return carpeta_datos() / "fast" / "leido"; }
inline void olvidar_leido(const std::string & charla) {
    std::error_code ec;
    for (const auto & d : fs::directory_iterator(carpeta_leido(), ec)) {
        std::error_code e2;
        if (!d.is_directory(e2)) continue;
        if (charla != "*") { fs::remove(d.path() / ruta("c-" + charla + ".bin"), e2); continue; }
        std::vector<fs::path> fuera;
        for (const auto & f : fs::directory_iterator(d.path(), e2)) if (empieza(ruta_txt(f.path().filename()), "c-")) fuera.push_back(f.path());
        for (const auto & f : fuera) fs::remove(f, e2);
    }
}

inline bool borrar_chat(const std::string & id) {
    olvidar_leido(id);
    std::error_code ec;
    return fs::remove(carpeta_chats() / (id + ".json"), ec);
}

inline void imprimir_chats(const std::vector<Chat> & lista, size_t max = 30) {
    if (lista.empty()) {
        std::printf("   (no saved chats yet)\n");
        return;
    }
    for (size_t i = 0; i < lista.size() && i < max; ++i) {
        const auto & c = lista[i];
        std::printf("  %s%2zu%s  %s%s%s  %s· %s · %zu messages · %s%s\n", CIAN, i + 1, RESET, NEGRITA, c.titulo.c_str(), RESET,
                    TENUE, c.modelo.c_str(), c.mensajes.size(), c.actualizado.c_str(), RESET);
    }
}

}  // namespace cece
