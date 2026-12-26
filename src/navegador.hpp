// navegador.hpp - 🌐 El navegador del agente: abre webs y usa las apps web como una persona (leer la página, pulsar,
// escribir, teclas, bajar, pestañas, capturas, JavaScript), por el protocolo de las herramientas de desarrollo de Chrome
// (CDP), sin nada que instalar: vale Chrome, Edge, Chromium o Brave.
//
// Es un navegador de verdad, visible (lo ves trabajar en directo), con su propio perfil en
// UserAndChats/agente/navegador: las sesiones que inicies en él se recuerdan, y no toca el tuyo.
// CECE_NAVEGADOR=ruta: otro navegador · CECE_NAVEGADOR_OCULTO=1: sin ventana (pruebas).
#pragma once

#include "imagenes.hpp"
#include "util.hpp"

#include <algorithm>
#include <chrono>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace cece {
namespace nav {

inline std::string a_base64(const std::string & d) {
    static const char * t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string r;
    size_t i = 0;
    for (; i + 2 < d.size(); i += 3) {
        const uint32_t v = (uint32_t) (unsigned char) d[i] << 16 | (uint32_t) (unsigned char) d[i + 1] << 8 | (unsigned char) d[i + 2];
        r += t[v >> 18 & 63]; r += t[v >> 12 & 63]; r += t[v >> 6 & 63]; r += t[v & 63];
    }
    if (i < d.size()) {
        uint32_t v = (uint32_t) (unsigned char) d[i] << 16;
        if (i + 1 < d.size()) v |= (uint32_t) (unsigned char) d[i + 1] << 8;
        r += t[v >> 18 & 63];
        r += t[v >> 12 & 63];
        r += i + 1 < d.size() ? t[v >> 6 & 63] : '=';
        r += '=';
    }
    return r;
}

using json = nlohmann::json;

// --------------------------------------------------------------------------------------------- TCP a 127.0.0.1
class Tcp {
  public:
    ~Tcp() { cerrar(); }
    bool abrir(int puerto, int ms = 3000) {
#if defined(_WIN32)
        static bool una = [] {
            WSADATA w;
            return WSAStartup(MAKEWORD(2, 2), &w) == 0;
        }();
        (void) una;
#endif
        fd_ = (long long) socket(AF_INET, SOCK_STREAM, 0);
        if (!valido()) return false;
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t) puerto);
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
#if defined(_WIN32)
        DWORD t = (DWORD) ms;
        setsockopt((SOCKET) fd_, SOL_SOCKET, SO_RCVTIMEO, (const char *) &t, sizeof t);
        setsockopt((SOCKET) fd_, SOL_SOCKET, SO_SNDTIMEO, (const char *) &t, sizeof t);
#else
        timeval t{ms / 1000, (ms % 1000) * 1000};
        setsockopt((int) fd_, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
        setsockopt((int) fd_, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
#endif
        int uno = 1;
        setsockopt(sock(), IPPROTO_TCP, TCP_NODELAY, (const char *) &uno, sizeof uno);
        if (connect(sock(), (sockaddr *) &a, sizeof a) != 0) { cerrar(); return false; }
        return true;
    }
    bool enviar(const std::string & d) {
        size_t n = 0;
        while (n < d.size()) {
            const auto r = send(sock(), d.data() + n, (int) (d.size() - n), 0);
            if (r <= 0) return false;
            n += (size_t) r;
        }
        return true;
    }
    // Hasta `ms` (0: lo que haya); -1 cerrada o error.
    int recibir(char * b, size_t n, int ms) {
#if defined(_WIN32)
        WSAPOLLFD p{(SOCKET) fd_, POLLRDNORM, 0};
        const int r = WSAPoll(&p, 1, ms);
#else
        pollfd p{(int) fd_, POLLIN, 0};
        const int r = poll(&p, 1, ms);
#endif
        if (r == 0) return 0;
        if (r < 0) return -1;
        const auto k = recv(sock(), b, (int) n, 0);
        return k > 0 ? (int) k : -1;
    }
    void cerrar() {
        if (!valido()) return;
#if defined(_WIN32)
        closesocket((SOCKET) fd_);
#else
        close((int) fd_);
#endif
        fd_ = -1;
    }
    bool valido() const {
#if defined(_WIN32)
        return fd_ != -1 && (SOCKET) fd_ != INVALID_SOCKET;
#else
        return fd_ >= 0;
#endif
    }

  private:
#if defined(_WIN32)
    SOCKET sock() const { return (SOCKET) fd_; }
#else
    int sock() const { return (int) fd_; }
#endif
    long long fd_ = -1;
};

// HTTP/1.1 a 127.0.0.1 (para /json/...; el de Chrome no contesta a HTTP/1.0): el cuerpo, o "" con código 0.
inline std::string http(int puerto, const std::string & metodo, const std::string & ruta, int * codigo = nullptr, int ms = 4000) {
    if (codigo) *codigo = 0;
    Tcp t;
    if (!t.abrir(puerto, ms)) return "";
    if (!t.enviar(metodo + " " + ruta + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(puerto) +
                  "\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"))
        return "";
    std::string r;
    char b[8192];
    const auto fin = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < fin) {
        const int n = t.recibir(b, sizeof b, 500);
        if (n < 0) break;
        if (n > 0) r.append(b, (size_t) n);
        // ¿Completa?  (Chrome no cierra: se mira Content-Length)
        const size_t f = r.find("\r\n\r\n");
        if (f != std::string::npos) {
            const std::string cab = minus(r.substr(0, f));
            const size_t cl = cab.find("content-length:");
            if (cl != std::string::npos && r.size() >= f + 4 + (size_t) std::atol(cab.c_str() + cl + 15)) break;
        }
    }
    const size_t sp = r.find(' ');
    if (codigo && r.compare(0, 5, "HTTP/") == 0 && sp != std::string::npos) *codigo = std::atoi(r.c_str() + sp + 1);
    const size_t f = r.find("\r\n\r\n");
    return f == std::string::npos ? "" : r.substr(f + 4);
}

