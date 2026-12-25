// harness.hpp - 🐋 DeepSeek Harness (dsh) inside cece: the official open-source agent (MIT, github.com/deepseek-ai/deepseek-harness),
// where everything is a plugin that can be swapped, running on cece's models and with cece's own plugins too.
//
// Nothing is installed on the system: <data>/harness/ has its own Node (the official one from nodejs.org, checked against its
// SHA-256), the harness from npm in one exact version, and its own home (the user's own ~/.dsh, if any, is never touched).
// What talks to it is panel/harness.mjs, which runs with that Node.  Its web page only listens on this computer.
#pragma once

#include "catalogo.hpp"
#include "claves_api.hpp"
#include "mcp.hpp"
#include "motor_ik.hpp"
#include "panel_web.hpp"
#include "util.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cece {
namespace harness {

using json = nlohmann::json;

inline constexpr const char * kNode = "24.24.0";
inline constexpr const char * kDsh = "0.3.0-rc.4";
inline constexpr const char * kPnpm = "11.28.5";

struct NodeOficial { std::string archivo, sha256; };
// The official Node for this computer (from nodejs.org/dist/v24.24.0/SHASUMS256.txt).  Empty: there isn't one.
inline NodeOficial node_oficial() {
#if defined(__ANDROID__)
    return {};
#elif defined(_WIN32) && (defined(_M_ARM64) || defined(__aarch64__))
    return {"win-arm64.zip", "e182bd1026a6811c5ef22d8380dcc0bbb78006f752ee911f830f9b418e0da22f"};
#elif defined(_WIN32)
    return {"win-x64.zip", "97cde0e6f2bfc44422cdb37ea507ca06f257b8bd70852ee532d44684e46561fc"};
#elif defined(__APPLE__) && defined(__aarch64__)
    return {"darwin-arm64.tar.gz", "a729e07b7a04780eaf657544ab0a6d6c25a64a06f835cbc4caf50d9fe4126e14"};
#elif defined(__APPLE__)
    return {"darwin-x64.tar.gz", "584e8ea7a28ae61bd74d550c23883026b6febf7c0def35588a0ff62128875272"};
#elif defined(__linux__) && defined(__aarch64__)
    return {"linux-arm64.tar.gz", "b6f6681e3560e4d61ffbcd6686e25640624276f4b6b28015647bbeee0fb9a5a8"};
#elif defined(__linux__) && defined(__x86_64__)
    return {"linux-x64.tar.gz", "dde10a3a9dc4b3a942ecd0aef322dd9ed3ad869eebe7988cfba8101efd6ea937"};
#else
    return {};
#endif
}

inline fs::path carpeta() { return carpeta_datos() / "harness"; }
inline fs::path carpeta_node() {
    if (const std::string p = entorno("CECE_PRUEBA_NODE"); !p.empty()) return ruta(p);  // (for the tests: a Node already there)
    return carpeta() / "node";
}
inline fs::path ruta_node() {
#if defined(_WIN32)
    return carpeta_node() / "node.exe";
#else
    return carpeta_node() / "bin" / "node";
#endif
}
inline fs::path ruta_npm() {
#if defined(_WIN32)
    return carpeta_node() / "node_modules" / "npm" / "bin" / "npm-cli.js";
#else
    return carpeta_node() / "lib" / "node_modules" / "npm" / "bin" / "npm-cli.js";
#endif
}
// The version installed, or empty.
inline std::string instalado() {
    std::string t;
    std::error_code ec;
    if (!fs::exists(ruta_node(), ec) || !leer_archivo(carpeta() / "listo.json", t)) return "";
    const json j = json::parse(t, nullptr, false);
    return j.is_object() ? j.value("dsh", "") : "";
}

struct Contexto {
    std::string base;      // http://127.0.0.1:8080
    std::string clave;     // the key of cece's API, if it asks for one
    fs::path programa;     // cece itself, for its plugins (MCP)
    json modelos = json::array();  // [{id, contexto, vision}], the default first
};

inline json peticion(const std::string & accion) {
    return {{"accion", accion}, {"app", ruta_txt(carpeta() / "app")}, {"casa", ruta_txt(carpeta() / "casa")}};
}
// The script goes to disk every time: that way it's always the one of this version of cece.
inline std::vector<std::string> orden(const json & j) {
    const fs::path f = carpeta() / "harness.mjs";
    escribir_archivo(f, archivo_panel("harness.mjs"));
    return {ruta_txt(ruta_node()), ruta_txt(f), j.dump(-1, ' ', true)};
}
inline json pedir(const json & j) {
    if (instalado().empty()) return {{"ok", false}, {"error", "DeepSeek Harness isn't installed yet"}};
    static std::mutex mu;  // (its files, one change at a time)
    std::lock_guard<std::mutex> l(mu);
    const auto o = orden(j);
    const fs::path registro = carpeta() / "registros" / "ultima-orden.log";
    std::string t, err;
    {
        ProcesoHijo p;
        if (!p.arrancar(ruta(o[0]), {o[1], o[2]}, registro, err)) return {{"ok", false}, {"error", err}};
        const auto t0 = std::chrono::steady_clock::now();
        while (p.vivo()) {
            if (std::chrono::steady_clock::now() - t0 > std::chrono::minutes(10)) return {{"ok", false}, {"error", "it took too long"}};
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    leer_archivo(registro, t);
    const size_t i = t.rfind("\nCECE {");
    json r = i == std::string::npos ? json() : json::parse(t.substr(i + 6, t.find('\n', i + 1) - i - 6), nullptr, false);
    if (!r.is_object()) return {{"ok", false}, {"error", "the harness didn't answer: " + cortar(recortar(t), 300)}};
    return r;
}
inline json preparar(const Contexto & c) {
    json j = peticion("preparar");
    j["base"] = c.base;
    j["programa"] = ruta_txt(c.programa);
    j["cece_home"] = entorno("CECE_HOME");
    j["modelos"] = c.modelos;
    return pedir(j);
}
inline json plugins() { return pedir(peticion("lista")); }
inline json cambiar_plugin(const std::string & accion, const std::string & nombre) {  // encender, apagar, anadir, quitar
    json j = peticion(accion);
    j["plugin"] = nombre;
    return pedir(j);
}

// Runs a program while saying how it goes (`decir`: one line).  false: it failed, with the end of what it wrote.
inline bool correr_contando(const fs::path & programa, const std::vector<std::string> & args, const std::string & que,
                            const std::function<void(const std::string &)> & decir, const std::atomic<bool> * parar, std::string & err) {
    const fs::path registro = carpeta() / "registros" / "instalar.log";
    ProcesoHijo p;
    if (!p.arrancar(programa, args, registro, err)) return false;
    const auto t0 = std::chrono::steady_clock::now();
    int dicho = -1;
    while (p.vivo()) {
        if ((parar && parar->load()) || g_parar.load()) { p.parar(); err = "interrupted"; return false; }
        const int s = (int) std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t0).count();
        if (s / 15 != dicho) { dicho = s / 15; decir(que + (s >= 15 ? fmt(" (%d s)", s) : std::string())); }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return true;
}

// Installs it (or repairs it).  Around 900 MB: that's what its packages take.
inline bool instalar(const std::function<void(const std::string &)> & decir, const std::atomic<bool> * parar, std::string & err) {
    std::error_code ec;
    const fs::path c = carpeta(), app = c / "app";
    fs::create_directories(app, ec);
    const uint64_t libre = disco_libre(c);
    if (libre > 0 && libre < 2000000000ull) { err = "it needs 2 GB of free disk and there are " + gb(libre); return false; }
    std::string t;
    const bool hay_node = fs::exists(ruta_npm(), ec) && (!entorno("CECE_PRUEBA_NODE").empty() || (leer_archivo(c / "node.version", t) && recortar(t) == kNode));
    if (!hay_node) {
        const NodeOficial n = node_oficial();
        if (n.archivo.empty()) { err = "there's no official Node for this system, and the harness needs it"; return false; }
        const std::string nombre = std::string("node-v") + kNode + "-" + n.archivo;
        const fs::path f = c / nombre;
        fs::remove(f, ec);
        decir(std::string("⬇️  Node ") + kNode + " (from nodejs.org, only for the harness)");
        if (!descargar_url(std::string("https://nodejs.org/dist/v") + kNode + "/" + nombre, f, err)) return false;
        if (!leer_archivo(f, t) || sha256_hex(t) != n.sha256) {
            fs::remove(f, ec);
            err = "the Node downloaded isn't the official one (its checksum doesn't match): not using it";
            return false;
        }
        t.clear();
        const fs::path tmp = c / "node.tmp";
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp, ec);
#if defined(_WIN32)  // (the tar of Windows reads .zip; another one in the PATH, like Git's, doesn't)
        const std::string tar = entorno("SystemRoot") + "\\System32\\tar.exe";
#else
        const std::string tar = "tar";
#endif
        if (::cece::ejecutar({tar, "-xf", ruta_txt(f), "-C", ruta_txt(tmp)}) != 0) { err = "couldn't unpack Node"; return false; }
        fs::remove_all(c / "node", ec);
        for (const auto & x : fs::directory_iterator(tmp, ec))
            if (x.is_directory()) { fs::rename(x.path(), c / "node", ec); break; }
        fs::remove_all(tmp, ec);
        fs::remove(f, ec);
        if (!fs::exists(ruta_npm(), ec)) { err = "Node was unpacked but something is missing"; return false; }
        escribir_archivo(c / "node.version", kNode);
    }
    fs::remove(c / "listo.json", ec);
    escribir_archivo(app / "package.json", json({{"name", "cece-harness"}, {"private", true},
                                                {"dependencies", {{"@deepseek-ai/dsh", kDsh}, {"pnpm", kPnpm}}}}).dump(2));
    if (!correr_contando(ruta_node(), {ruta_txt(ruta_npm()), "install", "--prefix", ruta_txt(app), "--no-audit", "--no-fund", "--no-update-notifier", "--omit=dev"},
                         std::string("📦 DeepSeek Harness ") + kDsh + " and its packages (≈ 850 MB on disk, 1 to 5 minutes)", decir, parar, err)) return false;
    if (!fs::exists(app / "node_modules" / "@deepseek-ai" / "dsh" / "lib" / "bin.js", ec) || !fs::exists(app / "node_modules" / "pnpm" / "package.json", ec)) {
        leer_archivo(c / "registros" / "instalar.log", t);
        t = recortar(t);
        err = "npm couldn't install it: " + (t.size() > 500 ? "…" + t.substr(t.size() - 500) : t);
        return false;
    }
    escribir_archivo(c / "listo.json", json({{"dsh", kDsh}, {"node", kNode}, {"fecha", ahora()}}).dump(2));
    return true;
}

// 🖥️ The harness running for the panel: one, and it ends with cece.
class Harness {
  public:
    ~Harness() { parar_todo(); }

    void instalar_aparte() {
        std::lock_guard<std::mutex> l(mu_);
        if (instalando_) return;
        if (hilo_.joinable()) hilo_.join();
        instalando_ = true;
        cancelar_ = false;
        error_.clear();
        hilo_ = std::thread([this] {
            std::string err;
            const bool ok = instalar([this](const std::string & s) { std::lock_guard<std::mutex> l2(mu_); paso_ = s; }, &cancelar_, err);
            std::lock_guard<std::mutex> l2(mu_);
            instalando_ = false;
            paso_.clear();
            error_ = ok ? "" : err;
        });
    }
    // Starts it (or says where it already is).  The link has its access key: it's for this computer's browser.
    bool abrir(const Contexto & c, int puerto, std::string & url, std::string & err) {
        std::lock_guard<std::mutex> l(mu_arranque_);
        if (proceso_.vivo() && !url_.empty()) { url = url_; return true; }
        const json r = preparar(c);
        if (!r.value("ok", false)) { err = r.value("error", "?"); return false; }
        const fs::path registro = carpeta() / "registros" / "web.log";
        for (const int p : {puerto, 0}) {  // (0: any free one, if someone else has it)
            json j = peticion("web");
            j["puerto"] = p;
            j["clave"] = c.clave;
            const auto o = orden(j);
            if (!proceso_.arrancar(ruta(o[0]), {o[1], o[2]}, registro, err)) return false;
            const auto t0 = std::chrono::steady_clock::now();
            std::string t;
            while (proceso_.vivo() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(120)) {
                leer_archivo(registro, t);
                const size_t i = t.find("dsh web: http://");
                const size_t f = i == std::string::npos ? i : t.find_first_of("\r\n", i);
                if (f != std::string::npos) {
                    std::string u = t.substr(i + 9, f - i - 9);
                    { std::lock_guard<std::mutex> l2(mu_); url_ = u.substr(0, u.find(' ')); url = url_; }
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            leer_archivo(registro, t);
            proceso_.parar();
            err = "the harness didn't start: " + cortar(recortar(t), 400);
            if (!contiene(t, "EADDRINUSE") && !contiene(t, "in use")) return false;
        }
        return false;
    }
    void parar() {
        std::lock_guard<std::mutex> l(mu_arranque_);
        proceso_.parar();
        std::lock_guard<std::mutex> l2(mu_);
        url_.clear();
    }
    void parar_todo() {
        cancelar_ = true;
        parar();
        if (hilo_.joinable()) hilo_.join();
    }
    bool en_marcha() {
        std::unique_lock<std::mutex> l(mu_arranque_, std::try_to_lock);
        return l.owns_lock() && proceso_.vivo();
    }
    bool instalando() { std::lock_guard<std::mutex> l(mu_); return instalando_; }
    json estado() {
        const bool vivo = en_marcha();
        std::lock_guard<std::mutex> l(mu_);
        return {{"instalado", instalado()}, {"version", kDsh}, {"instalando", instalando_}, {"paso", paso_}, {"error", error_}, {"en_marcha", vivo}, {"url", vivo ? url_ : ""}};
    }

  private:
    std::mutex mu_, mu_arranque_;
    std::thread hilo_;
    std::atomic<bool> cancelar_{false};
    bool instalando_ = false;
    std::string paso_, error_, url_;
    ProcesoHijo proceso_;
};

}  // namespace harness
}  // namespace cece
