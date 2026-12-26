// movil.hpp - 📱 Cece en el móvil: un Android 8 o más (o cualquier móvil con navegador) se conecta por la Wi-Fi de casa
// a la app del PC.  Desde el móvil: chatear, mandar tareas a la IA (el agente que controla el PC), abrir apps del PC,
// instalar modelos, una consola (cmd o PowerShell 5.1 en Windows; bash en Linux y macOS) y una biblioteca para
// películas, series, música, vídeos, fotos y documentos (verlos, oírlos, subirlos desde el móvil).
//
// No hace falta instalar nada en el móvil: es una página web.  Y hay una app de Android, que se instala desde aquí (/app).
// Idea de homedroid (github.com/sudiptacmd/homedroid, que convierte un móvil en servidor), pero al revés y hecho aquí: el
// servidor es el PC y el móvil, el mando.
//
// Seguridad: escucha en la red local (puerto 8090), pero nada funciona sin vincular el móvil antes con el código de 6
// cifras (o el QR) que enseña el panel del PC; el código cambia cada 10 minutos y tras 5 intentos fallidos.  Cada móvil
// vinculado tiene su llave (una cookie solo para esta web) y se puede quitar desde el panel.  Lo de la IA pasa por la
// API del panel (127.0.0.1) con su token: el móvil no llega a nada más.
#pragma once

#include "agentes.hpp"
#include "app_movil.hpp"
#include "claves_api.hpp"
#include "equipo.hpp"
#include "medios.hpp"
#include "panel_web.hpp"
#include "util.hpp"

#include "qrcodegen.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#  include <shellapi.h>
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netinet/in.h>
#  include <signal.h>
#  include <spawn.h>
#  include <sys/socket.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