// --------------------------------------------------------------------------------------------- WebSocket (cliente)
class Ws {
  public:
    bool conectar(int puerto, const std::string & ruta, std::string & err) {
        if (!t_.abrir(puerto, 5000)) { err = "I can't connect to the browser"; return false; }
        std::mt19937 rng(std::random_device{}());
        unsigned char k[16];
        for (auto & c : k) c = (unsigned char) (rng() & 0xff);
        const std::string clave = a_base64(std::string((const char *) k, 16));
        if (!t_.enviar("GET " + ruta + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(puerto) +
                       "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: " + clave + "\r\nSec-WebSocket-Version: 13\r\n\r\n")) {
            err = "the browser closed the connection";
            return false;
        }
        std::string r;
        char b[4096];
        const auto fin = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (r.find("\r\n\r\n") == std::string::npos && std::chrono::steady_clock::now() < fin) {
            const int n = t_.recibir(b, sizeof b, 500);
            if (n < 0) break;
            if (n > 0) r.append(b, (size_t) n);
        }
        const size_t f = r.find("\r\n\r\n");
        if (f == std::string::npos || r.find(" 101") == std::string::npos) {
            err = "the browser didn't accept the connection: " + cortar(r.substr(0, r.find('\r')), 120);
            return false;
        }
        buf_ = r.substr(f + 4);
        return true;
    }
    bool enviar(const std::string & texto) {
        std::string fr;
        fr += (char) 0x81;  // FIN + texto
        const size_t n = texto.size();
        if (n < 126) fr += (char) (0x80 | n);
        else if (n < 65536) { fr += (char) (0x80 | 126); fr += (char) (n >> 8); fr += (char) (n & 0xff); }
        else {
            fr += (char) (0x80 | 127);
            for (int i = 7; i >= 0; --i) fr += (char) ((uint64_t) n >> (8 * i) & 0xff);
        }
        std::mt19937 rng(std::random_device{}());
        unsigned char m[4];
        for (auto & c : m) c = (unsigned char) (rng() & 0xff);
        fr.append((const char *) m, 4);
        const size_t ini = fr.size();
        fr += texto;
        for (size_t i = 0; i < n; ++i) fr[ini + i] = (char) (fr[ini + i] ^ m[i % 4]);
        return t_.enviar(fr);
    }
    // El siguiente mensaje de texto completo (hasta `ms`).
    bool recibir(std::string & msg, int ms) {
        msg.clear();
        const auto fin = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        std::string partes;
        while (true) {
            // ¿Hay un marco entero en el búfer?
            if (buf_.size() >= 2) {
                const unsigned char b0 = (unsigned char) buf_[0], b1 = (unsigned char) buf_[1];
                uint64_t n = b1 & 0x7f;
                size_t cab = 2;
                if (n == 126 && buf_.size() >= 4) { n = ((unsigned char) buf_[2] << 8) | (unsigned char) buf_[3]; cab = 4; }
                else if (n == 127 && buf_.size() >= 10) {
                    n = 0;
                    for (int i = 0; i < 8; ++i) n = (n << 8) | (unsigned char) buf_[2 + i];
                    cab = 10;
                } else if (n >= 126) n = UINT64_MAX;
                if (b1 & 0x80) cab += 4;  // (el servidor no enmascara, pero por si acaso)
                if (n != UINT64_MAX && buf_.size() >= cab + n) {
                    std::string carga = buf_.substr(cab, (size_t) n);
                    if (b1 & 0x80) {
                        const std::string m = buf_.substr(cab - 4, 4);
                        for (size_t i = 0; i < carga.size(); ++i) carga[i] = (char) (carga[i] ^ m[i % 4]);
                    }
                    buf_.erase(0, cab + (size_t) n);
                    const int op = b0 & 0x0f;
                    if (op == 0x9) {  // ping → pong
                        std::string p;
                        p += (char) 0x8A;
                        p += (char) (0x80 | std::min<size_t>(carga.size(), 125));
                        p += std::string(4, '\0');
                        p += carga.substr(0, 125);
                        t_.enviar(p);
                        continue;
                    }
                    if (op == 0x8) return false;  // cerrada
                    if (op == 0x1 || op == 0x2 || op == 0x0) {
                        partes += carga;
                        if (b0 & 0x80) { msg = std::move(partes); return true; }
                    }
                    continue;
                }
            }
            const auto queda = std::chrono::duration_cast<std::chrono::milliseconds>(fin - std::chrono::steady_clock::now()).count();
            if (queda <= 0) return false;
            char b[65536];
            const int k = t_.recibir(b, sizeof b, (int) std::min<long long>(queda, 500));
            if (k < 0) return false;
            if (k > 0) buf_.append(b, (size_t) k);
        }
    }


  private:
    Tcp t_;
    std::string buf_;
};

