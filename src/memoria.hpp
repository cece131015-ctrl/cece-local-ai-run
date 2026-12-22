// memoria.hpp - memoria a largo plazo de la IA: lo que el usuario le pide recordar se guarda en <datos>/UserAndChats/memoria.json
// y se añade a las instrucciones de sistema de TODOS los modelos y chats (con cualquiera de los dos motores).
//   /recordar TEXTO · /memoria · /olvidar N|todo      y también en lenguaje natural: «recuerda que...», «olvida que...»
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

namespace cece {

struct DatoMemoria {
    std::string texto, fecha;
};

constexpr size_t kMemoriaMaxDatos = 60;     // para que no se coma el contexto
constexpr size_t kMemoriaMaxLetras = 400;   // por dato

inline fs::path ruta_memoria() { return carpeta_usuario() / "memoria.json"; }

inline std::vector<DatoMemoria> cargar_memoria() {
    std::vector<DatoMemoria> v;
    std::error_code ec;
    if (!fs::exists(ruta_memoria(), ec)) return v;
    try {
        std::ifstream f(ruta_memoria(), std::ios::binary);
        const nlohmann::json j = nlohmann::json::parse(f);
        for (const auto & x : j.value("datos", nlohmann::json::array()))
            if (x.is_object() && x.value("texto", "").size() > 0) v.push_back({x.value("texto", ""), x.value("fecha", "")});
    } catch (const std::exception &) {
        // archivo roto: se empieza de cero (el roto se sobrescribe al guardar)
    }
    return v;
}

inline bool guardar_memoria(const std::vector<DatoMemoria> & v) {
    nlohmann::ordered_json j;
    j["datos"] = nlohmann::ordered_json::array();
    for (const auto & d : v) j["datos"].push_back({{"texto", d.texto}, {"fecha", d.fecha}});
    return escribir_archivo(ruta_memoria(), j.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
}

// Añade un dato (sin repetir).  Devuelve false si estaba vacío o ya existía.
inline bool memoria_anadir(std::vector<DatoMemoria> & v, std::string texto) {
    texto = recortar(texto);
    if (texto.empty()) return false;
    if (texto.size() > kMemoriaMaxLetras) texto.resize(kMemoriaMaxLetras);
    for (const auto & d : v)
        if (minus(d.texto) == minus(texto)) return false;
    v.push_back({texto, ahora("%Y-%m-%d")});
    if (v.size() > kMemoriaMaxDatos) v.erase(v.begin());  // se olvida lo más antiguo
    return true;
}

// Quita lo que contenga `texto` (sin distinguir mayúsculas).  Devuelve cuántos datos quitó.
inline size_t memoria_quitar_texto(std::vector<DatoMemoria> & v, const std::string & texto) {
    const std::string q = minus(recortar(texto));
    if (q.empty()) return 0;
    const size_t antes = v.size();
    v.erase(std::remove_if(v.begin(), v.end(), [&](const DatoMemoria & d) { return minus(d.texto).find(q) != std::string::npos; }), v.end());
    return antes - v.size();
}

// Lo que se añade a las instrucciones de sistema.  Vacío si no hay nada guardado.
inline std::string memoria_bloque(const std::vector<DatoMemoria> & v) {
    if (v.empty()) return "";
    std::string s =
        "Long-term memory: this is what the user asked you to remember. Use it when it's relevant, "
        "without repeating it when it isn't:\n";
    for (const auto & d : v) s += "- " + d.texto + "\n";
    return s;
}

// Une las instrucciones del chat con la memoria.
inline std::string sistema_con_memoria(const std::string & sistema, const std::vector<DatoMemoria> & v) {
    const std::string m = memoria_bloque(v);
    if (m.empty()) return sistema;
    return sistema.empty() ? recortar(m) : sistema + "\n\n" + recortar(m);
}

// ¿El mensaje pide recordar u olvidar algo?  «recuerda que...», «no olvides que...», «olvida que...»
// Devuelve 1 (recordar), -1 (olvidar) o 0; `dato` es lo que sigue a la frase.
inline int memoria_pedida(const std::string & texto, std::string & dato) {
    const std::string t = minus(texto);
    struct Frase { const char * f; int que; };
    static const Frase frases[] = {
        {"recuerda que ", 1},     {"recuerda: ", 1},          {"no olvides que ", 1},    {"acuerdate de que ", 1},
        {"acuérdate de que ", 1}, {"ten en cuenta que ", 1},  {"apunta que ", 1},         {"olvida que ", -1},
        {"olvídate de que ", -1}, {"olvidate de que ", -1},
        // (in English too)
        {"remember that ", 1},    {"remember: ", 1},          {"don't forget that ", 1}, {"keep in mind that ", 1},
        {"note that ", 1},        {"forget that ", -1},
    };
    for (const auto & fr : frases) {
        if (empieza(t, fr.f)) {
            dato = recortar(texto.substr(std::strlen(fr.f)));
            while (!dato.empty() && (dato.back() == '.' || dato.back() == '!')) dato.pop_back();
            return dato.empty() ? 0 : fr.que;
        }
    }
    return 0;
}

}  // namespace cece