namespace cece {
namespace movil {

// 🛡️ Si en Windows Cece corre como administrador, lo que llegue del móvil no puede controlar el PC (consola, apps, agentes):
// sería control de administrador por la Wi-Fi.  La biblioteca y el chat siguen.  CECE_MOVIL_ADMIN=1 lo permite.
inline bool sin_control() {
#if defined(_WIN32)
    static const bool si = es_administrador() && entorno("CECE_MOVIL_ADMIN") != "1";
    return si;
#else
    return false;
#endif
}
// 🌍 By the tunnel to the Internet (the door marks it), the same: nothing that controls the PC, unless it was turned on there.
inline bool sin_control(const httplib::Request & q) { return sin_control() || !q.get_header_value("X-Cece-Fuera").empty(); }
inline const char * const kSinControl = "off while Cece runs as administrator on the PC: open Cece normally to use it from the phone";

inline const char * sin_control_por(const httplib::Request & q) {
    return sin_control() ? kSinControl : "off from the Internet: turn it on in the PC, when opening the tunnel";
}

using json = nlohmann::json;

inline fs::path carpeta() { return carpeta_usuario() / "movil"; }

// ------------------------------------------------------------------ la red

// La IP de este equipo en la red de casa (la de la ruta por defecto; no se manda nada).  "" si no hay red.
inline std::string ip_lan() {
    std::string ip;
#if defined(_WIN32)
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s == INVALID_SOCKET) return "";
#else
    int s = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return "";
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(53);
    inet_pton(AF_INET, "8.8.8.8", &a.sin_addr);
    if (::connect(s, (sockaddr *) &a, sizeof a) == 0) {
        sockaddr_in yo{};
        socklen_t n = sizeof yo;
        char b[64] = {0};
        if (::getsockname(s, (sockaddr *) &yo, &n) == 0 && inet_ntop(AF_INET, &yo.sin_addr, b, sizeof b)) ip = b;
    }
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
    if (ip == "0.0.0.0") ip.clear();
    return ip;
}

inline std::string nombre_equipo() {
#if defined(_WIN32)
    wchar_t b[256];
    DWORD n = 256;
    if (GetComputerNameW(b, &n)) return utf8_de(std::wstring(b, n));
    return "PC";
#else
    char b[256] = {0};
    return gethostname(b, sizeof b - 1) == 0 && b[0] ? std::string(b) : std::string("PC");
#endif
}

// ------------------------------------------------------------------ el QR

// El QR de un texto en SVG (para el panel del PC).
inline std::string qr_svg(const std::string & texto) {
    const auto q = qrcodegen::QrCode::encodeText(texto.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    const int n = q.getSize(), b = 2;
    std::string d;
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            if (q.getModule(x, y)) d += "M" + std::to_string(x + b) + "," + std::to_string(y + b) + "h1v1h-1z";
    const std::string t = std::to_string(n + 2 * b);
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + t + " " + t + "\" shape-rendering=\"crispEdges\">"
           "<rect width=\"100%\" height=\"100%\" fill=\"#fff\"/><path d=\"" + d + "\" fill=\"#000\"/></svg>";
}

// El QR en la terminal (con medios bloques: dos filas por línea).
inline std::string qr_terminal(const std::string & texto) {
    const auto q = qrcodegen::QrCode::encodeText(texto.c_str(), qrcodegen::QrCode::Ecc::LOW);
    const int n = q.getSize(), b = 2;
    auto negro = [&](int x, int y) { return x >= 0 && y >= 0 && x < n && y < n && q.getModule(x, y); };
    std::string r;
    for (int y = -b; y < n + b; y += 2) {
        r += "   ";
        for (int x = -b; x < n + b; ++x) {
            const bool a = negro(x, y), c = negro(x, y + 1);
            r += !a && !c ? "█" : !a && c ? "▀" : a && !c ? "▄" : " ";  // (fondo blanco, módulos negros)
        }
        r += "\n";
    }
    return r;
}

// ------------------------------------------------------------------ los móviles vinculados

struct Dispositivo {
    std::string id, nombre, token, creado, visto;
};

class Vinculos {
  public:
    void cargar() {
        std::lock_guard<std::mutex> l(mu_);
        lista_.clear();
        std::string t;
        if (!leer_archivo(carpeta() / "dispositivos.json", t)) return;
        const json j = json::parse(t, nullptr, false);
        if (!j.is_array()) return;
        for (const auto & d : j)
            if (d.is_object() && d.value("token", "").size() >= 32)
                lista_.push_back({d.value("id", ""), d.value("nombre", ""), d.value("token", ""), d.value("creado", ""), d.value("visto", "")});
    }
    // El código para vincular (6 cifras): cambia cada 10 minutos y tras 5 intentos fallidos.
    std::string codigo() {
        std::lock_guard<std::mutex> l(mu_);
        if (codigo_.empty() || std::chrono::steady_clock::now() > hasta_) renovar_();
        return codigo_;
    }
    std::string renovar() {
        std::lock_guard<std::mutex> l(mu_);
        renovar_();
        return codigo_;
    }
    bool vincular(const std::string & codigo, const std::string & nombre, std::string & token, std::string & err) {
        std::lock_guard<std::mutex> l(mu_);
        const auto t = std::chrono::steady_clock::now();
        // 5 wrong codes → a new code and a pause that doubles each time (1 min, 2, 4 … up to 1 h), so nobody can
        // try the million codes one after another.
        if (t < pausa_hasta_) {
            err = "too many wrong codes: wait a moment and try again";
            return false;
        }
        if (codigo_.empty() || t > hasta_) renovar_();
        if (codigo.size() != codigo_.size() || !igual(codigo, codigo_)) {
            if (++fallos_ >= 5) {
                pausa_ = std::min<int>(pausa_ ? pausa_ * 2 : 1, 60);
                pausa_hasta_ = t + std::chrono::minutes(pausa_);
                renovar_();
            }
            err = "wrong code (see it in Cece on the PC: 📱 Phone)";
            return false;
        }
        pausa_ = 0;
        Dispositivo d;
        d.id = id_aleatorio("", 8);
        d.nombre = cortar(recortar(nombre).empty() ? std::string("Phone") : recortar(nombre), 60);
        d.token = id_aleatorio("", 48);
        d.creado = d.visto = ahora();
        lista_.push_back(d);
        renovar_();  // (un código sirve una vez)
        guardar_();
        token = d.token;
        return true;
    }
    bool valido(const std::string & token, std::string * nombre = nullptr) {
        if (token.size() < 32) return false;
        std::lock_guard<std::mutex> l(mu_);
        for (auto & d : lista_)
            if (igual(d.token, token)) {
                if (nombre) *nombre = d.nombre;
                const std::string h = ahora();
                if (h.substr(0, 16) != d.visto.substr(0, 16)) {  // (se apunta como mucho una vez por minuto)
                    d.visto = h;
                    guardar_();
                }
                return true;
            }
        return false;
    }
    // Para cada móvil vinculado, algo que solo sabe calcular quien tiene su llave.
    json pruebas(const std::string & reto) {
        std::lock_guard<std::mutex> l(mu_);
        json a = json::array();
        for (const auto & d : lista_) a.push_back(sha256_hex("cece-movil|" + reto + "|" + d.token));
        return a;
    }
    bool quitar(const std::string & id_o_token) {
        std::lock_guard<std::mutex> l(mu_);
        const size_t antes = lista_.size();
        lista_.erase(std::remove_if(lista_.begin(), lista_.end(), [&](const Dispositivo & d) { return d.id == id_o_token || d.token == id_o_token; }),
                     lista_.end());
        if (lista_.size() == antes) return false;
        guardar_();
        return true;
    }
    json lista() {
        std::lock_guard<std::mutex> l(mu_);
        json a = json::array();
        for (const auto & d : lista_) a.push_back({{"id", d.id}, {"nombre", d.nombre}, {"creado", d.creado}, {"visto", d.visto}});
        return a;
    }

  private:
    static bool igual(const std::string & a, const std::string & b) {  // (sin cortar en el primer carácter distinto)
        if (a.size() != b.size()) return false;
        unsigned char d = 0;
        for (size_t i = 0; i < a.size(); ++i) d |= (unsigned char) (a[i] ^ b[i]);
        return d == 0;
    }
    void renovar_() {
        std::random_device rd;
        codigo_ = fmt("%06u", (unsigned) (rd() % 1000000u));
        hasta_ = std::chrono::steady_clock::now() + std::chrono::minutes(10);
        fallos_ = 0;
    }
    void guardar_() {
        json a = json::array();
        for (const auto & d : lista_) a.push_back({{"id", d.id}, {"nombre", d.nombre}, {"token", d.token}, {"creado", d.creado}, {"visto", d.visto}});
        std::error_code ec;
        fs::create_directories(carpeta(), ec);
        const fs::path f = carpeta() / "dispositivos.json";
        escribir_archivo(f, a.dump(2));
        fs::permissions(f, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, ec);
    }
    std::mutex mu_;
    std::vector<Dispositivo> lista_;
    std::string codigo_;
    std::chrono::steady_clock::time_point hasta_{};
    int fallos_ = 0;
    int pausa_ = 0;                                    // minutes of the current pause
    std::chrono::steady_clock::time_point pausa_hasta_{};
};

// ------------------------------------------------------------------ las apps del PC

struct App {
    std::string nombre, abrir;  // abrir: lo que se pasa a equipo::abrir (un acceso directo, una .app o un id de .desktop)
};

inline std::vector<App> apps() {
    std::vector<App> v;
    std::error_code ec;
    auto ignorar = [](const std::string & n) {
        const std::string m = minus(n);
        for (const char * x : {"uninstall", "desinstal", "readme", "léame", "leame", "help", "ayuda", "license", "licencia", "website", "website"})
            if (m.find(x) != std::string::npos) return true;
        return false;
    };
#if defined(_WIN32)
    auto var = [](const wchar_t * k) {
        const wchar_t * w = _wgetenv(k);
        return w ? fs::path(w) : fs::path();
    };
    for (const fs::path & base : {var(L"ProgramData"), var(L"APPDATA")}) {
        if (base.empty()) continue;
        const fs::path dir = base / "Microsoft" / "Windows" / "Start Menu" / "Programs";
        if (!fs::is_directory(dir, ec)) continue;
        for (auto it = fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied, ec); it != fs::recursive_directory_iterator();
             it.increment(ec)) {
            if (ec) break;
            if (minus(ruta_txt(it->path().extension())) != ".lnk") continue;
            const std::string n = ruta_txt(it->path().stem());
            if (!ignorar(n)) v.push_back({n, ruta_txt(it->path())});
        }
    }
#elif defined(__APPLE__)
    const char * casa = std::getenv("HOME");
    for (const fs::path & dir : {fs::path("/Applications"), fs::path("/System/Applications"), fs::path(casa ? casa : "/") / "Applications"}) {
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto & e : fs::directory_iterator(dir, ec))
            if (e.path().extension() == ".app") v.push_back({ruta_txt(e.path().stem()), ruta_txt(e.path())});
    }
#else
    const char * casa = std::getenv("HOME");
    for (const fs::path & dir : {fs::path("/usr/share/applications"), fs::path("/usr/local/share/applications"),
                                 fs::path("/var/lib/flatpak/exports/share/applications"), fs::path(casa ? casa : "/") / ".local/share/applications"}) {
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto & e : fs::directory_iterator(dir, ec)) {
            if (e.path().extension() != ".desktop") continue;
            std::string t;
            if (!leer_archivo(e.path(), t)) continue;
            std::string nombre;
            bool oculta = false, en_entrada = false;
            std::istringstream in(t);
            std::string l;
            while (std::getline(in, l)) {
                l = recortar(l);
                if (!l.empty() && l[0] == '[') { en_entrada = l == "[Desktop Entry]"; continue; }
                if (!en_entrada) continue;
                if (nombre.empty() && empieza(l, "Name=")) nombre = l.substr(5);
                if (l == "NoDisplay=true" || l == "Hidden=true" || l == "Type=Link") oculta = true;
            }
            if (!oculta && !nombre.empty() && !ignorar(nombre)) v.push_back({nombre, ruta_txt(e.path().stem())});
        }
    }
