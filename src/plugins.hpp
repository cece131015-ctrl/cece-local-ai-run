// plugins.hpp - plugins para las IAs: herramientas que el modelo puede llamar durante el chat (con cualquier motor).
//
//   <datos>/plugins/<nombre>/plugin.json  +  los archivos que use, en CUALQUIER lenguaje.
//   {"nombre":"hora","descripcion":"...","herramientas":[{"nombre":"hora_actual","descripcion":"...",
//     "parametros":{"zona":"texto opcional"},  <cómo se ejecuta>}]}
//
// Cómo se ejecuta una herramienta (un «paso»):
//   "archivo": "x.py"                 el intérprete se elige por la extensión (py, js, ts, ps1, sh, bat, rb, php, pl, lua,
//                                     go, java, r, jl, swift, dart, exe...).  Puede ser una lista: se usa el primero
//                                     cuyo lenguaje esté instalado (["x.js", "x.py", "x.ps1"]).
//   "comando": "node x.js --rapido"   una orden completa, si prefieres escribirla tú.
//   "argumentos": "guardar"           se añade detrás del archivo o del comando.
//   "compilar": "rustc x.rs -o x" + "crea": "x"   para lenguajes compilados: se compila la primera vez (si «crea» no existe).
//   Cualquier campo admite variantes por sistema, que mandan sobre el general: _windows, _unix (Linux y macOS), _linux, _mac.
// Varios lenguajes en una misma herramienta: "pasos": [ {paso}, {paso}, ... ].  El primer paso recibe los argumentos
// (JSON) por la entrada estándar; cada paso siguiente recibe la salida del anterior.  Lo que escribe el último es lo que lee
// la IA (se corta a 6000 letras).  Todos los pasos tienen además estas variables: CECE_ARGS (los argumentos en JSON),
// CECE_PASO, CECE_PASOS, CECE_PLUGIN (su carpeta), CECE_DATOS y CECE_CARPETA_USUARIO (UserAndChats).
//
// El modelo pide una herramienta escribiendo  <herramienta>{"nombre":"...","args":{...}}</herramienta>  y SIEMPRE se te
// pregunta antes de ejecutarla [s/N/t = sí a todas las de esta sesión].  Integrados: leer_archivo y listar_carpeta.
// Los plugins de serie (carpeta plugins/ del repositorio) van dentro del programa y se instalan solos; las plantillas para
// crear plugins nuevos (carpeta plantillas/) también:  cece-local-ai-run plugins nuevo <nombre> --lenguajes python,javascript
#pragma once

#include "repos.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <cstdio>

#if __has_include("plugins_de_serie.hpp") && __has_include("plantillas_plugins.hpp")
#include "plantillas_plugins.hpp"
#include "plugins_de_serie.hpp"
#define CECE_HAY_INCRUSTADOS 1
#endif

namespace cece {

constexpr size_t kPluginMaxSalida = 6000;       // lo que lee la IA (las skills, más: ver repos::usar)
constexpr size_t kPluginMaxPaso = 1u << 20;     // lo que pasa de un paso al siguiente

// Un paso ya resuelto para este equipo: la orden que se ejecuta y, si falta algo, qué.
struct PasoPlugin {
    std::string comando, compilar, crea, lenguaje, falta;
};

struct HerramientaPlugin {
    std::string plugin, nombre, descripcion;
    nlohmann::json parametros = nlohmann::json::object();
    fs::path carpeta;          // dónde se ejecuta
    bool integrada = false;
    std::vector<PasoPlugin> pasos;
    std::string falta;         // vacío = se puede usar en este equipo

