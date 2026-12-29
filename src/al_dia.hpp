// al_dia.hpp - 🔄 Cece se pone al día sola.
//
// De vez en cuando (cada seis horas como mucho) mira qué versión hay publicada y, si es más nueva, la instala por detrás: baja el paquete
// ya compilado y probado, comprueba su suma y cambia los archivos sin cerrar nada (instalar-web.ps1 con CECE_EN_SILENCIO).  Lo abierto
// sigue con la suya hasta que se cierre; la nueva se usa la próxima vez.  Así llegan también las versiones nuevas de los motores: van
// dentro del mismo paquete (.github/workflows/fast-al-dia.yml trae las del motor rápido).
//
// Solo se instala sola donde hay un paquete ya compilado (Windows de 64 bits) y donde Cece se instaló en su carpeta; en los demás avisa.
// «cece settings actualizar auto|avisar|no».
#pragma once

#include "lector_ik.hpp"  // carpeta_del_programa
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <ctime>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace cece::al_dia {

inline constexpr const char * kWeb = "https://github.com/cece131015-ctrl/cece-local-ai-run/releases/download/prebuilt/cece-version.txt";
inline constexpr long long kCada = 6 * 3600;

// "6.10.2" → {6, 10, 2}.  Lo que no sea eso, {0, 0, 0}: nunca es más nuevo que nada.
inline std::array<int, 3> partes(const std::string & v) {
    std::array<int, 3> r{0, 0, 0};
    size_t i = 0;
    for (int k = 0; k < 3; ++k) {
        size_t n = 0;
        int x = 0;
        while (i < v.size() && v[i] >= '0' && v[i] <= '9' && n < 6) { x = x * 10 + (v[i] - '0'); ++i; ++n; }
        if (n == 0 || (k < 2 && (i >= v.size() || v[i] != '.'))) return {0, 0, 0};
        r[(size_t) k] = x;
        ++i;
    }
    return i >= v.size() ? r : std::array<int, 3>{0, 0, 0};
}
inline bool mayor(const std::string & a, const std::string & b) { return partes(a) > partes(b); }

inline fs::path archivo() { return carpeta_datos() / "al-dia.json"; }
inline nlohmann::json leer() {
    std::string t;
    if (leer_archivo(archivo(), t)) try {
        auto j = nlohmann::json::parse(t);
        if (j.is_object()) return j;
    } catch (const std::exception &) {}
    return nlohmann::json::object();
}
inline std::string texto(const nlohmann::json & j, const char * k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); }
inline long long numero(const nlohmann::json & j, const char * k) { return j.contains(k) && j[k].is_number() ? j[k].get<long long>() : 0; }
inline void guardar(const nlohmann::json & j) { (void) escribir_archivo(archivo(), j.dump(1)); }

// La versión publicada, o vacío (y por qué).
inline std::string publicada(std::string & err) {
    if (const std::string p = entorno("CECE_PRUEBA_VERSION"); !p.empty()) return p;
    const fs::path tmp = carpeta_datos() / "tmp" / "version.txt";
    std::error_code ec;
    fs::create_directories(tmp.parent_path(), ec);
    fs::remove(tmp, ec);
    const int rc = ejecutar({"curl", "-sSL", "--fail", "--max-time", "30", "-A", "cece-local-ai-run", "-o", ruta_txt(tmp), kWeb});
    std::string t;
    (void) leer_archivo(tmp, t);
    fs::remove(tmp, ec);
    t = recortar(t);
    if (rc != 0) { err = rc == -1 ? "I can't find `curl`" : fmt("GitHub didn't answer (curl %d)", rc); return ""; }
    if (partes(t) == std::array<int, 3>{0, 0, 0}) { err = "the answer isn't a version"; return ""; }
    return t;
}

// ¿Está Cece instalada en su carpeta?  (Una copia recién compilada, o la de las pruebas, no se toca.)
inline bool instalada() {
    std::error_code ec;
    return fs::equivalent(carpeta_del_programa(), carpeta_datos() / "bin", ec) && !ec;
}
inline bool se_instala_sola() {
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    return instalada();
#else
    return false;
#endif
}