// --------------------------------------------------------------------------------------------- una pestaña (CDP)
class Pagina {
  public:
    bool conectar(int puerto, const std::string & ws_url, std::string & err) {
        // ws://127.0.0.1:PUERTO/devtools/page/ID → la ruta
        const size_t p = ws_url.find("/devtools/");
        if (p == std::string::npos) { err = "odd tab address: " + ws_url; return false; }
        if (!ws_.conectar(puerto, ws_url.substr(p), err)) return false;
        ws_.enviar(json({{"id", ++id_}, {"method", "Page.enable"}, {"params", json::object()}}).dump());  // (para enterarse de los avisos)
        return true;
    }
    // Los avisos que sacó la página (alert, confirm…): paran la página entera hasta que alguien contesta.
    std::string avisos;
    // Una orden de CDP; el «result» (o null con err).
    json llamar(const std::string & metodo, const json & params, std::string & err, int ms = 20000) {
        const int id = ++id_;
        json q = {{"id", id}, {"method", metodo}, {"params", params}};
        if (!ws_.enviar(q.dump(-1, ' ', false, json::error_handler_t::replace))) { err = "the browser closed"; return nullptr; }
        std::string m;
        const auto fin = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (true) {
            const auto queda = std::chrono::duration_cast<std::chrono::milliseconds>(fin - std::chrono::steady_clock::now()).count();
            if (queda <= 0) { err = "the browser didn't answer " + metodo; return nullptr; }
            if (!ws_.recibir(m, (int) queda)) { err = "the browser didn't answer " + metodo; return nullptr; }
            json r = json::parse(m, nullptr, false);
            if (r.is_object() && r.value("method", "") == "Page.javascriptDialogOpening" && r.contains("params")) {
                const json & d = r["params"];
                const std::string tipo = d.value("type", std::string("alert"));
                const bool si = tipo != "prompt";
                avisos += "The page showed a message (" + tipo + "): «" + cortar(d.value("message", std::string()), 300) + "» — " + (si ? "accepted" : "cancelled") + ".\n";
                ws_.enviar(json({{"id", ++id_}, {"method", "Page.handleJavaScriptDialog"}, {"params", {{"accept", si}}}}).dump());
                continue;
            }
            if (r.is_discarded() || !r.contains("id") || r["id"] != id) continue;  // (eventos y otras respuestas)
            if (r.contains("error")) { err = r["error"].value("message", std::string("error")); return nullptr; }
            return r.contains("result") ? r["result"] : json::object();
        }
    }
    // JavaScript en la página: su valor (JSON) o null con err.
    json evaluar(const std::string & js, std::string & err, int ms = 20000) {
        json r = llamar("Runtime.evaluate", {{"expression", js}, {"returnByValue", true}, {"awaitPromise", true}}, err, ms);
        if (r.is_null()) return nullptr;
        if (r.contains("exceptionDetails")) {
            const auto & ex = r["exceptionDetails"];
            err = ex.contains("exception") && ex["exception"].contains("description") ? ex["exception"]["description"].get<std::string>()
                                                                                       : ex.value("text", std::string("JavaScript error"));
            return nullptr;
        }
        return r.contains("result") && r["result"].contains("value") ? r["result"]["value"] : json();
    }

  private:
    Ws ws_;
    int id_ = 0;
};

// --------------------------------------------------------------------------------------------- el navegador
struct Pestana {
    std::string id, titulo, url, ws;
};

inline fs::path carpeta_perfil() { return carpeta_usuario() / "agente" / "navegador"; }

// Chrome, Edge, Chromium o Brave (el primero que haya).
inline fs::path buscar_navegador() {
    if (const std::string e = entorno("CECE_NAVEGADOR"); !e.empty()) return ruta(e);
    std::vector<fs::path> v;
#if defined(_WIN32)
    for (const char * base : {"PROGRAMFILES", "PROGRAMFILES(X86)", "LOCALAPPDATA"}) {
        const std::string b = entorno(base);
        if (b.empty()) continue;
        v.push_back(ruta(b) / "Google" / "Chrome" / "Application" / "chrome.exe");
        v.push_back(ruta(b) / "Microsoft" / "Edge" / "Application" / "msedge.exe");
        v.push_back(ruta(b) / "BraveSoftware" / "Brave-Browser" / "Application" / "brave.exe");
        v.push_back(ruta(b) / "Chromium" / "Application" / "chrome.exe");
    }
#elif defined(__APPLE__)
    for (const char * a : {"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome", "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
                           "/Applications/Chromium.app/Contents/MacOS/Chromium", "/Applications/Brave Browser.app/Contents/MacOS/Brave Browser"})
        v.push_back(a);
    const std::string h = entorno("HOME");
    if (!h.empty()) v.push_back(ruta(h) / "Applications" / "Google Chrome.app" / "Contents" / "MacOS" / "Google Chrome");
#else
    const std::string path = entorno("PATH");
    for (const char * n : {"google-chrome", "google-chrome-stable", "chromium", "chromium-browser", "microsoft-edge", "microsoft-edge-stable", "brave-browser"}) {
        size_t i = 0;
        while (i <= path.size()) {
            const size_t f = path.find(':', i);
            const std::string d = path.substr(i, f == std::string::npos ? std::string::npos : f - i);
            if (!d.empty()) v.push_back(fs::path(d) / n);
            if (f == std::string::npos) break;
            i = f + 1;
        }
    }
#endif
    std::error_code ec;
    for (const auto & p : v)
        if (fs::exists(p, ec)) return p;
    return {};
}