#endif
    std::sort(v.begin(), v.end(), [](const App & a, const App & b) { return minus(a.nombre) < minus(b.nombre); });
    v.erase(std::unique(v.begin(), v.end(), [](const App & a, const App & b) { return minus(a.nombre) == minus(b.nombre); }), v.end());
    return v;
}

// ------------------------------------------------------------------ el firewall de Windows

inline constexpr const char * kReglaFirewall = "Cece (phone over Wi-Fi)";

// ¿Cómo está la red?  (Windows: nombre, si es pública y si el firewall deja pasar al móvil.)
struct Red {
    std::string nombre;
    bool publica = false, regla = true, sabido = false;
};

inline Red mirar_red() {
    Red r;
#if defined(_WIN32)
    std::string o;
    const std::string ps = "[Console]::OutputEncoding=[Text.Encoding]::UTF8; $p = Get-NetConnectionProfile | Select-Object -First 1; "
                           "$r = Get-NetFirewallRule -DisplayName '" + std::string(kReglaFirewall) + "' -ErrorAction SilentlyContinue | "
                           "Where-Object { $_.Enabled -eq 'True' }; Write-Output ('RED|' + $p.Name + '|' + $p.NetworkCategory + '|' + [bool]$r)";
    if (correr_con_tiempo({"powershell", "-NoProfile", "-Command", ps}, fs::temp_directory_path(), 30, o, 20000) == 0) {
        const size_t i = o.find("RED|");
        if (i != std::string::npos) {
            std::vector<std::string> c;
            std::string x;
            std::istringstream in(recortar(o.substr(i + 4)));
            while (std::getline(in, x, '|')) c.push_back(recortar(x));
            if (c.size() >= 3) {
                r.nombre = c[0];
                r.publica = minus(c[1]) == "public";
                r.regla = minus(c[2]) == "true";
                r.sabido = true;
            }
        }
    }
#endif
    return r;
}