    std::string lenguajes() const {
        if (integrada) return "integrada";
        std::string s;
        for (const auto & p : pasos) s += (s.empty() ? "" : " → ") + (p.lenguaje.empty() ? std::string("?") : p.lenguaje);
        return s;
    }
};

inline fs::path carpeta_plugins() { return carpeta_datos() / "plugins"; }

// ------------------------------------------------------------------ sistema: variantes, programas instalados
inline const std::vector<std::string> & sufijos_sistema() {
#if defined(_WIN32)
    static const std::vector<std::string> s = {"_windows", ""};
#elif defined(__APPLE__)
    static const std::vector<std::string> s = {"_mac", "_unix", ""};
#else
    static const std::vector<std::string> s = {"_linux", "_unix", ""};
#endif
    return s;
}

// El campo `k` con la variante más concreta para este sistema (k_windows, k_mac, k_linux, k_unix o k).
inline const nlohmann::json * campo_sistema(const nlohmann::json & j, const std::string & k) {
    for (const auto & s : sufijos_sistema()) {
        const auto it = j.find(k + s);
        if (it != j.end() && !it->is_null()) return &*it;
    }
    return nullptr;
}
inline std::string texto_sistema(const nlohmann::json & j, const std::string & k) {
    const nlohmann::json * v = campo_sistema(j, k);
    return v && v->is_string() ? v->get<std::string>() : "";
}

// Primera palabra de una orden (respetando comillas).
inline std::string primer_token(const std::string & c) {
    size_t i = 0;
    while (i < c.size() && c[i] == ' ') ++i;
    if (i < c.size() && c[i] == '"') {
        const size_t f = c.find('"', i + 1);
        return c.substr(i + 1, f == std::string::npos ? std::string::npos : f - i - 1);
    }
    const size_t f = c.find(' ', i);
    return c.substr(i, f == std::string::npos ? std::string::npos : f - i);
}

// ¿Se puede ejecutar `prog` (en el PATH, o una ruta relativa a la carpeta del plugin)?
inline bool hay_programa(const std::string & prog, const fs::path & carpeta) {
    if (prog.empty()) return false;
    std::error_code ec;
    auto vale = [&](const fs::path & p) { return fs::exists(p, ec) && !fs::is_directory(p, ec); };
#ifdef _WIN32
    std::vector<std::string> exts = {""};
    if (ruta(prog).extension().empty()) {
        const std::string pe = entorno("PATHEXT");
        for (const auto & e : partir(pe.empty() ? ".COM;.EXE;.BAT;.CMD" : pe, ';')) if (!e.empty()) exts.push_back(e);
    }
    const char sep = ';';
#else
    const std::vector<std::string> exts = {""};
    const char sep = ':';
#endif
    if (prog.find('/') != std::string::npos || prog.find('\\') != std::string::npos) {
        fs::path p = ruta(prog);
        if (p.is_relative()) p = carpeta / p;
        for (const auto & e : exts) {
            fs::path q = p;
            q += e;
            if (vale(q)) return true;
        }
        return false;
    }
#ifdef _WIN32
    for (const auto & e : exts) if (vale(carpeta / (prog + e))) return true;  // cmd mira primero en la carpeta actual
#endif
    for (const auto & d : partir(entorno("PATH"), sep)) {
        if (d.empty()) continue;
        for (const auto & e : exts) if (vale(ruta(d) / (prog + e))) return true;
    }
    return false;
}

// Intérpretes posibles para cada extensión, en orden de preferencia.
inline std::vector<std::string> interpretes_de(const std::string & ext) {
#ifdef _WIN32
    if (ext == "py") return {"py -3", "python", "python3"};
    if (ext == "ps1") return {"powershell -NoProfile -ExecutionPolicy Bypass -File", "pwsh -NoProfile -ExecutionPolicy Bypass -File"};
    if (ext == "bat" || ext == "cmd") return {"cmd /d /c"};
    if (ext == "sh" || ext == "bash") {
        // El bash de Git para Windows (el «bash» del PATH puede ser el de WSL, que no ve las rutas de Windows).
        std::vector<std::string> r;
        for (const char * v : {"ProgramFiles", "ProgramW6432", "LOCALAPPDATA"}) {
            const std::string b = entorno(v);
            if (b.empty()) continue;
            const fs::path g = std::string(v) == "LOCALAPPDATA" ? ruta(b) / "Programs" / "Git" / "bin" / "bash.exe"
                                                                : ruta(b) / "Git" / "bin" / "bash.exe";
            std::error_code ec;
            if (fs::exists(g, ec) && std::find(r.begin(), r.end(), "\"" + ruta_txt(g) + "\"") == r.end()) r.push_back("\"" + ruta_txt(g) + "\"");
        }
        r.push_back("bash");
        return r;
    }
#else
    if (ext == "py") return {"python3", "python"};
    if (ext == "ps1") return {"pwsh -NoProfile -File"};
    if (ext == "sh" || ext == "bash") return {"bash", "sh"};
    if (ext == "bat" || ext == "cmd") return {};
#endif
    if (ext == "js" || ext == "mjs" || ext == "cjs") return {"node", "bun", "deno run -A"};
    if (ext == "ts" || ext == "mts") return {"deno run -A", "bun", "node"};
    if (ext == "rb") return {"ruby"};
    if (ext == "php") return {"php"};
    if (ext == "pl") return {"perl"};
    if (ext == "lua") return {"lua", "lua5.4", "luajit"};
    if (ext == "go") return {"go run"};
    if (ext == "java") return {"java"};
    if (ext == "r") return {"Rscript"};
    if (ext == "jl") return {"julia"};
    if (ext == "swift") return {"swift"};
    if (ext == "dart") return {"dart run"};
    if (ext == "exs") return {"elixir"};
    if (ext == "kts") return {"kotlin"};
    if (ext == "hs") return {"runghc"};
    if (ext == "fsx") return {"dotnet fsi"};
    return {};
}

inline std::string nombre_lenguaje(const std::string & ext) {
    static const std::pair<const char *, const char *> t[] = {
        {"py", "Python"}, {"js", "JavaScript"}, {"mjs", "JavaScript"}, {"cjs", "JavaScript"}, {"ts", "TypeScript"},
        {"mts", "TypeScript"}, {"ps1", "PowerShell"}, {"sh", "Bash"}, {"bash", "Bash"}, {"bat", "CMD"}, {"cmd", "CMD"},
        {"rb", "Ruby"}, {"php", "PHP"}, {"pl", "Perl"}, {"lua", "Lua"}, {"go", "Go"}, {"java", "Java"}, {"rs", "Rust"},
        {"c", "C"}, {"cpp", "C++"}, {"cc", "C++"}, {"cxx", "C++"}, {"r", "R"}, {"jl", "Julia"}, {"swift", "Swift"},
        {"dart", "Dart"}, {"exs", "Elixir"}, {"kts", "Kotlin"}, {"hs", "Haskell"}, {"fsx", "F#"}, {"exe", "programa"}};
    for (const auto & x : t) if (ext == x.first) return x.second;
    return ext.empty() ? "programa" : ext;
}

inline std::string extension_de(const std::string & archivo) {
    std::string e = ruta_txt(ruta(archivo).extension());
    if (!e.empty() && e[0] == '.') e = e.substr(1);
    return minus(e);
}

// El lenguaje de una orden: la extensión de alguno de sus archivos o el nombre del programa.
inline std::string lenguaje_de_orden(const std::string & orden) {
    for (const auto & t : partir(orden, ' ')) {
        std::string x = t;
        x.erase(std::remove(x.begin(), x.end(), '"'), x.end());
        const std::string e = extension_de(x);
        if (!e.empty() && e != "exe" && nombre_lenguaje(e) != e) return nombre_lenguaje(e);
    }
    std::string p = minus(ruta_txt(ruta(primer_token(orden)).filename()));
    if (termina(p, ".exe")) p.resize(p.size() - 4);
    static const std::pair<const char *, const char *> t[] = {
        {"python3", "Python"}, {"python", "Python"}, {"py", "Python"}, {"node", "JavaScript"}, {"bun", "JavaScript"},
        {"deno", "TypeScript"}, {"powershell", "PowerShell"}, {"pwsh", "PowerShell"}, {"bash", "Bash"}, {"sh", "Bash"},
        {"cmd", "CMD"}, {"ruby", "Ruby"}, {"php", "PHP"}, {"perl", "Perl"}, {"lua", "Lua"}, {"go", "Go"}, {"java", "Java"},
        {"rustc", "Rust"}, {"cargo", "Rust"}, {"cc", "C"}, {"gcc", "C"}, {"clang", "C"}, {"c++", "C++"}, {"g++", "C++"},
        {"clang++", "C++"}, {"dotnet", ".NET"}};
    for (const auto & x : t) if (p == x.first) return x.second;
    return p.empty() ? "?" : p;
}

// La orden para ejecutar un archivo del plugin según su extensión (o "" y en `falta` lo que haría falta instalar).
inline std::string orden_de_archivo(const std::string & archivo, const fs::path & carpeta, std::string & falta, std::string & lenguaje) {
    const std::string ext = extension_de(archivo);
    lenguaje = nombre_lenguaje(ext);
    std::error_code ec;
    if (!fs::exists(carpeta / ruta(archivo), ec)) { falta = "the file " + archivo; return ""; }
    if (ext == "exe" || ext.empty()) {  // un programa ya compilado
#ifdef _WIN32
        return "\"" + archivo + "\"";
#else
        return "\"./" + archivo + "\"";
#endif
    }
    const auto cands = interpretes_de(ext);
    if (cands.empty()) { falta = "a program to open files ." + ext; return ""; }
    std::string nombres;
    for (const auto & c : cands) {
        if (hay_programa(primer_token(c), carpeta)) return c + " \"" + archivo + "\"";
        std::string n = ruta_txt(ruta(primer_token(c)).filename());
        if (nombres.find(n) == std::string::npos) nombres += (nombres.empty() ? "" : " o ") + n;
    }
    falta = nombres + " (" + lenguaje + ")";
    return "";
}

// En Windows Python se llama «py» o «python», casi nunca «python3».
inline std::string arreglar_python(const std::string & orden, const fs::path & carpeta) {
#ifdef _WIN32
    if (orden.rfind("python3 ", 0) == 0 && !hay_programa("python3", carpeta)) {
        if (hay_programa("py", carpeta)) return "py -3 " + orden.substr(8);
        return "python " + orden.substr(8);
    }
#else
    (void) carpeta;
#endif
    return orden;
}

inline PasoPlugin resolver_paso(const nlohmann::json & p, const fs::path & carpeta) {
    PasoPlugin r;
    const std::string args = texto_sistema(p, "argumentos");
    r.compilar = texto_sistema(p, "compilar");
    r.crea = texto_sistema(p, "crea");
    std::error_code ec;
    const bool compilar_antes = !r.compilar.empty() && !r.crea.empty() && !fs::exists(carpeta / ruta(r.crea), ec);
    const std::string orden = texto_sistema(p, "comando");
    if (!orden.empty()) {
        r.comando = arreglar_python(orden, carpeta) + (args.empty() ? "" : " " + args);
        r.lenguaje = lenguaje_de_orden(r.compilar.empty() ? r.comando : r.compilar);
        const std::string necesita = primer_token(compilar_antes ? r.compilar : r.comando);
        if (!hay_programa(necesita, carpeta)) r.falta = ruta_txt(ruta(necesita).filename()) + " (" + r.lenguaje + ")";
        return r;
    }
    std::vector<std::string> archivos;
    if (const nlohmann::json * a = campo_sistema(p, "archivo")) {
        if (a->is_string()) archivos.push_back(a->get<std::string>());
        else if (a->is_array())
            for (const auto & x : *a) if (x.is_string()) archivos.push_back(x.get<std::string>());
    }
    if (archivos.empty()) { r.falta = "«archivo» or «comando» in plugin.json"; return r; }
    std::string faltas;
    for (const auto & f : archivos) {
        std::string falta, leng;
        const std::string c = orden_de_archivo(f, carpeta, falta, leng);
        if (r.lenguaje.empty()) r.lenguaje = leng;
        if (!c.empty()) {
            r.comando = c + (args.empty() ? "" : " " + args);
            r.lenguaje = leng;
            r.falta.clear();
            return r;
        }
        faltas += (faltas.empty() ? "" : " o ") + falta;
    }
    if (archivos.size() > 1) {
        r.lenguaje.clear();
        for (const auto & f : archivos) r.lenguaje += (r.lenguaje.empty() ? "" : "/") + nombre_lenguaje(extension_de(f));
    }
    r.falta = faltas;
    return r;
}

// ------------------------------------------------------------------ encendidos y apagados
// 🔌 Los apagados no se ofrecen a la IA, pero siguen en el disco: <datos>/UserAndChats/plugins-apagados.json
inline fs::path archivo_apagados() { return carpeta_usuario() / "plugins-apagados.json"; }
inline std::vector<std::string> plugins_apagados() {
    std::string t;
    std::vector<std::string> v;
    const nlohmann::json j = leer_archivo(archivo_apagados(), t) ? nlohmann::json::parse(t, nullptr, false) : nlohmann::json();
    if (j.is_array()) for (const auto & x : j) if (x.is_string()) v.push_back(x.get<std::string>());
    return v;
}
inline bool plugin_encender(const std::string & nombre, bool si) {
    std::vector<std::string> v = plugins_apagados();
    v.erase(std::remove(v.begin(), v.end(), nombre), v.end());
    if (!si) v.push_back(nombre);
    return escribir_archivo(archivo_apagados(), nlohmann::json(v).dump(2));
}

// ------------------------------------------------------------------ cargar
// Con `todas`, también las que no se pueden usar en este equipo (para listarlas y decir qué falta).
inline std::vector<HerramientaPlugin> cargar_plugins(bool todas = false) {
    std::vector<HerramientaPlugin> v;
    const std::vector<std::string> apagados = todas ? std::vector<std::string>{} : plugins_apagados();
    const auto apagado = [&](const std::string & n) { return std::find(apagados.begin(), apagados.end(), n) != apagados.end(); };
    auto integrada = [](const char * n, const char * d, const char * p) {
        HerramientaPlugin h;
        h.plugin = "archivos";
        h.nombre = n;
        h.descripcion = d;
        h.parametros = {{"ruta", p}};
        h.integrada = true;
        return h;
    };
    if (!apagado("archivos")) {
        v.push_back(integrada("leer_archivo", "Reads a text file from the computer", "path of the file"));
        v.push_back(integrada("listar_carpeta", "Lists the files in a folder", "path of the folder"));
    }
    std::error_code ec;
    // 📚 Las skills de los plugins de GitHub: la IA las busca y las lee (son texto: no ejecuta nada).
    if (repos::hay()) {
        std::string err;
        const auto r = repos::recetas("recetas.lista", {{"max", 0}}, err);
        if (r.is_object() && r.value("total", 0) > 0) {
            HerramientaPlugin h;
            h.plugin = "skills";
            h.nombre = "usar_skill";
            h.descripcion = "Reads a skill (instructions for a task) by its «nombre», or looks for one with «buscar». «archivo»: one of its files";
            h.parametros = {{"nombre", "name of the skill"}, {"buscar", "words in English, to look for one"}, {"archivo", "optional: a file of that skill"}};
            h.integrada = true;
            v.push_back(h);
        }
    }
    // <datos>/plugins y, si existe, ./plugins (la carpeta desde la que lanzas el programa, por ejemplo el repositorio)
    std::vector<fs::path> carpetas = {carpeta_plugins()};
    const fs::path aqui = fs::current_path(ec) / "plugins";
    if (fs::is_directory(aqui, ec) && fs::weakly_canonical(aqui, ec) != fs::weakly_canonical(carpeta_plugins(), ec)) carpetas.push_back(aqui);
    std::vector<std::pair<std::string, std::vector<fs::path>>> grupos;  // (de quién son: vacío, cada una dice su nombre)
    for (const fs::path & carpeta : carpetas) {
        if (!fs::is_directory(carpeta, ec)) continue;
        std::vector<fs::path> dirs;
        for (const auto & d : fs::directory_iterator(carpeta, ec)) dirs.push_back(d.path());
        std::sort(dirs.begin(), dirs.end());
        grupos.push_back({"", dirs});
    }
    // 🐙 Los de GitHub que traen herramientas: al final (los de aquí mandan) y, sin el sí del usuario, solo para enseñarlos.
    if (repos::hay())
        for (const auto & p : repos::instalados()) {
            const bool si = repos::permitido(p);
            if (!p.ficha.contains("plugins") || p.ficha["plugins"].empty() || (!si && !todas)) continue;
            std::vector<fs::path> dirs;
            for (const auto & x : p.ficha["plugins"]) dirs.push_back(p.dir / "archivos" / ruta(x.value("carpeta", "")));
            grupos.push_back({(si ? "" : "?") + p.nombre, dirs});
        }
    for (const auto & [quien, dirs] : grupos) {
        const bool sin_permiso = !quien.empty() && quien[0] == '?';
        const std::string de = sin_permiso ? quien.substr(1) : quien;
        for (const fs::path & dir : dirs) {
            const fs::path pj = dir / "plugin.json";
            if (!fs::exists(pj, ec)) continue;
            try {
                std::ifstream f(pj, std::ios::binary);
                const nlohmann::json j = nlohmann::json::parse(f);
                const std::string nom = de.empty() ? j.value("nombre", ruta_txt(dir.filename())) : de;
                if (apagado(nom)) continue;
                for (const auto & h : j.value("herramientas", nlohmann::json::array())) {
                    HerramientaPlugin x;
                    x.plugin = nom;
                    x.nombre = h.value("nombre", "");
                    x.descripcion = h.value("descripcion", "");
                    if (h.contains("parametros") && h["parametros"].is_object()) x.parametros = h["parametros"];
                    x.carpeta = dir;
                    if (x.nombre.empty()) continue;
                    bool repetida = false;  // la primera que aparece manda (la de <datos> sobre la de ./plugins)
                    for (const auto & y : v) repetida |= y.nombre == x.nombre;
                    if (repetida) continue;
                    if (h.contains("pasos") && h["pasos"].is_array()) {
                        for (const auto & p : h["pasos"]) if (p.is_object()) x.pasos.push_back(resolver_paso(p, dir));
                    } else {
                        x.pasos.push_back(resolver_paso(h, dir));
                    }
                    if (x.pasos.empty()) x.falta = "empty «pasos» in plugin.json";
                    for (size_t i = 0; i < x.pasos.size() && x.falta.empty(); ++i)
                        if (!x.pasos[i].falta.empty())
                            x.falta = (x.pasos.size() > 1 ? "paso " + std::to_string(i + 1) + ": " : "") + x.pasos[i].falta;
                    if (sin_permiso) x.falta = "your permission: cece plugins allow " + de;
                    if (x.falta.empty() || todas) v.push_back(x);
                }
            } catch (const std::exception &) {
                // plugin roto: se ignora (cece-local-ai-run plugins lo enseña)
            }
        }
    }
    return v;
}

// Bloque que se añade a las instrucciones de sistema para que el modelo sepa qué herramientas tiene.  Con muchos plugins
// y un modelo de contexto pequeño no cabría: si pasa de `max_letras`, va resumido (sin descripciones) y, si ni así cabe,
// no va.  `modo` dice qué pasó: 0 entero, 1 resumido, 2 sin plugins.
inline std::string plugins_bloque(const std::vector<HerramientaPlugin> & v, size_t max_letras = (size_t) -1, int * modo = nullptr) {
    if (modo) *modo = 0;
    if (v.empty()) return "";
    const std::string cab = "You have tools. To use one, answer with ONLY one line\n"
                            "<herramienta>{\"nombre\":\"NOMBRE\",\"args\":{...}}</herramienta>\n"
                            "and wait for the result before going on. Tools:\n";
    std::string s = cab, corto = cab;
    for (const auto & h : v) {
        if (!h.falta.empty()) continue;
        s += "- " + h.nombre + " " + h.parametros.dump() + ": " + h.descripcion + "\n";
        corto += "- " + h.nombre + " " + h.parametros.dump() + "\n";
    }
    if (s.size() <= max_letras) return s;
    if (modo) *modo = corto.size() <= max_letras ? 1 : 2;
    return corto.size() <= max_letras ? corto : "";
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

inline std::string plugins_cortar(std::string s, size_t max = kPluginMaxSalida) {
    if (s.size() > max) { s.resize(max); s += "\n[…cortado]"; }
    return s;
}

// ------------------------------------------------------------------ ejecutar
inline void poner_variable(const char * k, const std::string & v) { poner_entorno(k, v); }

inline std::string comillas_sh(const std::string & s) {
    std::string r = "'";
    for (char c : s) r += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return r + "'";
}

// Ejecuta `orden` en `carpeta` con `entrada` como entrada estándar y deja en `salida` lo que escribe.  Los errores (stderr)
// van a `errores` si se indica (así no se mezclan con los datos que pasan al paso siguiente); si no, junto a la salida.
// Devuelve el código de salida (124 = se pasó de tiempo, solo en Linux/macOS).
inline int ejecutar_orden_plugin(const fs::path & carpeta, const std::string & orden, const fs::path & entrada, std::string & salida,
                                 size_t max = kPluginMaxPaso, const fs::path & errores = {}) {
#ifdef _WIN32
    const std::string err = errores.empty() ? std::string(" 2>&1") : " 2> \"" + ruta_txt(errores) + "\"";
    const std::string cmd = "cd /d \"" + ruta_txt(carpeta) + "\" && " + orden + " < " +
                            (entrada.empty() ? std::string("NUL") : "\"" + ruta_txt(entrada) + "\"") + err;
    FILE * p = abrir_proceso(cmd, "rb");
#else
    const std::string err = errores.empty() ? std::string(" 2>&1") : " 2> " + comillas_sh(ruta_txt(errores));
    const std::string cmd = "cd " + comillas_sh(ruta_txt(carpeta)) + " && if command -v timeout >/dev/null 2>&1; then timeout 120 " +
                            orden + "; else " + orden + "; fi < " + (entrada.empty() ? std::string("/dev/null") : comillas_sh(ruta_txt(entrada))) +
                            err;
    FILE * p = abrir_proceso(cmd, "r");
#endif
    if (!p) return -1;
    char b[4096];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, p)) > 0)
        if (salida.size() < max) salida.append(b, std::min(n, max - salida.size()));  // se sigue leyendo para no bloquearlo
    return cerrar_proceso(p);
}