// Arranca un programa suelto (sigue abierto aunque termine el agente).
inline bool lanzar_suelto(const std::vector<std::string> & args) {
#if defined(_WIN32)
    std::wstring cmd;
    for (const auto & a : args) {
        std::wstring w = wide_de(a), q = L"\"";
        for (wchar_t c : w) { if (c == L'"') q += L'\\'; q += c; }
        cmd += (cmd.empty() ? L"" : L" ") + q + L"\"";
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP | CREATE_BREAKAWAY_FROM_JOB, nullptr,
                        nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
#else
    std::vector<std::string> copia = args;
    std::vector<char *> argv;
    for (auto & a : copia) argv.push_back(a.data());
    argv.push_back(nullptr);
    const pid_t h = fork();
    if (h < 0) return false;
    if (h == 0) {
        setsid();
        if (fork() != 0) _exit(0);  // (nieto: no queda como hijo del programa)
        const int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        execv(argv[0], argv.data());
        _exit(127);
    }
    int st = 0;
    waitpid(h, &st, 0);
    return true;
#endif
}

class Navegador {
  public:
    // El del agente (con ventana, salvo CECE_NAVEGADOR_OCULTO=1).
    static Navegador & uno() {
        static Navegador n(false);
        return n;
    }
    // 🎨 Otro aparte y siempre sin ventana (para dibujar imágenes, vídeos y PDF sin tocar el del agente).
    static Navegador & oculto() {
        static Navegador n(true);
        return n;
    }
    explicit Navegador(bool para_dibujar) : dibujar_(para_dibujar) {}
    fs::path perfil() const { return dibujar_ ? carpeta_perfil().parent_path() / "navegador-oculto" : carpeta_perfil(); }

    // Que esté abierto y saber su puerto.
    bool asegurar(std::string & err) {
        if (puerto_ > 0 && vivo(puerto_)) return true;
        const fs::path dir = perfil();
        std::error_code ec;
        fs::create_directories(dir, ec);
        int p = puerto_de(dir);
        if (p > 0 && vivo(p)) { puerto_ = p; return true; }
        const fs::path exe = buscar_navegador();
        if (exe.empty()) {
            err = "I can't find Chrome, Edge, Chromium or Brave (install one, or CECE_NAVEGADOR=path)";
            return false;
        }
        fs::remove(dir / "DevToolsActivePort", ec);
        std::vector<std::string> args = {ruta_txt(exe), "--remote-debugging-port=0", "--user-data-dir=" + ruta_txt(dir), "--no-first-run",
                                         "--no-default-browser-check", "--disable-features=Translate", "--window-size=1280,900"};
        if (dibujar_ || !entorno("CECE_NAVEGADOR_OCULTO").empty()) args.push_back("--headless=new");
        if (dibujar_) args.insert(args.end(), {"--hide-scrollbars", "--mute-audio", "--force-color-profile=srgb"});
#if !defined(_WIN32)
        if (geteuid() == 0) args.push_back("--no-sandbox");  // (como root, Chrome no arranca con su caja de arena)
#endif
        args.push_back("about:blank");
        if (!lanzar_suelto(args)) { err = "couldn't open " + ruta_txt(exe.filename()); return false; }
        for (int i = 0; i < 150; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            p = puerto_de(dir);
            if (p > 0 && vivo(p)) {
                puerto_ = p;
                nombre_ = ruta_txt(exe.stem());
                return true;
            }
        }
        err = ruta_txt(exe.filename()) + " didn't open its control port in time";
        return false;
    }

    std::vector<Pestana> pestanas() {
        std::vector<Pestana> v;
        const json j = json::parse(http(puerto_, "GET", "/json/list"), nullptr, false);
        if (!j.is_array()) return v;
        for (const auto & t : j) {
            if (t.value("type", "") != "page") continue;
            const std::string u = t.value("url", "");
            if (u.rfind("devtools://", 0) == 0 || u.rfind("chrome-extension://", 0) == 0) continue;
            v.push_back({t.value("id", ""), t.value("title", ""), u, t.value("webSocketDebuggerUrl", "")});
        }
        return v;
    }
    // La pestaña con la que trabaja el agente (la última que usó; si no, la primera; si no hay, una nueva).
    bool actual(Pestana & p, std::string & err) {
        auto v = pestanas();
        for (const auto & t : v)
            if (t.id == actual_) { p = t; return true; }
        if (v.empty()) {
            if (!nueva("about:blank", p, err)) return false;
            return true;
        }
        p = v.front();
        actual_ = p.id;
        return true;
    }
    bool nueva(const std::string & url, Pestana & p, std::string & err) {
        int c = 0;
        std::string r = http(puerto_, "PUT", "/json/new?" + url, &c);
        if (c != 200) r = http(puerto_, "GET", "/json/new?" + url, &c);  // (los Chrome de antes)
        const json t = json::parse(r, nullptr, false);
        if (!t.is_object() || !t.contains("id")) { err = "couldn't open another tab"; return false; }
        p = {t.value("id", ""), t.value("title", ""), t.value("url", ""), t.value("webSocketDebuggerUrl", "")};
        actual_ = p.id;
        return true;
    }
    void elegir(const Pestana & p) {
        actual_ = p.id;
        http(puerto_, "GET", "/json/activate/" + p.id);
    }
    void cerrar(const Pestana & p) {
        http(puerto_, "GET", "/json/close/" + p.id);
        if (actual_ == p.id) actual_.clear();
    }
    // Cerrar el navegador del agente (el de su perfil; para las pruebas y «cerrar todo»).
    bool apagar() {
        int p = puerto_ > 0 ? puerto_ : puerto_de(perfil());
        if (p <= 0) return false;
        int c = 0;
        const json v = json::parse(http(p, "GET", "/json/version", &c, 1500), nullptr, false);
        if (c != 200 || !v.is_object()) return false;
        Pagina b;
        std::string err;
        if (!b.conectar(p, v.value("webSocketDebuggerUrl", ""), err)) return false;
        b.llamar("Browser.close", json::object(), err, 3000);
        // (que se cierre del todo: si no, el siguiente «asegurar» vería su puerto aún vivo y usaría uno que se va)
        for (int i = 0; i < 100 && vivo(p); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        std::error_code ec;
        fs::remove(perfil() / "DevToolsActivePort", ec);
        puerto_ = 0;
        actual_.clear();
        return true;
    }
    int puerto() const { return puerto_; }
    const std::string & nombre() const { return nombre_; }

  private:
    static int puerto_de(const fs::path & dir) {
        std::string t;
        if (!leer_archivo(dir / "DevToolsActivePort", t)) return 0;
        return std::atoi(t.c_str());
    }
    static bool vivo(int p) {
        int c = 0;
        http(p, "GET", "/json/version", &c, 1500);
        return c == 200;
    }
    bool dibujar_ = false;
    int puerto_ = 0;
    std::string actual_, nombre_ = "the browser";
};

// --------------------------------------------------------------------------------------------- lo que ve el agente
// Marca los elementos que se pueden usar (visibles) con data-cece="N" y devuelve la página resumida.
inline const char * kLeerJs = R"JS((() => {
  const visible = e => { const r = e.getBoundingClientRect(); if (r.width < 1 || r.height < 1) return false;
    const s = getComputedStyle(e); if (s.visibility === 'hidden' || s.display === 'none' || +s.opacity === 0) return false;
    return r.bottom > 0 && r.right > 0 && r.top < innerHeight && r.left < innerWidth; };
  const sel = 'a[href],button,input:not([type=hidden]),textarea,select,summary,[role=button],[role=link],[role=tab],[role=menuitem],' +
              '[role=checkbox],[role=radio],[role=option],[role=switch],[role=textbox],[role=combobox],[contenteditable=""],[contenteditable=true],[onclick]';
  const tipos = {A: 'link', BUTTON: 'button', INPUT: 'field', TEXTAREA: 'field', SELECT: 'dropdown', SUMMARY: 'button'};
  const els = [], lista = window.__cece = [null]; let n = 0;
  const todos = function* (raiz) { for (const e of raiz.querySelectorAll('*')) { if (e.matches(sel)) yield e; if (e.shadowRoot) yield* todos(e.shadowRoot); } };
  for (const e of todos(document)) {
    if (!visible(e)) continue;
    if (++n > 150) break;
    lista.push(e);
    let t = (e.getAttribute('aria-label') || (e.tagName === 'INPUT' || e.tagName === 'TEXTAREA' ? '' : e.innerText) || e.placeholder ||
             e.title || e.alt || e.name || e.id || '').trim().replace(/\s+/g, ' ').slice(0, 80);
    let tipo = tipos[e.tagName] || (e.getAttribute('role') === 'link' ? 'link' : e.isContentEditable ? 'field' : 'button');
    if (e.tagName === 'INPUT') { const ty = (e.type || 'text').toLowerCase();
      if (ty === 'checkbox' || ty === 'radio') tipo = (ty === 'checkbox' ? 'checkbox' : 'option') + (e.checked ? ' ✓' : '');
      else if (ty === 'submit' || ty === 'button') { tipo = 'button'; t = t || e.value; } else tipo = 'field' + (ty !== 'text' ? ':' + ty : ''); }
    let v = '';
    if ((e.tagName === 'INPUT' || e.tagName === 'TEXTAREA') && e.type !== 'password' && e.value && tipo.startsWith('field')) v = String(e.value).slice(0, 50);
    if (e.tagName === 'SELECT' && e.selectedOptions[0]) v = e.selectedOptions[0].text.slice(0, 50);
    els.push('[' + n + '] ' + tipo + ' «' + t + '»' + (v ? ' = «' + v + '»' : '') + (e.disabled ? ' (disabled)' : ''));
  }
  const texto = (document.body ? document.body.innerText : '').replace(/[ \t]+/g, ' ').replace(/\n\s*\n+/g, '\n').trim();
  return {titulo: document.title, url: location.href, elementos: els, texto: texto.slice(0, 6000), largo: texto.length,
          abajo: Math.max(0, document.documentElement.scrollHeight - innerHeight - scrollY)};
})())JS";