// Pone la regla del firewall (Windows: pide permiso de administrador en el PC).  "" si fue bien.
inline std::string permitir_en_firewall(int puerto) {
#if defined(_WIN32)
    wchar_t exe[MAX_PATH * 4];
    const DWORD n = GetModuleFileNameW(nullptr, exe, (DWORD) (sizeof exe / sizeof exe[0]));
    if (n == 0) return "I don't know where the program is";
    const std::wstring nombre = wide_de(kReglaFirewall);
    std::wstring args = L"-NoProfile -Command \"Remove-NetFirewallRule -DisplayName '" + nombre + L"' -ErrorAction SilentlyContinue; "
                        L"New-NetFirewallRule -DisplayName '" + nombre + L"' -Direction Inbound -Action Allow -Protocol TCP -LocalPort " +
                        std::to_wstring(puerto) + L",8095 -Program '" + std::wstring(exe, n) + L"' -Profile Private,Public | Out-Null\"";
    SHELLEXECUTEINFOW e{};
    e.cbSize = sizeof e;
    e.fMask = SEE_MASK_NOCLOSEPROCESS;
    e.lpVerb = L"runas";
    e.lpFile = L"powershell.exe";
    e.lpParameters = args.c_str();
    e.nShow = SW_HIDE;
    if (!ShellExecuteExW(&e)) return GetLastError() == ERROR_CANCELLED ? "you didn't give administrator permission" : "couldn't ask for administrator permission";
    if (e.hProcess) {
        WaitForSingleObject(e.hProcess, 120000);
        DWORD c = 1;
        GetExitCodeProcess(e.hProcess, &c);
        CloseHandle(e.hProcess);
        if (c != 0) return "couldn't add the rule";
    }
    return "";
#else
    (void) puerto;
    return "only needed on Windows";
#endif
}

// ------------------------------------------------------------------ el servidor del móvil

class ServidorMovil {
  public:
    struct Opciones {
        int puerto = 8090;
        int puerto_panel = 8080;     // el servidor de siempre (127.0.0.1)
        std::string token_panel;
        fs::path biblioteca;
        std::string version;
        std::string vida;                   // cambia cada vez que se abre Cece (con esto la página sabe si se cerró)
        std::function<void()> usar = [] {}; // (el móvil está en uso: que el ordenador no se duerma)
    };

    bool arrancar(const Opciones & o, std::string & err) {
        o_ = o;
        vinculos_.cargar();
        medios_.biblioteca = o_.biblioteca;
        medios_.usar = o_.usar;
        medios_.sin_pc = [](const httplib::Request & q) { return sin_control(q) ? sin_control_por(q) : nullptr; };
        std::error_code ec;
        if (!es_almacenamiento_android(o_.biblioteca))
            for (const auto & s : secciones()) fs::create_directories(o_.biblioteca / s, ec);
        rutas();
        srv_.set_read_timeout(3600, 0);
        srv_.set_write_timeout(3600, 0);
        srv_.set_payload_max_length((size_t) 1 << 40);  // (subir películas)
        if (!srv_.bind_to_port("0.0.0.0", o_.puerto)) {
            err = "I can't listen on port " + std::to_string(o_.puerto) + " (is it in use?)";
            return false;
        }
        hilo_ = std::thread([this] { srv_.listen_after_bind(); });
        // (en segundo plano: cómo está la red y el firewall, y qué codificador de vídeo va en este equipo)
        hilo_red_ = std::thread([this] {
            const Red r = mirar_red();
            {
                std::lock_guard<std::mutex> l(mu_red_);
                red_ = r;
            }
            if (hay_ffmpeg()) codificador();
        });
        return true;
    }
    void revisar_red() {
        const Red r = mirar_red();
        std::lock_guard<std::mutex> l(mu_red_);
        red_ = r;
    }
    int puerto() const { return o_.puerto; }
    void parar() {
        srv_.stop();
        if (hilo_.joinable()) hilo_.join();
        if (hilo_red_.joinable()) hilo_red_.join();
    }
    ~ServidorMovil() { parar(); }

    Vinculos & vinculos() { return vinculos_; }
    std::string raiz() const {
        const std::string ip = ip_lan();
        return "http://" + (ip.empty() ? std::string("127.0.0.1") : ip) + ":" + std::to_string(o_.puerto);
    }
    std::string url() const { return raiz() + "/movil"; }
    // Lo que enseña el panel del PC: la dirección, el código, su QR y los móviles vinculados.
    json estado() {
        const std::string c = vinculos_.codigo(), u = url();
        json j = {{"activo", true},        {"url", u},          {"codigo", c},          {"qr", qr_svg(u + "#c=" + c)},
                  {"red", !ip_lan().empty()}, {"puerto", o_.puerto}, {"biblioteca", ruta_txt(o_.biblioteca)}, {"dispositivos", vinculos_.lista()},
                  {"ffmpeg", hay_ffmpeg()}};
        // 📲 La página para instalar la app: su QR lleva también el código, y al abrir la app ya queda vinculada.
        j["app"] = {{"url", raiz() + "/app"}, {"qr", qr_svg(raiz() + "/app#c=" + c)}, {"version", app_->hay().version}};
        app_en_segundo_plano();
        std::lock_guard<std::mutex> l(mu_red_);
        if (red_.sabido) j["windows"] = {{"red", red_.nombre}, {"publica", red_.publica}, {"firewall", red_.regla}};
        return j;
    }

