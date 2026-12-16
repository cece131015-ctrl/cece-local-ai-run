// chats.hpp - la IA guarda los chats: un JSON por conversación en <datos>/UserAndChats/chats/.
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

namespace cece {

struct Mensaje {
    std::string rol;  // system | user | assistant
    std::string texto, razonamiento, hora;
    double tok_s = 0;
    std::vector<std::string> imagenes;  // 🖼 capturas (rutas de PNG) que van con el mensaje (modo agente)
};

struct Chat {
    std::string id, titulo, modelo, creado, actualizado, sistema;
    std::vector<Mensaje> mensajes;
    int olvidados = 0;  // mensajes (desde `resumidos`) que ya no caben en el contexto (se siguen dejando fuera)
    // 🗜 Compactación (como Hermes Agent): los `resumidos` primeros mensajes ya no van al modelo tal cual, sino resumidos
    // en `resumen`.  Se siguen guardando y enseñando enteros.
    std::string resumen;
    int resumidos = 0, compactaciones = 0;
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
    j["modelo"] = c.modelo;
    j["creado"] = c.creado;
    j["actualizado"] = c.actualizado;
    j["sistema"] = c.sistema;
    if (c.olvidados > 0) j["olvidados"] = c.olvidados;
    if (!c.resumen.empty()) {
        j["resumen"] = c.resumen;
        j["resumidos"] = c.resumidos;
        j["compactaciones"] = c.compactaciones;
    }
    j["mensajes"] = nlohmann::ordered_json::array();
    for (const auto & m : c.mensajes) {
        nlohmann::ordered_json x;
        x["rol"] = m.rol;
        x["texto"] = m.texto;
        if (!m.razonamiento.empty()) x["razonamiento"] = m.razonamiento;
        x["hora"] = m.hora;
        if (m.tok_s > 0) x["tok_s"] = std::round(m.tok_s * 10) / 10;
        if (!m.imagenes.empty()) x["imagenes"] = m.imagenes;
        j["mensajes"].push_back(x);
    }
    return j;
}

inline bool guardar_chat(Chat & c) {
    if (c.mensajes.empty()) return true;
    c.actualizado = ahora();
    if (c.creado.empty()) c.creado = c.actualizado;
    if (c.id.empty()) {
        std::string primero;
        for (const auto & m : c.mensajes)
            if (m.rol == "user") { primero = m.texto; break; }
        c.id = ahora("%Y%m%d-%H%M%S") + "-" + slug(primero, 32);
        std::error_code ec;
        for (int n = 2; fs::exists(carpeta_chats() / (c.id + ".json"), ec) && n < 1000; ++n)  // dos chats en el mismo segundo
            c.id = ahora("%Y%m%d-%H%M%S") + "-" + slug(primero, 32) + "-" + std::to_string(n);
        c.titulo = titulo_de(primero);
    }
    // dump con reemplazo: un texto con UTF-8 roto no rompe el guardado
    return escribir_archivo(carpeta_chats() / (c.id + ".json"),
                            chat_a_json(c).dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
}

inline bool cargar_chat(const std::string & id, Chat & c) {
    std::string txt;
    if (!leer_archivo(carpeta_chats() / (id + ".json"), txt)) return false;
    try {
        const auto j = nlohmann::ordered_json::parse(txt);
        c = Chat{};
        c.id = j.value("id", id);
        c.titulo = j.value("titulo", "");
        c.modelo = j.value("modelo", "");
        c.creado = j.value("creado", "");
        c.actualizado = j.value("actualizado", "");
        c.sistema = j.value("sistema", "");
        c.olvidados = std::max(0, j.value("olvidados", 0));
        c.resumen = j.value("resumen", "");
        c.resumidos = std::max(0, j.value("resumidos", 0));
        c.compactaciones = std::max(0, j.value("compactaciones", 0));
        for (const auto & x : j.value("mensajes", nlohmann::ordered_json::array())) {
            Mensaje m;
            m.rol = x.value("rol", "user");
            m.texto = x.value("texto", "");
            m.razonamiento = x.value("razonamiento", "");
            m.hora = x.value("hora", "");
            m.tok_s = x.value("tok_s", 0.0);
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

inline bool borrar_chat(const std::string & id) {
    std::error_code ec;
    return fs::remove(carpeta_chats() / (id + ".json"), ec);
}

inline void imprimir_chats(const std::vector<Chat> & lista, size_t max = 30) {
    if (lista.empty()) {
        std::printf("   (todavía no hay chats guardados)\n");
        return;
    }
    for (size_t i = 0; i < lista.size() && i < max; ++i) {
        const auto & c = lista[i];
        std::printf("  %s%2zu%s  %s%s%s  %s· %s · %zu mensajes · %s%s\n", CIAN, i + 1, RESET, NEGRITA, c.titulo.c_str(), RESET,
                    TENUE, c.modelo.c_str(), c.mensajes.size(), c.actualizado.c_str(), RESET);
    }
}

}  // namespace cece