// El centro (en la ventana) de un elemento [n], o de uno cuyo texto contenga `texto`; lo trae a la vista.
inline std::string js_buscar(int n, const std::string & texto) {
    return "(() => { let e = null;" +
           (n > 0 ? "e = (window.__cece || [])[" + std::to_string(n) + "]; if (e && !e.isConnected) e = null;"
                  : "const q = " + json(minus(texto)).dump() +
                        "; const todos = [...document.querySelectorAll('a,button,input,textarea,select,summary,label,[role],[onclick],[contenteditable]')];"
                        "const t = el => ((el.getAttribute('aria-label')||'') + ' ' + (el.innerText||'') + ' ' + (el.value||'') + ' ' + (el.placeholder||'') + ' ' + (el.title||'')).toLowerCase();"
                        "e = todos.find(el => t(el).trim() === q) || todos.find(el => t(el).includes(q));"
                        "if (!e) { const w = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT); let nd;"
                        " while ((nd = w.nextNode())) if (nd.textContent.toLowerCase().includes(q)) { e = nd.parentElement; break; } }") +
           "if (!e) return null; e.scrollIntoView({block: 'center', inline: 'center'}); const r = e.getBoundingClientRect();"
           "window.__cece_ahora = e; return {x: r.left + r.width / 2, y: r.top + r.height / 2, tag: e.tagName, editable: e.isContentEditable || ['INPUT','TEXTAREA'].includes(e.tagName)}; })()";
}

struct Tecla {
    const char * nombre, * key, * code;
    int vk;
    const char * texto;
};
inline const Tecla * tecla(const std::string & n) {
    static const Tecla t[] = {{"enter", "Enter", "Enter", 13, "\r"},          {"intro", "Enter", "Enter", 13, "\r"},
                              {"tab", "Tab", "Tab", 9, ""},                   {"escape", "Escape", "Escape", 27, ""},
                              {"esc", "Escape", "Escape", 27, ""},            {"backspace", "Backspace", "Backspace", 8, ""},
                              {"borrar", "Backspace", "Backspace", 8, ""},    {"delete", "Delete", "Delete", 46, ""},
                              {"suprimir", "Delete", "Delete", 46, ""},       {"space", " ", "Space", 32, " "},
                              {"espacio", " ", "Space", 32, " "},             {"up", "ArrowUp", "ArrowUp", 38, ""},
                              {"arriba", "ArrowUp", "ArrowUp", 38, ""},       {"down", "ArrowDown", "ArrowDown", 40, ""},
                              {"abajo", "ArrowDown", "ArrowDown", 40, ""},    {"left", "ArrowLeft", "ArrowLeft", 37, ""},
                              {"izquierda", "ArrowLeft", "ArrowLeft", 37, ""}, {"right", "ArrowRight", "ArrowRight", 39, ""},
                              {"derecha", "ArrowRight", "ArrowRight", 39, ""}, {"pagedown", "PageDown", "PageDown", 34, ""},
                              {"pageup", "PageUp", "PageUp", 33, ""},         {"home", "Home", "Home", 36, ""},
                              {"end", "End", "End", 35, ""},                  {"f5", "F5", "F5", 116, ""}};
    for (const auto & x : t)
        if (n == x.nombre) return &x;
    return nullptr;
}

// --------------------------------------------------------------------------------------------- la herramienta
struct Resultado {
    std::string texto, imagen;  // imagen: PNG guardado (captura de la página)
};

class Herramienta {
  public:
    bool ve_imagenes = false;
    bool directo = true;
    std::function<std::string(const std::string &)> guardar_png;  // (bytes PNG → ruta del archivo)

