// app_posix.hpp - Lo común de la app de Linux y de macOS: el motor (cece-local-ai-run servir) en segundo plano, sus
// páginas mientras arranca, una sola app abierta y dónde se guarda todo.  La ventana va aparte: GTK + WebKitGTK en
// Linux (cece_app_gtk.cpp) y Cocoa + WKWebView en macOS (cece_app_mac.mm).  Lo mismo que hace la de Windows.
#pragma once

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <sys/prctl.h>
#endif

#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "reabrir.hpp"

#ifndef CECE_VERSION
#define CECE_VERSION "?"
#endif

extern char ** environ;

namespace cece_app {

// ---------------------------------------------------------------- carpetas
inline bool existe(const std::string & p) {
    struct stat st;
    return !p.empty() && stat(p.c_str(), &st) == 0;
}
inline void crear_carpetas(const std::string & p) {
    std::string a;
    for (size_t i = 0; i <= p.size(); ++i) {
        if (i == p.size() || p[i] == '/') {
            if (!a.empty()) mkdir(a.c_str(), 0755);
        }
        if (i < p.size()) a += p[i];
    }
}
inline std::string carpeta_de(const std::string & f) {
    const size_t i = f.rfind('/');
    return i == std::string::npos ? std::string(".") : f.substr(0, i);
}
// La carpeta del programa de verdad (sin enlaces: el de ~/Applications o ~/.local/bin lleva a la instalación).
inline std::string carpeta_programa() {
    char b[PATH_MAX] = {0};
#if defined(__APPLE__)
    uint32_t n = sizeof b;
    if (_NSGetExecutablePath(b, &n) != 0) return ".";
#else
    const ssize_t n = readlink("/proc/self/exe", b, sizeof b - 1);
    if (n <= 0) return ".";
    b[n] = 0;
#endif
    char r[PATH_MAX] = {0};
    return carpeta_de(realpath(b, r) ? std::string(r) : std::string(b));
}
// La misma que el programa: CECE_HOME; si no, ~/Library/Application Support/cece-local-ai o
// $XDG_DATA_HOME|~/.local/share/cece-local-ai.
inline std::string carpeta_datos() {
    if (const char * h = std::getenv("CECE_HOME"); h && *h) return h;
    const char * home = std::getenv("HOME");
    const std::string casa = home ? home : ".";
#if defined(__APPLE__)
    return casa + "/Library/Application Support/cece-local-ai";
#else
    if (const char * x = std::getenv("XDG_DATA_HOME"); x && *x) return std::string(x) + "/cece-local-ai";
    return casa + "/.local/share/cece-local-ai";
#endif
}

inline std::string leer_cola(const std::string & f, size_t lineas = 25) {
    std::ifstream in(f, std::ios::binary);
    if (!in) return "";
    std::stringstream ss;
    ss << in.rdbuf();
    std::string t = ss.str();
    size_t n = 0, i = t.size();
    while (i > 0 && n <= lineas) if (t[--i] == '\n') ++n;
    if (i > 0) t = t.substr(i + 1);
    // (sin colores de la terminal)
    std::string r;
    for (size_t k = 0; k < t.size(); ++k) {
        if (t[k] == '\x1b') { while (k < t.size() && !std::isalpha((unsigned char) t[k])) ++k; continue; }
        r += t[k];
    }
    return r;
}
inline std::string html_seguro(const std::string & s) {
    std::string r;
    for (char c : s) {
        if (c == '<') r += "&lt;";
        else if (c == '>') r += "&gt;";
        else if (c == '&') r += "&amp;";
        else if (c == '"') r += "&quot;";
        else r += c;
    }
    return r;
}

// ---------------------------------------------------------------- HTTP a 127.0.0.1 (lo justo)
inline int http(const char * metodo, int puerto, const std::string & ruta, std::string * cuerpo, const std::string & cabeceras,
                int ms, const std::string & datos = "") {
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
    fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t) puerto);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int codigo = 0;
    auto esperar = [&](short ev) {
        pollfd p{s, ev, 0};
        return poll(&p, 1, ms) == 1 && !(p.revents & (POLLERR | POLLNVAL));
    };
    if (connect(s, (sockaddr *) &a, sizeof a) != 0 && errno != EINPROGRESS) { close(s); return 0; }
    if (!esperar(POLLOUT)) { close(s); return 0; }
    int err = 0;
    socklen_t le = sizeof err;
    getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &le);
    if (err != 0) { close(s); return 0; }
    std::string q = std::string(metodo) + " " + ruta + " HTTP/1.0\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
    if (!cabeceras.empty()) q += cabeceras + "\r\n";
    if (!datos.empty() || std::string(metodo) == "POST") q += "Content-Length: " + std::to_string(datos.size()) + "\r\n";
    q += "\r\n" + datos;
    size_t env = 0;
    while (env < q.size()) {
        if (!esperar(POLLOUT)) { close(s); return 0; }
        const ssize_t n = send(s, q.data() + env, q.size() - env, 0);
        if (n <= 0) { close(s); return 0; }
        env += (size_t) n;
    }
    std::string r;
    char b[4096];
    while (esperar(POLLIN)) {
        const ssize_t n = recv(s, b, sizeof b, 0);
        if (n <= 0) break;
        r.append(b, (size_t) n);
        if (r.size() > (8u << 20)) break;
    }
    close(s);
    if (r.compare(0, 5, "HTTP/") == 0) {
        const size_t sp = r.find(' ');
        if (sp != std::string::npos) codigo = std::atoi(r.c_str() + sp + 1);
    }
    if (cuerpo) {
        const size_t f = r.find("\r\n\r\n");
        *cuerpo = f == std::string::npos ? std::string() : r.substr(f + 4);
    }
    return codigo;
}
// ¿Es un «cece servir» lo que responde en ese puerto?
inline bool es_cece(int puerto) {
    std::string c;
    return http("GET", puerto, "/health", &c, "", 1500) == 200 && c.find("\"version\"") != std::string::npos &&
           c.find("\"modelos\"") != std::string::npos;
}
inline bool puerto_libre(int puerto) {
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t) puerto);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool ok = bind(s, (sockaddr *) &a, sizeof a) == 0;
    close(s);
    return ok;
}
inline int otro_puerto() {
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int p = 0;
    if (bind(s, (sockaddr *) &a, sizeof a) == 0) {
        socklen_t l = sizeof a;
        if (getsockname(s, (sockaddr *) &a, &l) == 0) p = ntohs(a.sin_port);
    }
    close(s);
    return p;
}