// Un programa suelto: sin ventana, sin esperar a que acabe, y que sigue si este se cierra.
inline bool lanzar_suelto(const std::vector<std::string> & args) {
#if defined(_WIN32)
    std::wstring linea;
    for (const auto & x : args) linea += (linea.empty() ? L"\"" : L" \"") + ruta(x).wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    const DWORD como = CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS;
    // (la app mata a sus hijos al cerrarse: este sale de su grupo, si le deja)
    std::wstring l1 = linea, l2 = linea;
    if (!CreateProcessW(nullptr, l1.data(), nullptr, nullptr, FALSE, como | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, l2.data(), nullptr, nullptr, FALSE, como, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    std::vector<std::string> copia = args;
    std::vector<char *> argv;
    for (auto & x : copia) argv.push_back(x.data());
    argv.push_back(nullptr);
    const pid_t h = fork();
    if (h != 0) return h > 0;
    setsid();
    if (fork() != 0) _exit(0);
    const int nul = open("/dev/null", O_RDWR);
    if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
    execvp(argv[0], argv.data());
    _exit(127);
#endif
}

// Desde un Cece abierto: si toca mirar, lo hace otro proceso.  `como`: el ajuste (auto, avisar, no).
inline void quizas(const std::string & como) {
    if (como == "no" || !entorno("CI").empty() || !instalada()) return;
    const auto j = leer();
    if ((long long) std::time(nullptr) - numero(j, "mirado") < kCada) return;
#if defined(_WIN32)
    (void) lanzar_suelto({ruta_txt(carpeta_del_programa() / "cece-local-ai-run.exe"), "__al-dia"});
#else
    (void) lanzar_suelto({ruta_txt(carpeta_del_programa() / "cece-local-ai-run"), "__al-dia"});
#endif
}

// La orden escondida «__al-dia»: mira y, si puede, instala.  `ya`: aunque se acabe de mirar.
inline int mirar(const std::string & como, const std::string & version, bool ya) {
    const auto ahora_ = [] { return (long long) std::time(nullptr); };
    if (como == "no" && !ya) return 0;
    auto j = leer();
    if (!ya && ahora_() - numero(j, "mirado") < kCada) return 0;
    // Uno a la vez (una carpeta: crearla es todo o nada).  Si se quedó de otra vez, caduca.
    const fs::path cerrojo = carpeta_datos() / "tmp" / "al-dia";
    std::error_code ec;
    fs::create_directories(cerrojo.parent_path(), ec);
    if (!fs::create_directory(cerrojo, ec)) {
        const auto t = fs::last_write_time(cerrojo, ec);
        if (!ec && fs::file_time_type::clock::now() - t < std::chrono::hours(2)) return 0;
        fs::remove_all(cerrojo, ec);
        if (!fs::create_directory(cerrojo, ec)) return 0;
    }
    struct Soltar { fs::path p; ~Soltar() { std::error_code e; fs::remove_all(p, e); } } soltar{cerrojo};
    std::string err;
    const std::string v = publicada(err);
    j["mirado"] = ahora_();
    j["error"] = err;
    if (v.empty()) { guardar(j); std::printf("🔄 %s\n", err.c_str()); return 1; }
    if (!mayor(v, version)) {
        j["hay"] = "";
        guardar(j);
        std::printf("✓ Cece %s: it's the latest version.\n", version.c_str());
        return 0;
    }
    j["hay"] = v;
    // (tres intentos con la misma versión, y luego uno cada tres días)
    const bool harto = texto(j, "fallo_de") == v && numero(j, "fallos") >= 3 && ahora_() - numero(j, "fallo") < 3 * 86400;
    if (como != "auto" || !se_instala_sola() || (harto && !ya)) {
        guardar(j);
        std::printf("🔄 Cece %s is out (you have %s): cece update program\n", v.c_str(), version.c_str());
        return 0;
    }
    guardar(j);
    std::printf("🔄 Installing Cece %s…\n", v.c_str());
    std::fflush(stdout);
#if defined(_WIN32)
    const fs::path reg = carpeta_datos() / "registros" / "actualizar.log";
    fs::create_directories(reg.parent_path(), ec);
    for (const char * x : {"CECE_EN_SILENCIO", "CECE_SIN_PREGUNTAR", "CECE_SIN_INTEGRAR"}) poner_entorno(x, "1");
    (void) ejecutar_orden("powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"irm https://raw.githubusercontent.com/cece131015-ctrl/cece-local-ai-run/main/instalar-web.ps1 | iex\" > \"" +
                          ruta_txt(reg) + "\" 2>&1 < nul");
    // ¿Ha quedado puesta?  Se le pregunta a la que hay ahora.
    const fs::path nota = cerrojo / "version.txt";
    (void) ejecutar_orden("\"\"" + ruta_txt(carpeta_datos() / "bin" / "cece-local-ai-run.exe") + "\" --version > \"" + ruta_txt(nota) + "\" 2>&1 < nul\"");
    std::string t;
    (void) leer_archivo(nota, t);
    std::string puesta;
    for (size_t i = 0; i < t.size() && puesta.empty(); ++i)
        if (t[i] >= '0' && t[i] <= '9') { size_t k = i; while (k < t.size() && (t[k] == '.' || (t[k] >= '0' && t[k] <= '9'))) ++k; puesta = t.substr(i, k - i); }
    j = leer();
    if (mayor(puesta, version)) {
        j["puesta"] = puesta;
        j["hay"] = "";
        j["cuando"] = ahora_();
        j["contar"] = true;
        j["fallos"] = 0;
        guardar(j);
        std::printf("✓ Cece %s installed: it's used the next time you open it.\n", puesta.c_str());
        return 0;
    }
    j["fallos"] = (texto(j, "fallo_de") == v ? numero(j, "fallos") : 0) + 1;
    j["fallo_de"] = v;
    j["fallo"] = ahora_();
    j["error"] = "it couldn't be installed (log: registros/actualizar.log)";
    guardar(j);
    std::printf("⚠ Cece %s couldn't be installed: the one you had is still there (log: %s)\n", v.c_str(), ruta_txt(reg).c_str());
#endif
    return 1;
}

// Lo que se cuenta en la terminal al abrir un chat: una línea, o nada.
inline std::string que_contar(const std::string & version) {
    auto j = leer();
    if (texto(j, "puesta") == version && j.contains("contar") && j["contar"].is_boolean() && j["contar"].get<bool>()) {
        j["contar"] = false;
        guardar(j);
        return "🔄 Cece updated itself to " + version;
    }
    if (const std::string hay = texto(j, "hay"); !hay.empty() && mayor(hay, version)) return "🔄 Cece " + hay + " is out (you have " + version + "): cece update program";
    return "";
}

// Lo que sabe el panel.
inline nlohmann::json estado(const std::string & version) {
    const auto j = leer();
    const std::string puesta = texto(j, "puesta"), hay = texto(j, "hay");
    return {{"puesta", mayor(puesta, version) ? puesta : ""}, {"hay", mayor(hay, version) && !mayor(puesta, version) ? hay : ""}, {"mirado", numero(j, "mirado")}, {"sola", se_instala_sola()}};
}

}  // namespace cece::al_dia