    // Qué quiere hacer, con el nombre de aquí.
    static std::string accion_de(const json & a) {
        // (los modelos también lo dicen en inglés)
        static const std::map<std::string, std::string> kAlias = {{"open", "abrir"}, {"goto", "abrir"}, {"navigate", "abrir"}, {"ir", "abrir"}, {"search", "abrir"}, {"buscar", "abrir"}, {"read", "leer"},
            {"click", "pulsar"}, {"type", "escribir"}, {"fill", "escribir"}, {"write", "escribir"}, {"press", "teclas"}, {"key", "teclas"}, {"keys", "teclas"}, {"scroll", "bajar"}, {"scroll_down", "bajar"},
            {"down", "bajar"}, {"scroll_up", "subir"}, {"up", "subir"}, {"back", "atras"}, {"forward", "adelante"}, {"reload", "recargar"}, {"refresh", "recargar"}, {"wait", "esperar"},
            {"screenshot", "captura"}, {"tabs", "pestanas"}, {"tab", "pestana"}, {"close_tab", "cerrar_pestana"}, {"select", "escribir"}, {"elegir", "escribir"}};
        const std::string acc = minus(a.contains("accion") && a["accion"].is_string() ? a["accion"].get<std::string>() : a.contains("action") && a["action"].is_string() ? a["action"].get<std::string>()
                                : a.contains("url") || a.contains("buscar") ? std::string("abrir") : std::string("leer"));
        const auto it = kAlias.find(acc);
        return it != kAlias.end() ? it->second : acc;
    }

