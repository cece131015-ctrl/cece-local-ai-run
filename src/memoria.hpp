// memoria.hpp - memoria a largo plazo de la IA: lo que el usuario le pide recordar, y lo que ella anota sola (notas.hpp), se guarda en
// <datos>/UserAndChats/memoria.json y se añade a las instrucciones de sistema de todos los chats.
//   🔒 Lo que se supo hablando con un modelo de este equipo solo lo ven los modelos de este equipo («nube»: false).
//   /recordar TEXTO · /memoria · /olvidar N|todo      y también en lenguaje natural: «recuerda que...», «olvida que...»
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace cece {

struct DatoMemoria {
    std::string texto, fecha;
    bool nube = false;  // ☁️ también lo pueden ver los modelos por API (se dijo hablando con uno, o lo has marcado tú)
    bool sola = false;  // lo anotó la IA por su cuenta
};

constexpr size_t kMemoriaMaxDatos = 200;    // (al chat va lo que cabe: memoria_que_va)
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
            if (x.is_object() && x.value("texto", "").size() > 0) v.push_back({x.value("texto", ""), x.value("fecha", ""), x.value("nube", false), x.value("sola", false)});
    } catch (const std::exception &) {
        // archivo roto: se empieza de cero (el roto se sobrescribe al guardar)
    }
    return v;
}

inline bool guardar_memoria(const std::vector<DatoMemoria> & v) {
    nlohmann::ordered_json j;
    j["datos"] = nlohmann::ordered_json::array();
    for (const auto & d : v) {
        nlohmann::ordered_json x = {{"texto", d.texto}, {"fecha", d.fecha}};
        if (d.nube) x["nube"] = true;
        if (d.sola) x["sola"] = true;
        j["datos"].push_back(x);
    }
    return escribir_archivo(ruta_memoria(), j.dump(2, ' ', false, nlohmann::ordered_json::error_handler_t::replace));
}

// Dos chats que anotan a la vez no se pisan: leer, cambiar y guardar, de uno en uno.
inline std::recursive_mutex & mu_memoria() { static std::recursive_mutex m; return m; }

// Añade un dato (sin repetir).  Devuelve false si estaba vacío o ya existía.
inline bool memoria_anadir(std::vector<DatoMemoria> & v, std::string texto, bool nube = false, bool sola = false) {
    texto = recortar(texto);
    if (texto.empty()) return false;
    if (texto.size() > kMemoriaMaxLetras) {
        size_t n = kMemoriaMaxLetras;
        while (n > 0 && ((unsigned char) texto[n] & 0xC0) == 0x80) --n;  // (sin partir un carácter)
        texto.resize(n);
    }
    for (auto & d : v)
        if (minus(d.texto) == minus(texto)) {
            if (!nube || d.nube) return false;
            d.nube = true;  // (ya se sabía por aquí, y ahora también se lo has dicho a uno de ellos)
            return true;
        }
    v.push_back({texto, ahora("%Y-%m-%d"), nube, sola});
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
        "Long-term memory: what you know about the user from other conversations. Use it when it's relevant, "
        "without repeating it when it isn't:\n";
    for (const auto & d : v) s += "- " + d.texto + "\n";
    return s;
}

// La que va en un chat: la que puede ver ese modelo y, si no cabe toda, la que tiene que ver con lo que se pregunta y la más nueva.
inline std::vector<DatoMemoria> memoria_que_va(const std::vector<DatoMemoria> & v, bool para_nube, const std::string & texto, size_t max_letras) {
    std::vector<std::pair<int, size_t>> orden;
    std::set<std::string> palabras;
    {
        std::string p;
        for (const char c : minus(texto) + " ") {
            if (std::isalnum((unsigned char) c) || (unsigned char) c >= 0x80) p += c;
            else { if (p.size() >= 4) palabras.insert(p); p.clear(); }
        }
    }
    for (size_t i = 0; i < v.size(); ++i) {
        if (para_nube && !v[i].nube) continue;
        const std::string t = minus(v[i].texto);
        int n = 0;
        for (const auto & p : palabras) n += t.find(p) != std::string::npos;
        orden.push_back({n * 1000 + (int) i, i});
    }
    std::sort(orden.rbegin(), orden.rend());
    std::vector<size_t> van;
    size_t letras = 0;
    for (const auto & [n, i] : orden) {
        if (!van.empty() && letras + v[i].texto.size() > max_letras) continue;
        letras += v[i].texto.size() + 3;
        van.push_back(i);
    }
    std::sort(van.begin(), van.end());
    std::vector<DatoMemoria> r;
    for (const size_t i : van) r.push_back(v[i]);
    return r;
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
