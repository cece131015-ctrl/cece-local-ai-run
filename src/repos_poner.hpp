// repos_poner.hpp - 🐙 poner, poner al día y quitar plugins de GitHub (ver repos.hpp).  Lo usan la terminal y el panel.
#pragma once

#include "catalogo.hpp"
#include "mcp_cliente.hpp"
#include "motor_ik.hpp"
#include "plugins.hpp"
#include "repos.hpp"

#include <atomic>
#include <functional>
#include <mutex>

namespace cece::repos {

// (solo para las pruebas: un GitHub de mentira en este equipo)
inline std::string servidor(const std::string & url) {
    const std::string otro = entorno("CECE_PRUEBA_GITHUB");
    if (otro.empty()) return url;
    const size_t i = url.find('/', url.find("//") + 2);
    return otro + (i == std::string::npos ? "" : url.substr(i));
}

// El último commit de esa rama, o vacío si no se sabe (sin red, o demasiadas preguntas a GitHub).
inline std::string ultimo_commit(const json & r) {
    const fs::path f = carpeta() / (".commit-" + id_aleatorio("", 8));
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    const std::string rama = r.value("rama", "");
    std::string t;
    if (ejecutar({"curl", "-fsSL", "--connect-timeout", "10", "--max-time", "20", "-H", "Accept: application/vnd.github.sha", "-o", ruta_txt(f),
                  servidor("https://api.github.com/repos/" + r.value("repo", "") + "/commits/" + (rama.empty() ? "HEAD" : rama))}) == 0)
        leer_archivo(f, t);
    fs::remove(f, ec);
    t = recortar(t);
    return t.size() == 40 && t.find_first_not_of("0123456789abcdef") == std::string::npos ? t : "";
}

// Baja el .tar.gz.  GitHub lo prepara en el momento: no dice cuánto ocupa ni deja seguir por la mitad, así que un corte es volver a
// empezar.  `sigue` recibe los bytes que van y dice si se sigue (el panel, o Ctrl+C, lo pueden parar).
inline std::atomic<uint64_t> g_bajado{0};
inline bool bajar(const std::string & url, const fs::path & f, const std::function<bool(uint64_t)> & sigue, std::string & err) {
#if defined(_WIN32)
    const fs::path curl = "curl.exe";
#else
    fs::path curl;
    std::error_code e2;
    for (const auto & d : partir(entorno("PATH"), ':')) if (!d.empty() && fs::is_regular_file(ruta(d) / "curl", e2)) { curl = ruta(d) / "curl"; break; }
    if (curl.empty()) { err = "I can't find `curl`"; return false; }
#endif
    fs::path cab = f, reg = f;
    cab += ".http";
    reg += ".log";
    std::error_code ec;
    const auto limpiar = [&](bool todo) { fs::remove(cab, ec); fs::remove(reg, ec); if (todo) fs::remove(f, ec); g_bajado = 0; };
    for (int vez = 0; vez < 4; ++vez) {
        limpiar(true);
        ProcesoHijo p;
        if (!p.arrancar(curl, {"-L", "--fail", "-sS", "--connect-timeout", "20", "--speed-limit", "300", "--speed-time", "60", "-o", ruta_txt(f), "-D", ruta_txt(cab), "-w", "[hecho %{http_code}]", url}, reg, err)) return false;
        while (p.vivo()) {
            const uint64_t va = fs::file_size(f, ec);
            g_bajado = ec ? 0 : va;
            if (!sigue(g_bajado)) { p.parar(); limpiar(true); err = "stopped"; return false; }
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
        }
        std::string h, dice;
        leer_archivo(cab, h);
        leer_archivo(reg, dice);
        const int codigo = respuesta_http(h).codigo;
        const bool entero = codigo == 200 && contiene(dice, "[hecho 200]") && !contiene(dice, "curl:");
        limpiar(!entero);
        if (entero) return true;
        if (codigo == 404) { err = "(HTTP 404)"; return false; }
        const size_t c = dice.find("curl:");
        err = "the download from GitHub failed: " + (c == std::string::npos ? fmt("HTTP %d", codigo) : recortar(dice.substr(c, dice.find_first_of("\r\n", c) - c)));
        for (int i = 0; i < 10 * (vez + 1) && sigue(0) && !std::getenv("CECE_PRUEBA_SIN_ESPERA"); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return false;
}

enum class Resultado { Mal, Puesto, YaEstaba };

// Pone el plugin de esa URL (o lo pone al día).  En `ficha`, lo que trae.
inline Resultado poner(const std::string & url, json & ficha, std::string & err, const std::function<bool(uint64_t)> & sigue) {
    static std::mutex mu;  // (dos a la vez se pisarían)
    const std::lock_guard<std::mutex> l(mu);
    const json r = pedir({{"op", "repo.leer"}, {"url", url}}, err);
    if (!r.is_object()) return Resultado::Mal;
    const fs::path dir = carpeta() / ruta(r.value("carpeta", ""));
    json ocupados = {"archivos", "skills", "plugin", "plugins"};
    for (const auto & p : instalados()) {
        if (p.dir != dir) { ocupados.push_back(p.nombre); continue; }
        ficha = p.ficha;
        if (const std::string c = ultimo_commit(r); !c.empty() && c == p.ficha.value("commit", "")) return Resultado::YaEstaba;
    }
    for (const auto & h : cargar_plugins(true)) if (!es_suya(h.carpeta)) ocupados.push_back(h.plugin);
    for (const auto & [n, x] : ClienteMCP::configuracion()["mcpServers"].items()) { (void) x; ocupados.push_back(n); }
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    const fs::path tgz = carpeta() / (".bajando-" + r.value("carpeta", "") + ".tgz");
    const bool bajado = bajar(servidor(r.value("tgz", "")), tgz, sigue, err);
    json p = {{"op", "repo.instalar"}, {"tgz", ruta_txt(tgz)}, {"destino", ruta_txt(dir)}, {"ocupados", ocupados}};
    for (const char * k : {"repo", "rama", "dentro", "url"}) p[k] = r.value(k, "");
    const json f = bajado ? pedir(p, err) : json();
    fs::remove(tgz, ec);
    if (!bajado && contiene(err, "(HTTP 404)")) err = "GitHub has no repository «" + r.value("repo", "") + "»" + (r.value("rama", "").empty() ? "" : " with the branch «" + r.value("rama", "") + "»") + ", or it's private";
    if (!f.is_object()) return Resultado::Mal;
    const std::string antes = ficha.is_object() ? ficha.value("commit", "") : "";
    ficha = f;
    return !antes.empty() && antes == f.value("commit", "") ? Resultado::YaEstaba : Resultado::Puesto;
}

inline const Puesto * buscar(const std::vector<Puesto> & v, const std::string & n) {
    const std::string m = minus(n);
    for (const auto & p : v) if (p.nombre == m || minus(p.ficha.value("repo", "")) == m || (contiene(m, "github.com/") && m == minus(p.ficha.value("url", "")))) return &p;
    return nullptr;
}

inline bool quitar(const Puesto & p) {
    std::error_code ec;
    (void) permitir(p, false);
    (void) plugin_encender(p.nombre, true);  // (que no quede apagado si se vuelve a poner)
    return fs::remove_all(p.dir, ec) > 0 && !ec;
}

// «329 skills · 72 agents · 99 commands»
inline std::string cuenta(const json & f) {
    std::string s;
    const auto mas = [&](long n, const char * uno, const char * varios) { if (n > 0) s += (s.empty() ? "" : " · ") + std::to_string(n) + " " + (n == 1 ? uno : varios); };
    mas(f.value("skills", 0L), "skill", "skills");
    mas(f.value("agentes", 0L), "agent", "agents");
    mas(f.value("comandos", 0L), "command", "commands");
    long h = 0;
    if (f.contains("plugins")) for (const auto & p : f["plugins"]) h += (long) p["herramientas"].size();
    mas(h, "tool", "tools");
    mas(f.contains("mcp") ? (long) f["mcp"].size() : 0L, "MCP server", "MCP servers");
    return s;
}

inline std::string orden_mcp(const json & x) {
    std::string s = x.value("command", x.value("url", ""));
    if (x.contains("args") && x["args"].is_array()) for (const auto & a : x["args"]) if (a.is_string()) s += " " + a.get<std::string>();
    return s;
}

}  // namespace cece::repos