    Resultado usar(const json & a) {
        Resultado r;
        std::string err;
        Navegador & nv = Navegador::uno();
        const std::string acc = accion_de(a);
        if (!nv.asegurar(err)) { r.texto = "ERROR: " + err; return r; }
        auto texto = [&](const char * k) { return a.contains(k) && a[k].is_string() ? a[k].get<std::string>() : std::string(); };
        auto entero = [&](const char * k, int def) {
            if (!a.contains(k)) return def;
            if (a[k].is_number()) return (int) a[k].get<double>();
            if (a[k].is_string()) return std::atoi(a[k].get<std::string>().c_str());
            return def;
        };
        Pestana p;
        if (acc == "pestanas" || acc == "pestañas") {
            int i = 0;
            Pestana act;
            nv.actual(act, err);
            for (const auto & t : nv.pestanas())
                r.texto += "[" + std::to_string(++i) + "] " + (t.id == act.id ? "▶ " : "") + cortar(t.titulo, 60) + " — " + cortar(t.url, 100) + "\n";
            if (r.texto.empty()) r.texto = "(no tabs)";
            return r;
        }
        if (acc == "pestana" || acc == "pestaña" || acc == "cerrar_pestana" || acc == "cerrar_pestaña") {
            const auto v = nv.pestanas();
            const int n = entero("n", 0);
            if (n < 1 || n > (int) v.size()) { r.texto = "ERROR: there's no tab " + std::to_string(n) + " (see «pestanas»)"; return r; }
            if (acc.rfind("cerrar", 0) == 0) { nv.cerrar(v[n - 1]); r.texto = "Closed."; return r; }
            nv.elegir(v[n - 1]);
        }
        std::string url_q = texto("url");
        for (const char * k : {"buscar", "query", "texto", "text"}) if (url_q.empty() && acc == "abrir") url_q = texto(k);
        if (acc == "abrir" && a.value("nueva", false)) {
            if (!nv.nueva(normalizar(url_q), p, err)) { r.texto = "ERROR: " + err; return r; }
        } else if (!nv.actual(p, err)) {
            r.texto = "ERROR: " + err;
            return r;
        }
        Pagina pg;
        if (!pg.conectar(nv.puerto(), p.ws, err)) { r.texto = "ERROR: " + err; return r; }
        std::string pre;  // lo que se hizo (va antes de la página)
        if (acc == "abrir") {
            const std::string u = normalizar(url_q);
            if (u.empty()) { r.texto = "ERROR: url is missing"; return r; }
            if (!a.value("nueva", false)) {
                json res = pg.llamar("Page.navigate", {{"url", u}}, err, 30000);
                if (res.is_null()) { r.texto = "ERROR: " + err; return r; }
                if (res.contains("errorText") && !res["errorText"].get<std::string>().empty()) {
                    r.texto = "ERROR: couldn't open " + u + ": " + res["errorText"].get<std::string>();
                    return r;
                }
            }
            esperar_carga(pg);
            pre = "Opened " + u + ".\n";
        } else if (acc == "pulsar" || acc == "clic" || acc == "escribir" || acc == "rellenar") {
            const int n = entero("n", 0);
            const std::string q = !texto("elemento").empty() ? texto("elemento") : texto("element");
            std::vector<std::string> antes;  // (las pestañas que había: un enlace puede abrir otra)
            for (const auto & t : nv.pestanas()) antes.push_back(t.id);
            if (n <= 0 && q.empty()) { r.texto = "ERROR: say which element: n (its number in «leer») or elemento (its text)"; return r; }
            json e = pg.evaluar(js_buscar(n, q), err);
            if (e.is_null() || !e.is_object()) {
                r.texto = "ERROR: I can't find " + (n > 0 ? "element [" + std::to_string(n) + "] (use «leer» again: the page changed)" : "«" + q + "»") +
                          (err.empty() ? "" : " (" + err + ")");
                return r;
            }
            const double x = e.value("x", 0.0), y = e.value("y", 0.0);
            pg.llamar("Input.dispatchMouseEvent", {{"type", "mouseMoved"}, {"x", x}, {"y", y}}, err);
            pg.llamar("Input.dispatchMouseEvent", {{"type", "mousePressed"}, {"x", x}, {"y", y}, {"button", "left"}, {"clickCount", 1}}, err);
            pg.llamar("Input.dispatchMouseEvent", {{"type", "mouseReleased"}, {"x", x}, {"y", y}, {"button", "left"}, {"clickCount", 1}}, err);
            const std::string nombre = n > 0 ? "[" + std::to_string(n) + "]" : "«" + q + "»";
            if ((acc == "escribir" || acc == "rellenar") && e.value("tag", "") == "SELECT") {  // un desplegable: se elige la opción
                const std::string t = !texto("texto").empty() ? texto("texto") : texto("text");
                const json v = pg.evaluar("(() => { const e = window.__cece_ahora, q = " + json(minus(t)).dump() + "; const o = [...e.options]; const x = o.find(i => i.text.trim().toLowerCase() === q || String(i.value).toLowerCase() === q) || "
                                          "o.find(i => i.text.toLowerCase().includes(q)); if (!x) return o.slice(0, 40).map(i => i.text.trim()).join(' | '); e.value = x.value; e.dispatchEvent(new Event('input', {bubbles: true})); "
                                          "e.dispatchEvent(new Event('change', {bubbles: true})); return true; })()", err);
                if (!v.is_boolean()) { r.texto = "ERROR: that dropdown doesn't have «" + t + "». Its options: " + (v.is_string() ? v.get<std::string>() : std::string("(none)")); return r; }
                pg.llamar("Input.dispatchKeyEvent", {{"type", "rawKeyDown"}, {"key", "Escape"}, {"code", "Escape"}, {"windowsVirtualKeyCode", 27}}, err);
                pre = "Chose «" + cortar(t, 80) + "» in " + nombre + ".\n";
            } else if (acc == "escribir" || acc == "rellenar") {
                const std::string t = !texto("texto").empty() ? texto("texto") : texto("text");
                if (a.value("borrar", true))
                    pg.evaluar("(() => { const e = document.activeElement; if (!e) return; if ('value' in e && e.tagName !== 'BUTTON') { e.select ? e.select() : 0; "
                               "e.value = ''; e.dispatchEvent(new Event('input', {bubbles: true})); } else if (e.isContentEditable) { "
                               "document.execCommand('selectAll'); document.execCommand('delete'); } })()",
                               err);
                if (!t.empty()) pg.llamar("Input.insertText", {{"text", t}}, err);
                if (a.value("enter", false)) pulsar_tecla(pg, *tecla("enter"), 0, err);
                pre = "Typed «" + cortar(t, 80) + "» in " + nombre + (a.value("enter", false) ? " and Enter" : "") + ".\n";
            } else {
                pre = "Clicked " + nombre + ".\n";
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
            esperar_carga(pg);
            for (const auto & t : nv.pestanas())
                if (std::find(antes.begin(), antes.end(), t.id) == antes.end()) {  // 🗂 se abrió en otra pestaña: se sigue en ella
                    nv.elegir(t);
                    Pagina otra;
                    if (!otra.conectar(nv.puerto(), t.ws, err)) break;
                    esperar_carga(otra);
                    r.texto = pg.avisos + pre + "It opened in a new tab (you are in it now).\n" + leer(otra, 2500);
                    if (ve_imagenes && directo && guardar_png)
                        if (json c = otra.llamar("Page.captureScreenshot", {{"format", "png"}}, err, 30000); !c.is_null() && c.contains("data")) r.imagen = guardar_png(adjuntos::desde_base64(c["data"].get<std::string>()));
                    return r;
                }
        } else if (acc == "teclas" || acc == "tecla") {
            std::string combo = minus(!texto("teclas").empty() ? texto("teclas") : texto("keys"));
            int mods = 0;
            std::string k;
            size_t i = 0;
            while (i <= combo.size()) {
                const size_t f = combo.find('+', i);
                const std::string parte = recortar(combo.substr(i, f == std::string::npos ? std::string::npos : f - i));
                if (parte == "ctrl" || parte == "control") mods |= 2;
                else if (parte == "alt") mods |= 1;
                else if (parte == "shift" || parte == "mayus" || parte == "mayús") mods |= 8;
                else if (parte == "cmd" || parte == "meta" || parte == "win") mods |= 4;
                else k = parte;
                if (f == std::string::npos) break;
                i = f + 1;
            }
            const Tecla * t = tecla(k);
            Tecla letra{"", "", "", 0, ""};
            static thread_local std::string kk, cc;
            if (!t && k.size() == 1) {
                kk = k;
                cc = std::string("Key") + (char) std::toupper((unsigned char) k[0]);
                letra = {"", kk.c_str(), cc.c_str(), std::toupper((unsigned char) k[0]), mods ? "" : kk.c_str()};
                t = &letra;
            }
            if (!t) { r.texto = "ERROR: I don't know the key «" + k + "» (enter, tab, escape, backspace, flechas, pagedown, ctrl+a…)"; return r; }
            pulsar_tecla(pg, *t, mods, err);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            esperar_carga(pg);
            pre = "Pressed " + combo + ".\n";
        } else if (acc == "bajar" || acc == "subir") {
            const int c = std::max(1, entero("cantidad", 1));
            pg.evaluar("window.scrollBy(0, " + std::to_string((acc == "bajar" ? 1 : -1) * c * 600) + ")", err);
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            pre = acc == "bajar" ? "Scrolled down.\n" : "Scrolled up.\n";
        } else if (acc == "atras" || acc == "atrás" || acc == "adelante" || acc == "recargar") {
            pg.evaluar(acc == "recargar" ? "location.reload()" : acc == "adelante" ? "history.forward()" : "history.back()", err);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            esperar_carga(pg);
            pre = "Done: " + acc + ".\n";
        } else if (acc == "js" || acc == "javascript") {
            const std::string c = texto("codigo");
            if (c.empty()) { r.texto = "ERROR: codigo is missing"; return r; }
            json v = pg.evaluar(c, err);
            if (!err.empty()) { r.texto = "JavaScript ERROR: " + err; return r; }
            r.texto = "Result: " + cortar(v.dump(-1, ' ', false, json::error_handler_t::replace), 20000);
            return r;
        } else if (acc == "esperar") {
            const std::string q = minus(texto("texto"));
            const int s = std::clamp(entero("segundos", 10), 1, 120);
            const auto fin = std::chrono::steady_clock::now() + std::chrono::seconds(s);
            bool visto = q.empty();
            while (!visto && std::chrono::steady_clock::now() < fin && !g_parar.load()) {
                json v = pg.evaluar("(document.body ? document.body.innerText : '').toLowerCase().includes(" + json(q).dump() + ")", err);
                if (v.is_boolean() && v.get<bool>()) visto = true;
                else std::this_thread::sleep_for(std::chrono::milliseconds(300));
            }
            if (q.empty()) std::this_thread::sleep_for(std::chrono::seconds(s));
            pre = visto ? (q.empty() ? "Waited.\n" : "«" + texto("texto") + "» is there now.\n")
                        : "«" + texto("texto") + "» didn't appear in " + std::to_string(s) + " s.\n";
        } else if (acc == "captura") {
            json c = pg.llamar("Page.captureScreenshot", {{"format", "png"}}, err, 30000);
            if (c.is_null() || !c.contains("data")) { r.texto = "ERROR: " + err; return r; }
            const std::string png = adjuntos::desde_base64(c["data"].get<std::string>());
            if (ve_imagenes && guardar_png) {
                r.imagen = guardar_png(png);
                r.texto = "Screenshot of the page (you have it in front of you).\n";
                return r;
            }
            pre = "(this model can't see images: here's the page as text)\n";
        } else if (acc != "leer" && acc != "pestana" && acc != "pestaña") {
            r.texto = "ERROR: unknown action «" + acc + "» (abrir, leer, pulsar, escribir, teclas, bajar, subir, atras, recargar, esperar, "
                      "captura, js, pestanas, pestana, cerrar_pestana)";
            return r;
        }
        // 👁 En directo: cómo quedó la página (y su captura si el modelo ve).
        const std::string pagina = leer(pg, acc == "leer" ? 6000 : 2500);
        r.texto = pg.avisos + pre + pagina;
        if (ve_imagenes && directo && guardar_png && acc != "leer" && acc != "esperar") {
            json c = pg.llamar("Page.captureScreenshot", {{"format", "png"}}, err, 30000);
            if (!c.is_null() && c.contains("data")) r.imagen = guardar_png(adjuntos::desde_base64(c["data"].get<std::string>()));
        }
        return r;
    }

  private:
    static std::string normalizar(std::string u) {
        u = recortar(u);
        if (u.empty()) return u;
        if (u.find("://") != std::string::npos || u.rfind("about:", 0) == 0 || u.rfind("data:", 0) == 0) return u;
        std::error_code ec;
        if (fs::exists(ruta(u), ec)) {  // (un archivo de este equipo)
            std::string p = ruta_txt(fs::absolute(ruta(u), ec));
            for (char & c : p) if (c == '\\') c = '/';
            return std::string("file://") + (p[0] == '/' ? "" : "/") + p;
        }
        if (u.rfind("localhost", 0) == 0 || u.rfind("127.0.0.1", 0) == 0) return "http://" + u;
        if (u.find(' ') != std::string::npos || u.find('.') == std::string::npos) {  // (no es una dirección: se busca)
            const std::string b = entorno("CECE_BUSCADOR_WEB");  // («https://www.google.com/search?q=»: otro buscador)
            return (b.empty() ? std::string("https://duckduckgo.com/?q=") : b) + codificar(u);
        }
        return "https://" + u;
    }
    static std::string codificar(const std::string & s) {
        std::string r;
        char b[4];
        for (unsigned char c : s) {
            if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') r += (char) c;
            else if (c == ' ') r += '+';
            else { std::snprintf(b, sizeof b, "%%%02X", c); r += b; }
        }
        return r;
    }
    static void esperar_carga(Pagina & pg) {
        std::string err;
        const auto fin = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (std::chrono::steady_clock::now() < fin && !g_parar.load()) {
            json v = pg.evaluar("document.readyState", err, 5000);
            if (v.is_string() && v.get<std::string>() == "complete") break;
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    static void pulsar_tecla(Pagina & pg, const Tecla & t, int mods, std::string & err) {
        json d = {{"type", std::string(t.texto).empty() ? "rawKeyDown" : "keyDown"}, {"key", t.key}, {"code", t.code},
                  {"windowsVirtualKeyCode", t.vk}, {"nativeVirtualKeyCode", t.vk}, {"modifiers", mods}};
        if (!std::string(t.texto).empty()) { d["text"] = t.texto; d["unmodifiedText"] = t.texto; }
        pg.llamar("Input.dispatchKeyEvent", d, err);
        pg.llamar("Input.dispatchKeyEvent", {{"type", "keyUp"}, {"key", t.key}, {"code", t.code}, {"windowsVirtualKeyCode", t.vk},
                                             {"nativeVirtualKeyCode", t.vk}, {"modifiers", mods}},
                  err);
    }
    static std::string leer(Pagina & pg, size_t max_texto) {
        std::string err;
        json v = pg.evaluar(kLeerJs, err);
        if (!v.is_object()) return "(couldn't read the page: " + err + ")";
        // (entre [Página] y [/Página]: el agente deja al modelo solo la última vista de la página)
        std::string r = "[Página]\nPage: «" + v.value("titulo", std::string()) + "» — " + v.value("url", std::string()) + "\n";
        if (v.contains("elementos") && !v["elementos"].empty()) {
            r += "Elements (click/type with n):\n";
            for (const auto & e : v["elementos"]) r += "  " + e.get<std::string>() + "\n";
        }
        std::string t = v.value("texto", std::string());
        if (t.size() > max_texto) t = t.substr(0, max_texto) + "\n[… more text: bajar, or js to read it]";
        r += "Text:\n" + (t.empty() ? std::string("(empty)") : t) + "\n";
        const int abajo = v.value("abajo", 0);
        if (abajo > 50) r += "(there's more page below: accion bajar)\n";
        return r + "[/Página]\n";
    }
};

}  // namespace nav
}  // namespace cece