  private:
    // 📲 La app de Android.  (Compartida con el hilo que la baja, que puede acabar después que este servidor.)
    std::shared_ptr<AppAndroid> app_ = std::make_shared<AppAndroid>();
    void app_en_segundo_plano() {
        if (app_->toca()) std::thread([a = app_] { a->al_dia(); }).detach();
    }
    static void responder(httplib::Response & r, const json & j, int estado = 200) {
        r.status = estado;
        r.set_content(j.dump(-1, ' ', false, json::error_handler_t::replace), "application/json; charset=utf-8");
    }
    static void mal(httplib::Response & r, int estado, const std::string & m) { responder(r, {{"error", {{"message", m}}}}, estado); }

    static std::string cookie(const httplib::Request & q, const std::string & nombre) {
        const std::string c = q.get_header_value("Cookie");
        size_t i = 0;
        while (i < c.size()) {
            size_t f = c.find(';', i);
            if (f == std::string::npos) f = c.size();
            std::string par = recortar(c.substr(i, f - i));
            const size_t e = par.find('=');
            if (e != std::string::npos && par.substr(0, e) == nombre) return par.substr(e + 1);
            i = f + 1;
        }
        return "";
    }
    std::string token_de(const httplib::Request & q) const {
        const std::string h = q.get_header_value("X-Cece-Movil");
        return h.empty() ? cookie(q, "cece_movil") : h;
    }

    // Pasa una petición a la API del panel (127.0.0.1) con su token.  /api/chat va en directo (SSE).
    void pasar(const httplib::Request & q, httplib::Response & r) {
        const httplib::Headers h = {{"X-Cece-Token", o_.token_panel}};
        const std::string destino = q.target.empty() ? q.path : q.target;
        if (q.method == "POST" && q.path == "/api/chat") {
            const std::string cuerpo = q.body;
            const int puerto = o_.puerto_panel;
            r.set_header("Cache-Control", "no-cache");
            r.set_chunked_content_provider("text/event-stream", [h, cuerpo, puerto](size_t, httplib::DataSink & sink) {
                httplib::Client c("127.0.0.1", puerto);
                c.set_read_timeout(3600, 0);
                c.Post("/api/chat", h, cuerpo, "application/json", [&](const char * d, size_t n) { return sink.write(d, n); });
                sink.done();
                return true;
            });
            return;
        }
        httplib::Client c("127.0.0.1", o_.puerto_panel);
        c.set_read_timeout(600, 0);
        httplib::Result x = q.method == "GET"    ? c.Get(destino, h)
                            : q.method == "POST" ? c.Post(destino, h, q.body, empieza(q.get_header_value("Content-Type"), "application/octet-stream") ? "application/octet-stream" : "application/json")
                                                 : c.Delete(destino, h);
        if (!x) return mal(r, 502, "Cece's server doesn't answer");
        r.status = x->status;
        r.set_content(x->body, x->get_header_value("Content-Type").empty() ? "application/json" : x->get_header_value("Content-Type"));
    }

    // La consola: una orden en cmd o PowerShell 5.1 (Windows) o bash; «cd» cambia la carpeta de ese móvil.
    json consola(const std::string & quien, const std::string & orden_in, const std::string & shell) {
        std::lock_guard<std::mutex> l(mu_carpetas_);
        fs::path & dir = carpetas_[quien];
        std::error_code ec;
        if (dir.empty() || !fs::is_directory(dir, ec)) {
#if defined(_WIN32)
            const wchar_t * u = _wgetenv(L"USERPROFILE");
            dir = u ? fs::path(u) : fs::current_path(ec);
#else
            const char * u = std::getenv("HOME");
            dir = u ? fs::path(u) : fs::current_path(ec);
#endif
        }
        const std::string orden = recortar(orden_in);
        if (orden == "cd" || empieza(orden, "cd ") || empieza(orden, "cd\\") || empieza(orden, "cd/")) {
            std::string a = recortar(orden.substr(2));
            if (a.size() >= 2 && (a.front() == '"' || a.front() == '\'') && a.back() == a.front()) a = a.substr(1, a.size() - 2);
            if (a.empty()) return {{"salida", ruta_txt(dir)}, {"codigo", 0}, {"carpeta", ruta_txt(dir)}};
            fs::path n = a[0] == '~' ? fs::path(ruta_txt(dir.root_path())) : ruta(a);
            if (a[0] == '~') {
#if defined(_WIN32)
                const wchar_t * u = _wgetenv(L"USERPROFILE");
                n = fs::path(u ? u : L"C:\\") / ruta(a.size() > 2 ? a.substr(2) : "");
#else
                const char * u = std::getenv("HOME");
                n = fs::path(u ? u : "/") / ruta(a.size() > 2 ? a.substr(2) : "");
#endif
            }
            if (n.is_relative()) n = dir / n;
            n = fs::weakly_canonical(n, ec);
            if (!fs::is_directory(n, ec)) return {{"salida", "The folder doesn't exist: " + ruta_txt(n)}, {"codigo", 1}, {"carpeta", ruta_txt(dir)}};
            dir = n;
            return {{"salida", ""}, {"codigo", 0}, {"carpeta", ruta_txt(dir)}};
        }
        std::vector<std::string> args;
#if defined(_WIN32)
        if (minus(shell) == "cmd") args = {"cmd", "/d", "/s", "/c", "chcp 65001>nul & " + orden};
        else args = {"powershell", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                     "[Console]::OutputEncoding=[Text.Encoding]::UTF8; $OutputEncoding=[Text.Encoding]::UTF8; " + orden};
#else
        args = {"bash", "-lc", orden};
#endif
        std::string salida;
        const int rc = correr_con_tiempo(args, dir, 300, salida, 400000);
        return {{"salida", salida}, {"codigo", rc}, {"carpeta", ruta_txt(dir)}};
    }