// ---------------------------------------------------------------- el motor (cece-local-ai-run servir)
struct Motor {
    pid_t pid = -1;
    int puerto = 8080;
    bool propio = false;  // lo arrancó la app (y lo para al salir)
    std::string token;    // el del panel (para pedirle que pare)
    std::string registro, error;

    // Junto a la app; si no, el enlace de ~/.local/bin (el instalador lo crea); CECE_MOTOR manda.
    static std::string programa() {
        if (const char * m = std::getenv("CECE_MOTOR"); m && *m) return m;
        const std::string d = carpeta_programa();
        for (const char * n : {"cece-local-ai-run", "cece"})
            if (existe(d + "/" + n)) return d + "/" + n;
        const char * home = std::getenv("HOME");
        const std::string l = std::string(home ? home : "") + "/.local/bin/cece-local-ai-run";
        return existe(l) ? l : d + "/cece-local-ai-run";
    }
    bool vivo() {
        if (pid <= 0) return false;
        int st = 0;
        const pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) { pid = -1; salida = st; return false; }
        return r == 0;
    }
    // Se cerró sin que nadie se lo pidiera: cómo salió, y su registro, guardado si se va a abrir otra vez.
    int salida = 0;
    bool de_golpe() const { return !(WIFEXITED(salida) && WEXITSTATUS(salida) == 0); }
    void anotar_cierre(bool reabre) {
        const std::string como = WIFSIGNALED(salida) ? std::string("signal ") + std::to_string(WTERMSIG(salida)) + ", " + strsignal(WTERMSIG(salida))
                                                     : "code " + std::to_string(WEXITSTATUS(salida));
        if (FILE * f = std::fopen(registro.c_str(), "ab")) { const std::string n = Reabrir::nota(como, reabre); std::fwrite(n.data(), 1, n.size(), f); std::fclose(f); }
        if (reabre && registro.size() > 4) std::rename(registro.c_str(), (registro.substr(0, registro.size() - 4) + "-anterior.log").c_str());
    }

    // Arranca (o encuentra) el motor.  1: ya hay uno listo · 0: arrancado (falta esperar) · -1: no (ver error).
    // Desde el hilo principal: en Linux, el motor se para solo si se cierra el hilo que lo arrancó (PR_SET_PDEATHSIG).
    int lanzar(int puerto_pedido) {
        error.clear();
        if (puerto_pedido <= 0 && es_cece(8080)) { puerto = 8080; propio = false; return 1; }
        if (puerto_pedido > 0 && es_cece(puerto_pedido)) { puerto = puerto_pedido; propio = false; return 1; }
        puerto = puerto_pedido > 0 ? puerto_pedido : (puerto_libre(8080) ? 8080 : otro_puerto());
        if (puerto <= 0) { error = "I can't find a free port on 127.0.0.1"; return -1; }
        const std::string exe = programa();
        if (!existe(exe)) { error = "no encuentro " + exe + " (run the installer again)"; return -1; }
        const std::string datos = carpeta_datos();
        crear_carpetas(datos + "/registros");
        registro = datos + "/registros/app-motor.log";
        // Un token para el panel que conoce la app: con él le pide al motor que pare de forma ordenada.
        std::random_device rd;
        char b[40];
        std::snprintf(b, sizeof b, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
        token = b;
        // Todo preparado antes de fork (después, en el hijo, solo llamadas seguras).
        const std::string p = std::to_string(puerto);
        std::vector<std::string> args = {exe, "servir", "--puerto", p, "--sin-color"};
        std::vector<char *> argv;
        for (auto & x : args) argv.push_back(x.data());
        argv.push_back(nullptr);
        std::vector<std::string> ent;
        for (char ** e = environ; e && *e; ++e)
            if (std::strncmp(*e, "CECE_PANEL_TOKEN=", 17) != 0) ent.push_back(*e);
        ent.push_back("CECE_PANEL_TOKEN=" + token);
        std::vector<char *> envp;
        for (auto & x : ent) envp.push_back(x.data());
        envp.push_back(nullptr);
        const int log = open(registro.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        const int nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
        const pid_t padre = getpid();
        const pid_t h = fork();
        if (h < 0) {
            if (log >= 0) close(log);
            if (nul >= 0) close(nul);
            error = std::string("couldn't start the engine: ") + std::strerror(errno);
            return -1;
        }
        if (h == 0) {
            setpgid(0, 0);  // su propio grupo: al pararlo se para con lo que arranque él
#if !defined(__APPLE__)
            prctl(PR_SET_PDEATHSIG, SIGTERM);  // si la app se cierra de golpe, el motor también
            if (getppid() != padre) _exit(1);
#else
            (void) padre;
#endif
            if (nul >= 0) dup2(nul, 0);
            if (log >= 0) { dup2(log, 1); dup2(log, 2); }
            if (chdir(datos.c_str()) != 0) { /* (sigue donde esté) */ }
            execve(argv[0], argv.data(), envp.data());
            _exit(127);
        }
        if (log >= 0) close(log);
        if (nul >= 0) close(nul);
        pid = h;
        propio = true;
        return 0;
    }
    // Espera a que responda (desde otro hilo): hasta 3 minutos (la primera vez revisa el equipo y prepara los plugins).
    bool esperar(const std::atomic<bool> & cancelar) {
        if (!propio) return error.empty();
        for (int i = 0; i < 360 && !cancelar.load(); ++i) {
            if (!vivo()) { error = "the engine closed while starting"; return false; }
            if (es_cece(puerto)) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
        error = cancelar.load() ? "cancelado" : "the engine didn't answer in 3 minutes";
        return false;
    }

    // Parada ordenada (guarda el contexto en el disco); si no responde, a la fuerza.
    void parar() {
        if (!propio || pid <= 0) return;
        if (vivo() && !token.empty()) {
            http("POST", puerto, "/api/apagar", nullptr, "X-Cece-Token: " + token + "\r\nContent-Type: application/json", 3000, "{}");
            for (int i = 0; i < 150 && vivo(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (vivo()) {
            kill(-pid, SIGTERM);
            for (int i = 0; i < 50 && vivo(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (vivo()) {
            kill(-pid, SIGKILL);
            waitpid(pid, nullptr, 0);
        }
        pid = -1;
    }
};

// ---------------------------------------------------------------- páginas propias (mientras arranca y si algo falla)
// Los botones van a direcciones «cece:…» que la app intercepta (reiniciar, registro).
inline std::string pagina(const std::string & cuerpo) {
    return "<!doctype html><html><head><meta charset='utf-8'><style>"
           "html,body{margin:0;height:100%;background:#0f1117;color:#e7e9ee;font:15px -apple-system,system-ui,'Segoe UI',Ubuntu,"
           "Cantarell,sans-serif}"
           ".c{height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;gap:18px;padding:24px;box-sizing:border-box}"
           ".logo{width:84px;height:84px;border-radius:22px;background:linear-gradient(135deg,#7c5cff,#2fb5ff);display:flex;"
           "align-items:center;justify-content:center;font:700 46px system-ui,sans-serif;color:#fff;box-shadow:0 10px 40px #7c5cff55}"
           ".g{width:34px;height:34px;border:3px solid #ffffff22;border-top-color:#8f7bff;border-radius:50%;animation:g 1s linear infinite}"
           "@keyframes g{to{transform:rotate(360deg)}}.t{color:#9aa3b2}pre{max-width:900px;max-height:45vh;overflow:auto;background:#171a22;"
           "border:1px solid #2a2f3a;border-radius:10px;padding:12px;font:12px ui-monospace,Menlo,monospace;white-space:pre-wrap;color:#c9ced8}"
           "a.b{display:inline-block;background:#7c5cff;color:#fff;border-radius:9px;padding:9px 16px;font-weight:600;text-decoration:none;"
           "margin:0 4px}a.s{background:#262b36}</style></head><body><div class='c'>" +
           cuerpo + "</div></body></html>";
}
inline std::string pagina_arranque() {
    return pagina("<div class='logo'>C</div><div class='g'></div><div>Starting the engine…</div>"
                  "<div class='t'>The first time takes a bit longer.</div>");
}
inline std::string pagina_error(const Motor & m) {
    const std::string cola = leer_cola(m.registro);
    return pagina("<div class='logo'>C</div><h2 style='margin:0'>The engine didn't start</h2><div class='t'>" + html_seguro(m.error) +
                  "</div>" + (cola.empty() ? "" : "<pre>" + html_seguro(cola) + "</pre>") +
                  "<div><a class='b' href='cece:reiniciar'>Try again</a><a class='b s' href='cece:registro'>See the log</a></div>");
}

// ---------------------------------------------------------------- una sola app abierta
// Un candado en <datos>/app/app.lock.  La primera escucha en <datos>/app/app.sock: si se abre otra, le avisa (y la
// primera trae su ventana delante) y la segunda se cierra.
struct UnaSola {
    int candado = -1, escucha = -1;
    std::string sock;
    std::thread hilo;
    std::atomic<bool> fin{false};

    // false: ya hay otra (y se le ha avisado).
    bool tomar() {
        const std::string d = carpeta_datos() + "/app";
        crear_carpetas(d);
        sock = d + "/app.sock";
        candado = open((d + "/app.lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (candado >= 0 && flock(candado, LOCK_EX | LOCK_NB) != 0) {
            avisar();
            return false;
        }
        return true;
    }
    void avisar() const {
        const int s = socket(AF_UNIX, SOCK_STREAM, 0);
        if (s < 0) return;
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::strncpy(a.sun_path, sock.c_str(), sizeof a.sun_path - 1);
        if (connect(s, (sockaddr *) &a, sizeof a) == 0) {
            const char m[] = "mostrar\n";
            ssize_t r = write(s, m, sizeof m - 1);
            (void) r;
        }
        close(s);
    }
    // `mostrar` se llama desde otro hilo: quien la recibe la pasa a su hilo de la ventana.
    void escuchar(std::function<void()> mostrar) {
        if (sock.size() >= sizeof(sockaddr_un{}.sun_path)) return;  // (ruta demasiado larga: sin aviso)
        unlink(sock.c_str());
        escucha = socket(AF_UNIX, SOCK_STREAM, 0);
        if (escucha < 0) return;
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::strncpy(a.sun_path, sock.c_str(), sizeof a.sun_path - 1);
        if (bind(escucha, (sockaddr *) &a, sizeof a) != 0 || listen(escucha, 4) != 0) { close(escucha); escucha = -1; return; }
        hilo = std::thread([this, mostrar] {
            while (!fin.load()) {
                pollfd p{escucha, POLLIN, 0};
                if (poll(&p, 1, 300) != 1) continue;
                const int c = accept(escucha, nullptr, nullptr);
                if (c < 0) continue;
                char b[16];
                const ssize_t n = read(c, b, sizeof b);
                close(c);
                if (n > 0) mostrar();
            }
        });
    }
    ~UnaSola() {
        fin = true;
        if (hilo.joinable()) hilo.join();
        if (escucha >= 0) { close(escucha); unlink(sock.c_str()); }
        if (candado >= 0) close(candado);
    }
};

// ---------------------------------------------------------------- dónde estaba la ventana (x y ancho alto)
inline std::string archivo_ventana() { return carpeta_datos() + "/app/ventana.txt"; }
inline bool leer_ventana(int & x, int & y, int & w, int & h) {
    std::ifstream f(archivo_ventana());
    return f && (f >> x >> y >> w >> h) && w >= 400 && h >= 300 && w < 20000 && h < 20000;
}
inline void guardar_ventana(int x, int y, int w, int h) {
    crear_carpetas(carpeta_datos() + "/app");
    std::ofstream f(archivo_ventana());
    f << x << ' ' << y << ' ' << w << ' ' << h << '\n';
}

// --puerto N
inline int puerto_de_args(int argc, char ** argv) {
    for (int i = 1; i + 1 < argc; ++i)
        if (std::string(argv[i]) == "--puerto") return std::atoi(argv[i + 1]);
    return 0;
}
// ¿Es de la propia app (el panel)?  Lo demás se abre en el navegador.
inline bool es_del_panel(const std::string & url, int puerto) {
    const std::string a = "http://127.0.0.1:" + std::to_string(puerto), b = "http://localhost:" + std::to_string(puerto);
    return url.rfind(a, 0) == 0 || url.rfind(b, 0) == 0 || url.rfind("about:", 0) == 0 || url.rfind("data:", 0) == 0 ||
           url.rfind("blob:", 0) == 0;
}

}  // namespace cece_app