inline const HerramientaPlugin * plugins_buscar(const std::vector<HerramientaPlugin> & v, const std::string & nombre) {
    for (const auto & x : v) if (x.nombre == nombre) return &x;
    return nullptr;
}

inline std::string plugins_ejecutar(const std::vector<HerramientaPlugin> & v, const LlamadaPlugin & ll) {
    const HerramientaPlugin * h = plugins_buscar(v, ll.nombre);
    if (!h) return "error: there's no tool «" + ll.nombre + "»";
    if (h->nombre == "usar_skill") return repos::usar(ll.args);
    if (h->integrada) {
        const std::string r = ll.args.value("ruta", "");
        std::error_code ec;
        if (r.empty()) return "error: «ruta» is missing";
        const fs::path p = ruta(r);
        if (h->nombre == "listar_carpeta") {
            if (!fs::is_directory(p, ec)) return "error: it isn't a folder";
            std::string s;
            for (const auto & d : fs::directory_iterator(p, ec)) s += (d.is_directory(ec) ? "[folder] " : "") + ruta_txt(d.path().filename()) + "\n";
            return plugins_cortar(s);
        }
        if (!fs::is_regular_file(p, ec)) return "error: it isn't a file";
        std::ifstream f(p, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return plugins_cortar(s);
    }
    if (!h->falta.empty()) return "error: to use «" + h->nombre + "» you need to install " + h->falta;
    // Lo que verán todos los pasos.  Python lee y escribe UTF-8 (en Windows usaría la página de códigos del sistema).
    poner_variable("PYTHONUTF8", "1");
    poner_variable("PYTHONIOENCODING", "utf-8");
    poner_variable("CECE_ARGS", ll.args.dump());
    poner_variable("CECE_PLUGIN", ruta_txt(h->carpeta));
    poner_variable("CECE_DATOS", ruta_txt(carpeta_datos()));
    poner_variable("CECE_CARPETA_USUARIO", ruta_txt(ruta_usuario()));
    poner_variable("CECE_PASOS", std::to_string(h->pasos.size()));
    static unsigned contador = 0;
    std::string entrada = ll.args.dump();
    std::error_code ec;
    for (size_t i = 0; i < h->pasos.size(); ++i) {
        const PasoPlugin & p = h->pasos[i];
        const std::string que = h->pasos.size() > 1 ? fmt("step %zu (%s)", i + 1, p.lenguaje.c_str()) : p.lenguaje;
        poner_variable("CECE_PASO", std::to_string(i + 1));
        if (!p.compilar.empty() && !p.crea.empty() && !fs::exists(h->carpeta / ruta(p.crea), ec)) {
            std::string s;
            const int rc = ejecutar_orden_plugin(h->carpeta, p.compilar, {}, s, kPluginMaxSalida);
            if (rc != 0 || !fs::exists(h->carpeta / ruta(p.crea), ec))
                return "error compiling " + que + ":\n" + plugins_cortar(s);
        }
        const std::string id = fmt("cece-plugin-%llu-%u", (unsigned long long) std::chrono::steady_clock::now().time_since_epoch().count(), ++contador);
        const fs::path tmp = fs::temp_directory_path(ec) / (id + ".txt"), tmp_err = fs::temp_directory_path(ec) / (id + ".err");
        if (!escribir_archivo(tmp, entrada)) return "error: couldn't write the input of " + que;
        std::string salida, errores;
        const int rc = ejecutar_orden_plugin(h->carpeta, p.comando, tmp, salida, kPluginMaxPaso, tmp_err);
        leer_archivo(tmp_err, errores);
        fs::remove(tmp, ec);
        fs::remove(tmp_err, ec);
        if (rc != 0) {
            const std::string motivo = rc == 124 ? " (took longer than 120 s)" : fmt(" (code %d)", rc);
            return "error in " + que + motivo + ":\n" + plugins_cortar(recortar(salida + "\n" + errores));
        }
        // Sin salida pero con errores (un fallo que no cambió el código de salida): se enseñan los errores.
        if (recortar(salida).empty() && !recortar(errores).empty()) return "error in " + que + ":\n" + plugins_cortar(recortar(errores));
        entrada = salida;
    }
    return plugins_cortar(entrada);
}

// ------------------------------------------------------------------ plugins de serie (dentro del programa)
inline std::string huella_texto(const std::string & s) {
    uint64_t x = 1469598103934665603ull;
    for (unsigned char c : s) x = (x ^ c) * 1099511628211ull;
    return fmt("%016llx", (unsigned long long) x);
}

// Instala en <datos>/plugins los plugins que trae el programa.  Sin `forzar`: los que faltan y las versiones nuevas de los
// archivos que no has tocado; si borras o cambias uno de serie, se respeta.  Con `forzar`: los deja como vienen de serie.
// Devuelve cuántos archivos escribió.
inline int instalar_plugins_de_serie(bool forzar = false) {
#ifndef CECE_HAY_INCRUSTADOS
    (void) forzar;
    return 0;
#else
    const fs::path base = carpeta_plugins();
    const fs::path marca = base / ".de_serie.json";
    nlohmann::json m = nlohmann::json::object();
    std::string t;
    if (leer_archivo(marca, t)) {
        try { m = nlohmann::json::parse(t); } catch (...) { m = nlohmann::json::object(); }
    }
    if (!m.is_object()) m = nlohmann::json::object();
    if (!m.contains("archivos") || !m["archivos"].is_object()) m["archivos"] = nlohmann::json::object();
    nlohmann::json & arch = m["archivos"];
    int escritos = 0;
    bool cambiado = false;
    std::error_code ec;
    for (const ArchivoIncrustado * a = kPluginsDeSerie; a->ruta; ++a) {
        const fs::path dest = base / ruta(a->ruta);
        const std::string nuevo((const char *) a->datos, a->bytes);
        const std::string h_nuevo = huella_texto(nuevo);
        const bool existe = fs::exists(dest, ec);
        std::string actual;
        if (existe) leer_archivo(dest, actual);
        const bool conocido = arch.contains(a->ruta);
        bool escribir = false;
        if (forzar || !conocido) escribir = !existe || actual != nuevo;
        else if (existe) escribir = actual != nuevo && huella_texto(actual) == arch[a->ruta].get<std::string>();
        if (escribir) {
            if (!escribir_archivo(dest, nuevo)) continue;
#ifndef _WIN32
            if (termina(a->ruta, ".sh")) fs::permissions(dest, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
#endif
            ++escritos;
        }
        if (escribir || (existe && actual == nuevo) || !conocido) {
            if (!conocido || arch[a->ruta] != h_nuevo) { arch[a->ruta] = h_nuevo; cambiado = true; }
        }
    }
    if (cambiado || escritos > 0) escribir_archivo(marca, m.dump(1));
    return escritos;
#endif
}

// ------------------------------------------------------------------ crear plugins desde plantillas
inline nlohmann::json lenguajes_plugins() {
#ifdef CECE_HAY_INCRUSTADOS
    for (const ArchivoIncrustado * a = kPlantillasPlugins; a->ruta; ++a)
        if (std::string(a->ruta) == "lenguajes.json") {
            try {
                const nlohmann::json j = nlohmann::json::parse(std::string((const char *) a->datos, a->bytes));
                if (j.contains("lenguajes") && j["lenguajes"].is_object()) return j["lenguajes"];
            } catch (...) {}
        }
#endif
    return nlohmann::json::object();
}

inline std::string plantilla_plugin(const std::string & archivo) {
#ifdef CECE_HAY_INCRUSTADOS
    for (const ArchivoIncrustado * a = kPlantillasPlugins; a->ruta; ++a)
        if (archivo == a->ruta) return std::string((const char *) a->datos, a->bytes);
#else
    (void) archivo;
#endif
    return "";
}

inline std::string reemplazar_todo(std::string s, const std::string & de, const std::string & a) {
    if (de.empty()) return s;
    for (size_t i = s.find(de); i != std::string::npos; i = s.find(de, i + a.size())) s.replace(i, de.size(), a);
    return s;
}

// ¿Está instalado lo que hace falta para este lenguaje (según lenguajes.json)?
inline bool lenguaje_disponible(const nlohmann::json & L, std::string & necesita) {
    const fs::path aqui = fs::current_path();
    if (L.contains("paso")) {
        const std::string c = texto_sistema(L["paso"], "compilar");
        necesita = ruta_txt(ruta(primer_token(c)).filename());
        return hay_programa(primer_token(c), aqui);
    }
    const auto cands = interpretes_de(L.value("extension", ""));
    necesita.clear();
    for (const auto & c : cands) {
        if (hay_programa(primer_token(c), aqui)) { necesita = ruta_txt(ruta(primer_token(c)).filename()); return true; }
        const std::string n = ruta_txt(ruta(primer_token(c)).filename());
        if (necesita.find(n) == std::string::npos) necesita += (necesita.empty() ? "" : " o ") + n;
    }
    return false;
}

// Crea <datos>/plugins/<nombre> con un plugin.json y un archivo por lenguaje (varios lenguajes = una cadena de pasos).
inline bool crear_plugin(const std::string & nombre, const std::vector<std::string> & lenguajes, const std::string & descripcion,
                         std::vector<fs::path> & creados, std::string & err) {
    const nlohmann::json L = lenguajes_plugins();
    if (L.empty()) { err = "this program was built without the plugin templates"; return false; }
    if (nombre.empty() || nombre.size() > 40 || nombre.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos) {
        err = "the name can only have lowercase letters, numbers, - and _ (up to 40)";
        return false;
    }
    if (lenguajes.empty()) { err = "pick at least one language"; return false; }
    for (const auto & l : lenguajes)
        if (!L.contains(l)) {
            std::string v;
            for (const auto & [k, x] : L.items()) v += (v.empty() ? "" : ", ") + k;
            err = "I don't know the language «" + l + "». You can use: " + v;
            return false;
        }
    const fs::path dir = carpeta_plugins() / nombre;
    std::error_code ec;
    if (fs::exists(dir, ec)) { err = "it already exists: " + ruta_txt(dir); return false; }
    std::string herramienta = nombre;
    std::replace(herramienta.begin(), herramienta.end(), '-', '_');
    nlohmann::ordered_json h;
    h["nombre"] = herramienta;
    h["descripcion"] = "Describe here what this does: " + herramienta + " (the AI reads it to decide when to use it)";
    h["parametros"] = {{"texto", "input text"}};
    nlohmann::ordered_json pasos = nlohmann::ordered_json::array();
    for (size_t i = 0; i < lenguajes.size(); ++i) {
        const nlohmann::json & x = L[lenguajes[i]];
        const bool cadena = lenguajes.size() > 1;
        const std::string base = cadena ? "paso" + std::to_string(i + 1) : "herramienta";
        const std::string Base = cadena ? "Paso" + std::to_string(i + 1) : "Herramienta";
        auto cambiar = [&](std::string s) { return reemplazar_todo(reemplazar_todo(s, "Herramienta", Base), "herramienta", base); };
        const std::string plantilla = x.value("archivo", "");
        std::string contenido = cambiar(plantilla_plugin(plantilla));
        contenido = reemplazar_todo(reemplazar_todo(contenido, "{{NOMBRE}}", nombre), "{{HERRAMIENTA}}", herramienta);
        const std::string archivo = cambiar(plantilla);
        if (!escribir_archivo(dir / archivo, contenido)) { err = "couldn't write " + ruta_txt(dir / archivo); return false; }
        creados.push_back(dir / archivo);
        nlohmann::ordered_json paso = nlohmann::ordered_json::object();
        if (x.contains("paso") && x["paso"].is_object()) {
            for (const auto & [k, v] : x["paso"].items()) paso[k] = v.is_string() ? nlohmann::ordered_json(cambiar(v.get<std::string>())) : nlohmann::ordered_json(v);
        } else {
            paso["archivo"] = archivo;
        }
        pasos.push_back(paso);
    }
    if (pasos.size() == 1) for (const auto & [k, v] : pasos[0].items()) h[k] = v;
    else h["pasos"] = pasos;
    nlohmann::ordered_json pj;
    pj["nombre"] = nombre;
    pj["descripcion"] = descripcion.empty() ? "Plugin made with «cece-local-ai-run plugins new»" : descripcion;
    pj["herramientas"] = nlohmann::ordered_json::array({h});
    if (!escribir_archivo(dir / "plugin.json", pj.dump(1) + "\n")) { err = "couldn't write plugin.json"; return false; }
    creados.insert(creados.begin(), dir / "plugin.json");
    return true;
}

}  // namespace cece