    json listar(const fs::path & d, const std::string & rel) {
        json a = json::array();
        std::error_code ec;
        for (const auto & e : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
            const std::string n = ruta_txt(e.path().filename());
            if (n.empty() || n[0] == '.') continue;
            const bool carpeta = e.is_directory(ec);
            json x = {{"nombre", n}, {"ruta", rel.empty() ? n : rel + "/" + n}, {"tipo", carpeta ? std::string("carpeta") : tipo_de(e.path())}};
            if (!carpeta) x["bytes"] = (uint64_t) e.file_size(ec);
            a.push_back(x);
        }
        std::sort(a.begin(), a.end(), [](const json & x, const json & y) {
            const bool cx = x["tipo"] == "carpeta", cy = y["tipo"] == "carpeta";
            if (cx != cy) return cx;
            return minus(x["nombre"].get<std::string>()) < minus(y["nombre"].get<std::string>());
        });
        return a;
    }

    void rutas() {
        // Sin vincular solo se llega a la página, su icono y «vincular».  POST con JSON (contra otras webs).
        srv_.set_pre_routing_handler([this](const httplib::Request & q, httplib::Response & r) {
            r.set_header("X-Frame-Options", "DENY");
            r.set_header("Referrer-Policy", "no-referrer");
            const bool libre = q.path == "/" || q.path == "/movil" || q.path == "/movil/" || q.path == "/movil/manifest.json" ||
                               q.path == "/movil/icono.svg" || q.path == "/movil/vincular" || q.path == "/movil/cece.apk" || q.path == "/movil/hola" ||
                               q.path == "/app" || q.path == "/app/" || q.path == "/movil/app.json";
            if (!libre) {
                std::string quien;
                if (!vinculos_.valido(token_de(q), &quien)) {
                    mal(r, 401, "this phone isn't paired");
                    return httplib::Server::HandlerResponse::Handled;
                }
                o_.usar();
                if (!veces_.nueva(q)) {
                    mal(r, 409, "already received");
                    return httplib::Server::HandlerResponse::Handled;
                }
            }
            const bool subir = q.path == "/api/movil/biblioteca/subir" || ((q.path == "/api/adjuntos/subir" || q.path == "/api/voz/escuchar") && q.get_header_value("Content-Type") == "application/octet-stream" && q.get_header_value_u64("Content-Length") <= (32u << 20));
            if (q.method == "POST" && !subir && !contiene(minus(q.get_header_value("Content-Type")), "json")) {
                mal(r, 415, "Content-Type has to be application/json");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        srv_.Get("/", [](const httplib::Request &, httplib::Response & r) { r.set_redirect("/movil"); });
        // 👋 ¿Está Cece?  Y, con «reto», ¿es el ordenador con el que se vinculó este móvil?  Lo prueba sin que nadie enseñe su llave (así
        // la app de Android lo encuentra si el router le cambia la dirección, y no le da la llave a otro que se haga pasar por él).
        srv_.Get("/movil/hola", [this](const httplib::Request & q, httplib::Response & r) {
            json j = {{"cece", true}, {"vida", o_.vida}};
            if (const std::string reto = q.get_param_value("reto"); reto.size() >= 16 && reto.size() <= 128) j["pruebas"] = vinculos_.pruebas(reto);
            r.set_header("Cache-Control", "no-store");
            responder(r, j);
        });
        // La misma página que la del ordenador, con lo propio del móvil al final (panel/movil.html).  Sin la llave del panel: aquí vale la galleta.
        auto pagina = [](const httplib::Request &, httplib::Response & r) {
            std::string h = archivo_panel("index.html");
            const auto cambia = [&](const std::string & a, const std::string & por) { if (const size_t k = h.find(a); k != std::string::npos) h.replace(k, a.size(), por); };
            cambia("<html lang=\"en\"", "<html lang=\"en\" class=\"movil\"");
            cambia("__CECE_TOKEN__", "");
            cambia("<!--CECE-CABEZA-->", "<link rel=\"manifest\" href=\"/movil/manifest.json\">\n<meta name=\"theme-color\" content=\"#000000\">\n<meta name=\"mobile-web-app-capable\" content=\"yes\">\n"
                                         "<meta name=\"apple-mobile-web-app-capable\" content=\"yes\">\n<meta name=\"apple-mobile-web-app-status-bar-style\" content=\"black-translucent\">");
            cambia("width=device-width,initial-scale=1", "width=device-width,initial-scale=1,viewport-fit=cover");
            cambia("width=device-width, initial-scale=1", "width=device-width, initial-scale=1, viewport-fit=cover");
            cambia("<!--CECE-MOVIL-->", archivo_panel("movil.html"));
            r.set_header("Cache-Control", "no-store");
            r.set_content(h.empty() ? "<!doctype html><p>The page is missing" : con_comun(h), "text/html; charset=utf-8");
        };
        srv_.Get("/movil", pagina);
        srv_.Get("/movil/", pagina);
        // 📲 La app de Android, y la página que explica cómo instalarla.  Sin vincular: es solo la app.  (La página no está dentro de
        // /movil para que la abra siempre el navegador, también con la app ya instalada.)
        auto instalar = [this](const httplib::Request &, httplib::Response & r) {
            std::string h = archivo_panel("instalar.html");
            const auto cambia = [&](const std::string & a, const std::string & por) { if (const size_t k = h.find(a); k != std::string::npos) h.replace(k, a.size(), por); };
            cambia("<!--CECE-QR-->", qr_svg(raiz() + "/app"));
            cambia("<!--CECE-DIRECCION-->", raiz() + "/app");
            r.set_header("Cache-Control", "no-store");
            r.set_content(h.empty() ? "<!doctype html><p>The page is missing" : h, "text/html; charset=utf-8");
        };
        srv_.Get("/app", instalar);
        srv_.Get("/app/", instalar);
        srv_.Get("/movil/app.json", [this](const httplib::Request &, httplib::Response & r) {
            const AppAndroid::Hay h = app_->al_dia();
            r.set_header("Cache-Control", "no-store");
            json j = {{"hay", !h.archivo.empty()}, {"version", h.version}, {"bytes", h.bytes}};
            if (h.archivo.empty()) j["motivo"] = "The computer couldn't download the app: check its Internet connection";
            responder(r, j);
        });
        srv_.Get("/movil/cece.apk", [this](const httplib::Request &, httplib::Response & r) {
            AppAndroid::Hay h = app_->hay();
            if (h.archivo.empty()) h = app_->al_dia();
            if (h.archivo.empty()) return mal(r, 404, "the computer couldn't download the Android app: check its Internet connection");
            r.set_header("Content-Disposition", "attachment; filename=\"cece.apk\"");
            r.set_file_content(ruta_txt(h.archivo), "application/vnd.android.package-archive");
        });
        srv_.Get("/movil/manifest.json", [](const httplib::Request &, httplib::Response & r) {
            r.set_content(json({{"name", "Cece"}, {"short_name", "Cece"}, {"start_url", "/movil"}, {"display", "standalone"},
                                {"background_color", "#000000"}, {"theme_color", "#000000"},
                                {"icons", json::array({{{"src", "/movil/icono.svg"}, {"sizes", "any"}, {"type", "image/svg+xml"}}})}})
                              .dump(),
                          "application/manifest+json");
        });
        srv_.Get("/movil/icono.svg", [](const httplib::Request &, httplib::Response & r) {
            // (el gorro de cocinero de Cece, dibujado: igual en todos los móviles)
            r.set_content("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 96 96'><rect width='96' height='96' fill='#000'/>"
                          "<path d='M30 52a13 13 0 0 1-3-25 16 16 0 0 1 30-6 14 14 0 0 1 12 6 13 13 0 0 1-3 25v18H30z' fill='#ededef'/><path d='M30 63h36' stroke='#6b8dff' stroke-width='4'/></svg>",
                          "image/svg+xml");
        });
        srv_.Post("/movil/vincular", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            if (!j.is_object()) return mal(r, 400, "JSON");
            std::string token, err;
            if (!vinculos_.vincular(j.value("codigo", ""), j.value("nombre", ""), token, err)) return mal(r, 403, err);
            r.set_header("Set-Cookie", "cece_movil=" + token + "; Path=/; Max-Age=315360000; HttpOnly; SameSite=Strict");
            responder(r, {{"ok", true}, {"equipo", nombre_equipo()}});
        });

        // 🔁 Lo del panel que también vale en el móvil (pasa por la API del panel).
        for (const char * p : {"/api/estado", "/api/modelos", "/api/cuants", "/api/descargas", "/api/chats", "/api/agentes"})
            srv_.Get(p, [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Get(R"(/api/chats/([A-Za-z0-9._-]{1,120}))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Get(R"(/api/chats/([A-Za-z0-9._-]{1,120})/marcha)", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Post(R"(/api/chats/([A-Za-z0-9._-]{1,120})/parar)", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Post(R"(/api/chats/([A-Za-z0-9._-]{1,120})/decir)", [this](const httplib::Request & q, httplib::Response & r) {
            if (sin_control(q)) return mal(r, 403, sin_control_por(q));  // (podría dar órdenes a un agente)
            pasar(q, r);
        });
        for (const char * p : {"/api/modelos/soltar", "/api/modelos/desinstalar", "/api/modelos/mover", "/api/descargas/parar"})
            srv_.Post(p, [this](const httplib::Request & q, httplib::Response & r) {
                if (sin_control(q)) return mal(r, 403, sin_control_por(q));
                pasar(q, r);
            });
        srv_.Delete(R"(/api/chats/([A-Za-z0-9._-]{1,120}))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Get(R"(/api/captura/([A-Za-z0-9_\-]+\.(png|jpg|gif|bmp|webp)))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        for (const char * p : {"/api/adjuntos/subir", "/api/voz/instalar", "/api/voz/calentar", "/api/voz/escuchar", "/api/voz/decir"})  // 🎬 un vídeo, en trozos; 🎤 la voz
            srv_.Post(p, [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Get("/api/voz", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        for (const char * p : {"/api/carpetas", "/api/espacio"})  // 📁 elegir en qué carpeta trabaja
            srv_.Get(p, [this](const httplib::Request & q, httplib::Response & r) {
                if (sin_control(q)) return mal(r, 403, sin_control_por(q));
                pasar(q, r);
            });
        for (const char * p : {"/api/chat", "/api/descargas", "/api/modelos/cargar", "/api/modelos/defecto", "/api/respuesta", "/api/permiso"})
            srv_.Post(p, [this](const httplib::Request & q, httplib::Response & r) {
                if (sin_control(q) && (q.path == "/api/permiso" || q.path == "/api/chat")) {
                    const json j = json::parse(q.body, nullptr, false);
                    const bool con_agente = !j.is_object() || (j.contains("agente") && !(j["agente"].is_string() && j["agente"].get<std::string>().empty()) && !j["agente"].is_null());
                    const bool con_modo = j.is_object() && j.contains("modo") && j["modo"] != "" && j["modo"] != "chat";  // (con herramientas)
                    if (q.path == "/api/permiso" || con_agente || con_modo || (j.contains("vivo") && j["vivo"] != false)) return mal(r, 403, sin_control_por(q));
                    // (y una conversación que en el PC iba con herramientas, desde aquí sigue sin ellas)
                    json k = j;
                    k["sin_herramientas"] = true;
                    const_cast<httplib::Request &>(q).body = k.dump(-1, ' ', false, json::error_handler_t::replace);
                }
                pasar(q, r);
            });

        // 📱 Lo propio del móvil.
        srv_.Get("/api/movil/yo", [this](const httplib::Request & q, httplib::Response & r) {
            std::string quien;
            vinculos_.valido(token_de(q), &quien);
            app_en_segundo_plano();
            responder(r, {{"movil", quien}, {"equipo", nombre_equipo()}, {"version", o_.version}, {"control", !sin_control(q)}, {"app", app_->hay().version},
#if defined(_WIN32)
                          {"sistema", "windows"}
#elif defined(__APPLE__)
                          {"sistema", "macos"}
#else
                          {"sistema", "linux"}
#endif
                         });
        });
        srv_.Post("/api/movil/salir", [this](const httplib::Request & q, httplib::Response & r) {
            vinculos_.quitar(token_de(q));
            r.set_header("Set-Cookie", "cece_movil=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
            responder(r, {{"ok", true}});
        });
        srv_.Get("/api/movil/apps", [](const httplib::Request &, httplib::Response & r) {
            json a = json::array();
            for (const auto & x : apps()) a.push_back({{"nombre", x.nombre}, {"abrir", x.abrir}});
            responder(r, a);
        });
        srv_.Post("/api/movil/abrir", [](const httplib::Request & q, httplib::Response & r) {
            if (sin_control(q)) return mal(r, 403, sin_control_por(q));
            const json j = json::parse(q.body, nullptr, false);
            const std::string que = j.is_object() ? j.value("abrir", "") : "";
            if (recortar(que).empty()) return mal(r, 400, "missing what to open");
            bool vale = que.find("://") != std::string::npos;  // (una web: sí; una app: solo de la lista)
            if (!vale)
                for (const auto & x : apps())
                    if (x.abrir == que) { vale = true; break; }
            if (!vale) return mal(r, 404, "that app isn't in the list");
            std::string err;
            if (!equipo::abrir(que, err)) return mal(r, 500, err);
            responder(r, {{"ok", true}});
        });
        srv_.Post("/api/movil/consola", [this](const httplib::Request & q, httplib::Response & r) {
            if (sin_control(q)) return mal(r, 403, sin_control_por(q));
            const json j = json::parse(q.body, nullptr, false);
            if (!j.is_object() || recortar(j.value("orden", "")).empty()) return mal(r, 400, "the command is missing");
            responder(r, consola(token_de(q), j.value("orden", ""), j.value("shell", "powershell")));
        });
        // 🎞 La biblioteca y los archivos del ordenador (medios.hpp: también los usa el panel).
        medios_.rutas(srv_);
    }

    Opciones o_;
    httplib::Server srv_;
    std::thread hilo_, hilo_red_;
    std::mutex mu_red_;
    Red red_;
    Medios medios_;
    Veces veces_;
    Vinculos vinculos_;
    std::mutex mu_carpetas_;
    std::map<std::string, fs::path> carpetas_;  // la carpeta de la consola de cada móvil
};

}  // namespace movil
}  // namespace cece
