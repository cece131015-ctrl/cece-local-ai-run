// repos.hpp - 🐙 plugins de GitHub: con la URL basta (cece plugins install https://github.com/DUEÑO/REPO).
//
// Lo hace la parte en Rust (rust/src/repo.rs y recetas.rs); aquí están la puerta y lo que usa el resto del programa.
//   <datos>/plugins-github/<dueño>__<repo>/cece-repo.json   qué trae (skills, agentes, comandos, servidores MCP, herramientas)
//   <datos>/plugins-github/<dueño>__<repo>/archivos/…       solo lo que hace falta de él
// De un repositorio ajeno no se ejecuta nada por instalarlo: ni sus instaladores ni sus «hooks».  Las skills son texto que lee
// la IA; las herramientas que ponen programas en marcha no se cargan hasta que el usuario lo dice (repos::permitido).
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

#if defined(CECE_CON_RS)
#include "cece_rs.h"
#endif

namespace cece {
std::vector<std::string> plugins_apagados();  // (plugins.hpp)

namespace repos {
using json = nlohmann::json;

inline bool disponible() {
#if defined(CECE_CON_RS)
    return true;
#else
    return false;
#endif
}

// 🦀 Una petición a la parte en Rust.  Con error, devuelve null y lo deja en `err`.
inline json pedir(const json & p, std::string & err) {
#if defined(CECE_CON_RS)
    char * t = cece_rs(p.dump(-1, ' ', false, json::error_handler_t::replace).c_str());
    json r = t ? json::parse(t, nullptr, false) : json();
    cece_rs_soltar(t);
    if (r.is_object() && r.value("ok", false)) return r;
    err = r.is_object() ? r.value("error", "unknown error") : "the Rust part didn't answer";
#else
    (void) p;
    err = "this copy of Cece was built without Rust, and GitHub plugins need it: run the installer again";
#endif
    return json();
}

inline fs::path carpeta() { return carpeta_datos() / "plugins-github"; }

// Los instalados: sus fichas (sin la lista de recetas) y dónde están.
struct Puesto {
    std::string nombre;
    fs::path dir;
    json ficha;
};
inline std::vector<Puesto> instalados() {
    std::vector<Puesto> v;
    std::error_code ec;
    if (!fs::is_directory(carpeta(), ec)) return v;
    for (const auto & d : fs::directory_iterator(carpeta(), ec)) {
        const std::string n = ruta_txt(d.path().filename());
        if (n.empty() || n[0] == '.' || contiene(n, ".nueva") || contiene(n, ".vieja")) continue;
        std::string t;
        if (!leer_archivo(d.path() / "cece-repo.json", t)) continue;
        json j = json::parse(t, nullptr, false);
        if (!j.is_object() || !j.contains("nombre") || !j["nombre"].is_string()) continue;
        j.erase("recetas");
        v.push_back({j["nombre"].get<std::string>(), d.path(), std::move(j)});
    }
    std::sort(v.begin(), v.end(), [](const Puesto & a, const Puesto & b) { return a.nombre < b.nombre; });
    return v;
}
inline bool hay() {
    std::error_code ec;
    return disponible() && fs::is_directory(carpeta(), ec) && fs::directory_iterator(carpeta(), ec) != fs::directory_iterator();
}

// ¿Es una carpeta de aquí dentro?
inline bool es_suya(const fs::path & p) {
    const fs::path r = p.lexically_relative(carpeta());
    return !p.empty() && !r.empty() && *r.begin() != "..";
}
// La URL con la que se puso (con su rama y su carpeta).
inline std::string su_url(const Puesto & p) {
    const std::string rama = p.ficha.value("rama", ""), dentro = p.ficha.value("dentro", "");
    return p.ficha.value("url", "") + (rama.empty() ? "" : "/tree/" + rama + (dentro.empty() ? "" : "/" + dentro));
}

// ▶ Las herramientas de los plugins que ejecutan programas: solo si el usuario dijo que sí para ese commit.
inline fs::path archivo_permisos() { return carpeta_usuario() / "plugins-github.json"; }
inline json permisos() {
    std::string t;
    const json j = leer_archivo(archivo_permisos(), t) ? json::parse(t, nullptr, false) : json();
    return j.is_object() ? j : json::object();
}
inline bool permitido(const Puesto & p) {
    const json j = permisos();
    return j.contains(p.nombre) && j[p.nombre].is_string() && j[p.nombre] == p.ficha.value("commit", "?");
}
inline bool permitir(const Puesto & p, bool si) {
    json j = permisos();
    if (si) j[p.nombre] = p.ficha.value("commit", "?");
    else j.erase(p.nombre);
    return escribir_archivo(archivo_permisos(), j.dump(2));
}

// ------------------------------------------------------------------ 📚 recetas (skills, agentes y comandos)
inline json recetas(const char * op, json p, std::string & err) {
    p["op"] = op;
    p["carpeta"] = ruta_txt(carpeta());
    p["apagados"] = plugins_apagados();
    return pedir(p, err);
}

// Lo que se le dice a la IA de las skills: que las hay y las que más encajan con lo que se pidió AL PRINCIPIO del chat (así las
// instrucciones no cambian en cada mensaje, y un modelo de este equipo no tiene que volver a leerlo todo).
inline std::string bloque(const std::string & pregunta) {
    if (!hay()) return "";
    std::string err;
    const json r = recetas("recetas.buscar", {{"texto", pregunta}, {"max", 4}, {"seguras", true}}, err);
    if (!r.is_object() || r.value("total", 0) == 0) return "";
    std::string s = fmt("The user has installed %d skills (instructions written by others for specific tasks). ", r.value("total", 0));
    if (r["recetas"].empty()) return s + "If a task is long or specialised, look for one with the tool «usar_skill» ({\"buscar\": \"words in English\"}); for the rest, just do it.";
    s += "If one of these fits what the user asks, read it first with the tool «usar_skill» ({\"nombre\": \"…\"}) and follow it:";
    for (const auto & x : r["recetas"]) s += "\n- " + x.value("entero", "") + ": " + cortar(x.value("descripcion", ""), 160);
    return s;
}

// La herramienta de la IA: buscar una skill, leerla o leer uno de sus archivos.
inline std::string usar(const json & args, size_t max = 24000) {
    const auto t = [&](const char * k) { return args.contains(k) && args[k].is_string() ? recortar(args[k].get<std::string>()) : std::string(); };
    std::string err;
    if (t("nombre").empty()) {
        if (t("buscar").empty()) return "error: give «nombre» (to read a skill) or «buscar» (to look for one)";
        const json r = recetas("recetas.buscar", {{"texto", t("buscar")}, {"max", 8}}, err);
        if (!r.is_object()) return "error: " + err;
        if (r["recetas"].empty()) return "No skill is about that: do it without one.";
        std::string s;
        for (const auto & x : r["recetas"]) s += "- " + x.value("entero", "") + ": " + cortar(x.value("descripcion", ""), 220) + "\n";
        return s;
    }
    const json r = recetas("recetas.leer", {{"nombre", t("nombre")}, {"archivo", t("archivo")}, {"argumentos", t("argumentos")}, {"max", max}}, err);
    if (!r.is_object()) return "error: " + err;
    std::string s = r.value("texto", "");
    if (r.contains("archivos") && !r["archivos"].empty()) {
        s += "\n\n[Its folder: " + r.value("carpeta", "") + " · its other files (read one with «archivo»):";
        for (const auto & f : r["archivos"]) s += " " + f.get<std::string>();
        s += "]";
    }
    return s;
}

// ⌨️ «/nombre lo que quieras»: las instrucciones de esa skill (o comando, o agente) van con el mensaje, delante de lo escrito.
// Devuelve lo que se adjunta, o vacío si no es ninguna.  `nombre`: cuál es.
inline std::string con_barra(const std::string & escrito, std::string & nombre, size_t max = 24000) {
    const std::string t = recortar(escrito);
    if (t.size() < 2 || t[0] != '/' || !hay()) return "";
    const size_t i = t.find_first_of(" \t\r\n");
    const std::string que = t.substr(1, i == std::string::npos ? std::string::npos : i - 1), args = i == std::string::npos ? "" : recortar(t.substr(i));
    if (que.empty() || que.size() > 140 || que.find('/') != std::string::npos) return "";
    std::string err;
    const json r = recetas("recetas.leer", {{"nombre", que}, {"argumentos", args}, {"max", max}}, err);
    if (!r.is_object()) return "";
    nombre = r.value("nombre", que);
    std::string s = "[Instructions of «" + nombre + "», which the user has chosen for this message. Follow them.]\n" + r.value("texto", "");
    if (r.contains("archivos") && !r["archivos"].empty()) s += "\n[Its other files are in " + r.value("carpeta", "") + "]";
    return s + "\n[End of the instructions of «" + nombre + "»]";
}

}  // namespace repos
}  // namespace cece
