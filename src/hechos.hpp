// hechos.hpp - 🎁 Lo que la IA ha creado (una imagen, un vídeo, un .zip, una página…): para verlo y descargarlo en el chat, también
// desde el móvil.  Solo se sirve lo que está apuntado aquí, y por su número: nunca una ruta que pida la página.
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

#include <mutex>
#include <random>
#include <string>

namespace cece {
namespace hechos {

using json = nlohmann::json;

inline std::mutex & mu() { static std::mutex m; return m; }
inline fs::path archivo() { return carpeta_usuario() / "agente" / "hechos.json"; }
inline json leer() {
    std::string t;
    if (leer_archivo(archivo(), t)) {
        json j = json::parse(t, nullptr, false);
        if (j.is_array()) return j;
    }
    return json::array();
}

// Apunta un archivo de una conversación; devuelve cómo lo enseña el panel (null si no existe).
inline json apuntar(const fs::path & p_in, const std::string & chat) {
    std::error_code ec;
    fs::path p = fs::weakly_canonical(p_in, ec);
    if (ec || !fs::is_regular_file(p, ec)) return nullptr;
    const std::string ruta_es = ruta_txt(p);
    std::lock_guard<std::mutex> l(mu());
    json v = leer();
    std::string id;
    for (size_t i = 0; i < v.size(); ++i)  // (hecho otra vez: el mismo número)
        if (v[i].value("ruta", "") == ruta_es && v[i].value("chat", "") == chat) { id = v[i].value("id", ""); v.erase(i); break; }
    if (id.empty()) {
        std::random_device azar;
        for (int i = 0; i < 20; ++i) id += "abcdefghijkmnpqrstuvwxyz23456789"[azar() % 32];
    }
    v.push_back({{"id", id}, {"ruta", ruta_es}, {"chat", chat}});
    while (v.size() > 1000) v.erase(v.begin());
    escribir_archivo(archivo(), v.dump(-1, ' ', false, json::error_handler_t::replace));
    return {{"id", id}, {"nombre", ruta_txt(p.filename())}, {"ruta", ruta_es}, {"bytes", (uint64_t) fs::file_size(p, ec)}};
}

inline fs::path buscar(const std::string & id) {
    std::lock_guard<std::mutex> l(mu());
    for (const auto & x : leer()) if (x.value("id", "") == id) return ruta(x.value("ruta", ""));
    return {};
}

// Los de una conversación que siguen estando.
inline json de_chat(const std::string & chat) {
    json r = json::array();
    if (chat.empty()) return r;
    std::lock_guard<std::mutex> l(mu());
    for (const auto & x : leer()) {
        if (x.value("chat", "") != chat) continue;
        std::error_code ec;
        const fs::path p = ruta(x.value("ruta", ""));
        const auto n = fs::file_size(p, ec);
        if (!ec) r.push_back({{"id", x.value("id", "")}, {"nombre", ruta_txt(p.filename())}, {"ruta", x.value("ruta", "")}, {"bytes", (uint64_t) n}});
    }
    return r;
}

}  // namespace hechos
}  // namespace cece
