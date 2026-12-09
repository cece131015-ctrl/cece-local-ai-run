// plugins.hpp - plugins para las IAs: herramientas que el modelo puede llamar durante el chat (con cualquier motor).
//   <datos>/plugins/<nombre>/plugin.json  +  los scripts que use.  Mira plugins/ y el README.
//   {"nombre":"hora","descripcion":"...","herramientas":[{"nombre":"hora_actual","descripcion":"...",
//     "parametros":{"zona":"texto opcional"},"comando":"python3 hora.py"}]}
// El comando recibe los argumentos como JSON por la entrada estándar y escribe el resultado por la salida (se corta a 6000 letras).
// El modelo pide una herramienta escribiendo  <herramienta>{"nombre":"...","args":{...}}</herramienta>  y SIEMPRE se te pregunta antes
// de ejecutarla [s/N/t = sí a todas las de esta sesión].  Integrados: leer_archivo y listar_carpeta (plugin «archivos»).
#pragma once

#include "util.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>

namespace cece {

constexpr size_t kPluginMaxSalida = 6000;

struct HerramientaPlugin {
    std::string plugin, nombre, descripcion, comando;
    nlohmann::json parametros = nlohmann::json::object();
    fs::path carpeta;          // dónde se ejecuta el comando
    bool integrada = false;
};

inline fs::path carpeta_plugins() { return carpeta_datos() / "plugins"; }

inline std::vector<HerramientaPlugin> cargar_plugins() {
    std::vector<HerramientaPlugin> v;
    v.push_back({"archivos", "leer_archivo", "Lee un archivo de texto del equipo", "", {{"ruta", "ruta del archivo"}}, {}, true});
    v.push_back({"archivos", "listar_carpeta", "Lista los archivos de una carpeta", "", {{"ruta", "ruta de la carpeta"}}, {}, true});
    std::error_code ec;
    // <datos>/plugins y, si existe, ./plugins (la carpeta desde la que lanzas el programa, por ejemplo el repositorio)
    std::vector<fs::path> carpetas = {carpeta_plugins()};
    const fs::path aqui = fs::current_path(ec) / "plugins";
    if (fs::is_directory(aqui, ec) && fs::weakly_canonical(aqui, ec) != fs::weakly_canonical(carpeta_plugins(), ec)) carpetas.push_back(aqui);
    for (const fs::path & carpeta : carpetas) {
    if (!fs::is_directory(carpeta, ec)) continue;
    for (const auto & d : fs::directory_iterator(carpeta, ec)) {
        const fs::path pj = d.path() / "plugin.json";
        if (!fs::exists(pj, ec)) continue;
        try {
            std::ifstream f(pj, std::ios::binary);
            const nlohmann::json j = nlohmann::json::parse(f);
            const std::string nom = j.value("nombre", d.path().filename().string());
            for (const auto & h : j.value("herramientas", nlohmann::json::array())) {
                HerramientaPlugin x;
                x.plugin = nom;
                x.nombre = h.value("nombre", "");
                x.descripcion = h.value("descripcion", "");
                x.comando = h.value("comando", "");
                if (h.contains("parametros") && h["parametros"].is_object()) x.parametros = h["parametros"];
                x.carpeta = d.path();
                if (!x.nombre.empty() && !x.comando.empty()) v.push_back(x);
            }
        } catch (const std::exception &) {
            // plugin roto: se ignora
        }
    }
    }
    return v;
}

// Bloque que se añade a las instrucciones de sistema para que el modelo sepa qué herramientas tiene.
inline std::string plugins_bloque(const std::vector<HerramientaPlugin> & v) {
    if (v.empty()) return "";
    std::string s = "Tienes herramientas. Para usar una, responde SOLO con una línea\n"
                    "<herramienta>{\"nombre\":\"NOMBRE\",\"args\":{...}}</herramienta>\n"
                    "y espera el resultado antes de seguir. Herramientas:\n";
    for (const auto & h : v) s += "- " + h.nombre + " " + h.parametros.dump() + ": " + h.descripcion + "\n";
    return s;
}

struct LlamadaPlugin {
    std::string nombre;
    nlohmann::json args = nlohmann::json::object();
};

inline bool plugins_buscar_llamada(const std::string & texto, LlamadaPlugin & ll) {
    const std::string ini = "<herramienta>", fin = "</herramienta>";
    const size_t i = texto.find(ini);
    if (i == std::string::npos) return false;
    const size_t j = texto.find(fin, i + ini.size());
    if (j == std::string::npos) return false;
    try {
        const nlohmann::json x = nlohmann::json::parse(texto.substr(i + ini.size(), j - i - ini.size()));
        ll.nombre = x.value("nombre", "");
        if (x.contains("args") && x["args"].is_object()) ll.args = x["args"];
        return !ll.nombre.empty();
    } catch (const std::exception &) {
        return false;
    }
}

inline std::string plugins_cortar(std::string s) {
    if (s.size() > kPluginMaxSalida) { s.resize(kPluginMaxSalida); s += "\n[…cortado]"; }
    return s;
}

inline std::string plugins_ejecutar(const std::vector<HerramientaPlugin> & v, const LlamadaPlugin & ll) {
    const HerramientaPlugin * h = nullptr;
    for (const auto & x : v) if (x.nombre == ll.nombre) { h = &x; break; }
    if (!h) return "error: no existe la herramienta «" + ll.nombre + "»";
    if (h->integrada) {
        const std::string r = ll.args.value("ruta", "");
        std::error_code ec;
        if (r.empty()) return "error: falta «ruta»";
        const fs::path p = ruta(r);
        if (h->nombre == "listar_carpeta") {
            if (!fs::is_directory(p, ec)) return "error: no es una carpeta";
            std::string s;
            for (const auto & d : fs::directory_iterator(p, ec)) s += (d.is_directory(ec) ? "[carpeta] " : "") + d.path().filename().string() + "\n";
            return plugins_cortar(s);
        }
        if (!fs::is_regular_file(p, ec)) return "error: no es un archivo";
        std::ifstream f(p, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return plugins_cortar(s);
    }
    std::string comando = h->comando;
#ifdef _WIN32
    if (comando.rfind("python3 ", 0) == 0) comando = "python " + comando.substr(8);   // en Windows Python se llama «python»
#endif
    const fs::path tmp = fs::temp_directory_path() / "cece-plugin-args.json";
    if (!escribir_archivo(tmp, ll.args.dump())) return "error: no pude escribir los argumentos";
    // Los plugins en Python leen y escriben UTF-8 (en Windows usarían la página de códigos del sistema y romperían los
    // acentos y cualquier carácter que no sea latino).
#ifdef _WIN32
    _putenv_s("PYTHONUTF8", "1");
    _putenv_s("PYTHONIOENCODING", "utf-8");
    const std::string cmd = "cd /d \"" + h->carpeta.string() + "\" && " + comando + " < \"" + tmp.string() + "\" 2>&1";
    FILE * p = _popen(cmd.c_str(), "r");
#else
    setenv("PYTHONUTF8", "1", 1);
    setenv("PYTHONIOENCODING", "utf-8", 1);
    // Como mucho 60 s; macOS no trae la orden «timeout», así que solo se usa si existe.
    const std::string cmd = "cd '" + h->carpeta.string() + "' && if command -v timeout >/dev/null 2>&1; then timeout 60 " + comando +
                            "; else " + comando + "; fi < '" + tmp.string() + "' 2>&1";
    FILE * p = popen(cmd.c_str(), "r");
#endif
    if (!p) return "error: no pude ejecutar el plugin";
    std::string s;
    char b[2048];
    while (std::fgets(b, sizeof b, p) && s.size() <= kPluginMaxSalida) s += b;
#ifdef _WIN32
    _pclose(p);
#else
    pclose(p);
#endif
    return plugins_cortar(s);
}

}  // namespace cece
