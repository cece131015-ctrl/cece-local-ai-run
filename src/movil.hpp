// movil.hpp - 📱 Cece en el móvil: un Android 8 o más (o cualquier móvil con navegador) se conecta por la Wi-Fi de casa
// a la app del PC.  Desde el móvil: chatear, mandar tareas a la IA (el agente que controla el PC), abrir apps del PC,
// instalar modelos, una consola (cmd o PowerShell 5.1 en Windows; bash en Linux y macOS) y una biblioteca para
// películas, series, música, vídeos, fotos y documentos (verlos, oírlos, subirlos desde el móvil).
//
// Nada que instalar en el móvil: es una página web (se puede añadir a la pantalla de inicio).  Idea de homedroid
// (github.com/sudiptacmd/homedroid, que convierte un móvil en servidor), pero al revés y hecho aquí: el servidor es el
// PC y el móvil, el mando.
//
// Seguridad: escucha en la red local (puerto 8090), pero nada funciona sin vincular el móvil antes con el código de 6
// cifras (o el QR) que enseña el panel del PC; el código cambia cada 10 minutos y tras 5 intentos fallidos.  Cada móvil
// vinculado tiene su llave (una cookie solo para esta web) y se puede quitar desde el panel.  Lo de la IA pasa por la
// API del panel (127.0.0.1) con su token: el móvil no llega a nada más.
#pragma once

#include "agentes.hpp"
#include "equipo.hpp"
#include "panel_web.hpp"
#include "util.hpp"

#include "qrcodegen.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#  include <arpa/inet.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
#endif

namespace cece {
namespace movil {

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
        if (codigo_.empty() || std::chrono::steady_clock::now() > hasta_) renovar_();
        if (codigo.size() != codigo_.size() || !igual(codigo, codigo_)) {
            if (++fallos_ >= 5) renovar_();
            err = "código incorrecto (míralo en el panel de Cece del PC: 📱 Móvil)";
            return false;
        }
        Dispositivo d;
        d.id = id_aleatorio("", 8);
        d.nombre = cortar(recortar(nombre).empty() ? std::string("Móvil") : recortar(nombre), 60);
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
        for (const char * x : {"uninstall", "desinstal", "readme", "léame", "leame", "help", "ayuda", "license", "licencia", "website", "sitio web"})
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

// ------------------------------------------------------------------ la biblioteca

inline const std::vector<std::string> & secciones() {
    static const std::vector<std::string> s = {"peliculas", "series", "musica", "videos", "fotos", "documentos"};
    return s;
}

inline std::string tipo_de(const fs::path & p) {
    const std::string e = minus(ruta_txt(p.extension()));
    for (const char * x : {".mp4", ".mkv", ".webm", ".mov", ".avi", ".m4v", ".mpg", ".mpeg", ".3gp", ".ts"})
        if (e == x) return "video";
    for (const char * x : {".mp3", ".m4a", ".aac", ".flac", ".wav", ".ogg", ".opus", ".wma"})
        if (e == x) return "audio";
    for (const char * x : {".jpg", ".jpeg", ".png", ".gif", ".webp", ".bmp", ".heic", ".avif"})
        if (e == x) return "foto";
    return "archivo";
}

inline std::string mime_de(const fs::path & p) {
    static const std::pair<const char *, const char *> t[] = {
        {".mp4", "video/mp4"},      {".m4v", "video/mp4"},        {".webm", "video/webm"},       {".mkv", "video/x-matroska"},
        {".mov", "video/quicktime"}, {".avi", "video/x-msvideo"}, {".mp3", "audio/mpeg"},        {".m4a", "audio/mp4"},
        {".aac", "audio/aac"},      {".flac", "audio/flac"},      {".wav", "audio/wav"},         {".ogg", "audio/ogg"},
        {".opus", "audio/ogg"},     {".jpg", "image/jpeg"},       {".jpeg", "image/jpeg"},       {".png", "image/png"},
        {".gif", "image/gif"},      {".webp", "image/webp"},      {".bmp", "image/bmp"},         {".avif", "image/avif"},
        {".pdf", "application/pdf"}, {".txt", "text/plain; charset=utf-8"}, {".srt", "text/plain; charset=utf-8"},
        {".vtt", "text/vtt"}};
    const std::string e = minus(ruta_txt(p.extension()));
    for (const auto & [x, m] : t)
        if (e == x) return m;
    return "application/octet-stream";
}

// La ruta pedida (relativa a la biblioteca) si queda dentro de ella; vacía si no (nada de «..» ni rutas absolutas).
inline fs::path dentro(const fs::path & raiz, const std::string & rel) {
    fs::path r = ruta(rel);
    if (r.is_absolute() || r.has_root_name() || r.has_root_directory()) return {};
    for (const auto & parte : r)
        if (parte == ".." || parte == ".") return {};
    std::error_code ec;
    const fs::path a = fs::weakly_canonical(raiz / r, ec), b = fs::weakly_canonical(raiz, ec);
    const std::string sa = ruta_txt(a), sb = ruta_txt(b);
    if (sa.size() < sb.size() || sa.compare(0, sb.size(), sb) != 0) return {};
    return raiz / r;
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
    };

    bool arrancar(const Opciones & o, std::string & err) {
        o_ = o;
        vinculos_.cargar();
        std::error_code ec;
        for (const auto & s : secciones()) fs::create_directories(o_.biblioteca / s, ec);
        rutas();
        srv_.set_read_timeout(3600, 0);
        srv_.set_write_timeout(3600, 0);
        srv_.set_payload_max_length((size_t) 1 << 40);  // (subir películas)
        if (!srv_.bind_to_port("0.0.0.0", o_.puerto)) {
            err = "no puedo escuchar en el puerto " + std::to_string(o_.puerto) + " (¿ya está en uso?)";
            return false;
        }
        hilo_ = std::thread([this] { srv_.listen_after_bind(); });
        return true;
    }
    void parar() {
        srv_.stop();
        if (hilo_.joinable()) hilo_.join();
    }
    ~ServidorMovil() { parar(); }

    Vinculos & vinculos() { return vinculos_; }
    std::string url() const {
        const std::string ip = ip_lan();
        return "http://" + (ip.empty() ? std::string("127.0.0.1") : ip) + ":" + std::to_string(o_.puerto) + "/movil";
    }
    // Lo que enseña el panel del PC: la dirección, el código, su QR y los móviles vinculados.
    json estado() {
        const std::string c = vinculos_.codigo(), u = url();
        return {{"activo", true},        {"url", u},          {"codigo", c},          {"qr", qr_svg(u + "#c=" + c)},
                {"red", !ip_lan().empty()}, {"puerto", o_.puerto}, {"biblioteca", ruta_txt(o_.biblioteca)}, {"dispositivos", vinculos_.lista()}};
    }

  private:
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
                            : q.method == "POST" ? c.Post(destino, h, q.body, "application/json")
                                                 : c.Delete(destino, h);
        if (!x) return mal(r, 502, "el servidor de Cece no responde");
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
            if (!fs::is_directory(n, ec)) return {{"salida", "No existe la carpeta " + ruta_txt(n)}, {"codigo", 1}, {"carpeta", ruta_txt(dir)}};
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
                               q.path == "/movil/icono.svg" || q.path == "/movil/vincular";
            if (!libre) {
                std::string quien;
                if (!vinculos_.valido(token_de(q), &quien)) {
                    mal(r, 401, "este móvil no está vinculado");
                    return httplib::Server::HandlerResponse::Handled;
                }
            }
            const bool subir = q.path == "/api/movil/biblioteca/subir";
            if (q.method == "POST" && !subir && !contiene(minus(q.get_header_value("Content-Type")), "json")) {
                mal(r, 415, "Content-Type tiene que ser application/json");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        srv_.Get("/", [](const httplib::Request &, httplib::Response & r) { r.set_redirect("/movil"); });
        auto pagina = [](const httplib::Request &, httplib::Response & r) {
            const std::string h = archivo_panel("movil.html");
            r.set_header("Cache-Control", "no-store");
            r.set_content(h.empty() ? "<!doctype html><p>Falta movil.html" : h, "text/html; charset=utf-8");
        };
        srv_.Get("/movil", pagina);
        srv_.Get("/movil/", pagina);
        srv_.Get("/movil/manifest.json", [](const httplib::Request &, httplib::Response & r) {
            r.set_content(json({{"name", "Cece"}, {"short_name", "Cece"}, {"start_url", "/movil"}, {"display", "standalone"},
                                {"background_color", "#0f1115"}, {"theme_color", "#0f1115"},
                                {"icons", json::array({{{"src", "/movil/icono.svg"}, {"sizes", "any"}, {"type", "image/svg+xml"}}})}})
                              .dump(),
                          "application/manifest+json");
        });
        srv_.Get("/movil/icono.svg", [](const httplib::Request &, httplib::Response & r) {
            r.set_content("<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 96 96'><rect width='96' height='96' rx='22' fill='#5b8cff'/>"
                          "<text x='48' y='64' font-size='48' text-anchor='middle' fill='#fff' font-family='sans-serif'>C</text></svg>",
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
        srv_.Delete(R"(/api/chats/([A-Za-z0-9._-]{1,120}))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Get(R"(/api/captura/([A-Za-z0-9_\-]+\.(png|jpg|gif|bmp|webp)))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        for (const char * p : {"/api/chat", "/api/descargas", "/api/modelos/cargar", "/api/modelos/defecto", "/api/respuesta", "/api/permiso"})
            srv_.Post(p, [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });

        // 📱 Lo propio del móvil.
        srv_.Get("/api/movil/yo", [this](const httplib::Request & q, httplib::Response & r) {
            std::string quien;
            vinculos_.valido(token_de(q), &quien);
            responder(r, {{"movil", quien}, {"equipo", nombre_equipo()}, {"version", o_.version},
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
            const json j = json::parse(q.body, nullptr, false);
            const std::string que = j.is_object() ? j.value("abrir", "") : "";
            if (recortar(que).empty()) return mal(r, 400, "falta qué abrir");
            bool vale = que.find("://") != std::string::npos;  // (una web: sí; una app: solo de la lista)
            if (!vale)
                for (const auto & x : apps())
                    if (x.abrir == que) { vale = true; break; }
            if (!vale) return mal(r, 404, "esa app no está en la lista");
            std::string err;
            if (!equipo::abrir(que, err)) return mal(r, 500, err);
            responder(r, {{"ok", true}});
        });
        srv_.Post("/api/movil/consola", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            if (!j.is_object() || recortar(j.value("orden", "")).empty()) return mal(r, 400, "falta la orden");
            responder(r, consola(token_de(q), j.value("orden", ""), j.value("shell", "powershell")));
        });
        // 🎞 La biblioteca.
        srv_.Get("/api/movil/biblioteca", [this](const httplib::Request & q, httplib::Response & r) {
            const std::string rel = q.get_param_value("ruta");
            const fs::path d = rel.empty() ? o_.biblioteca : dentro(o_.biblioteca, rel);
            std::error_code ec;
            if (d.empty() || !fs::is_directory(d, ec)) return mal(r, 404, "no existe esa carpeta");
            responder(r, {{"ruta", rel}, {"cosas", listar(d, rel)}});
        });
        srv_.Get("/movil/archivo", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (f.empty() || !fs::is_regular_file(f, ec)) return mal(r, 404, "no existe");
            if (q.has_param("descargar"))
                r.set_header("Content-Disposition", "attachment; filename*=UTF-8''" + httplib::encode_uri_component(ruta_txt(f.filename())));
            r.set_file_content(ruta_txt(f), mime_de(f));  // (con Range: se puede saltar en los vídeos)
        });
        srv_.Post("/api/movil/biblioteca/carpeta", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const fs::path d = j.is_object() ? dentro(o_.biblioteca, j.value("ruta", "")) : fs::path();
            std::error_code ec;
            if (!d.empty()) fs::create_directories(d, ec);
            if (d.empty() || !fs::is_directory(d, ec)) return mal(r, 400, "no pude crear esa carpeta");
            responder(r, {{"ok", true}});
        });
        srv_.Post("/api/movil/biblioteca/borrar", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const std::string rel = j.is_object() ? j.value("ruta", "") : "";
            const fs::path p = dentro(o_.biblioteca, rel);
            std::error_code ec;
            if (p.empty() || rel.empty() || !fs::exists(p, ec)) return mal(r, 404, "no existe");
            for (const auto & s : secciones())
                if (rel == s) return mal(r, 400, "las carpetas de la biblioteca no se borran");
            // (a la papelera de la biblioteca, por si acaso)
            const fs::path pap = o_.biblioteca / ".papelera" / (ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4));
            fs::create_directories(pap, ec);
            fs::rename(p, pap / p.filename(), ec);
            if (ec) return mal(r, 500, "no pude borrarlo: " + ec.message());
            responder(r, {{"ok", true}});
        });
        // Subir desde el móvil (multipart, a trozos al disco: sirve para películas enteras).
        srv_.Post("/api/movil/biblioteca/subir", [this](const httplib::Request & q, httplib::Response & r, const httplib::ContentReader & leer) {
            const fs::path d = q.get_param_value("ruta").empty() ? o_.biblioteca : dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (d.empty() || !fs::is_directory(d, ec)) return mal(r, 404, "no existe esa carpeta");
            if (!q.is_multipart_form_data()) return mal(r, 400, "se sube con multipart/form-data");
            std::ofstream f;
            fs::path actual;
            std::vector<std::string> subidos;
            bool ok = true;
            leer(
                [&](const httplib::FormData & fd) {
                    if (f.is_open()) f.close();
                    std::string n = ruta_txt(ruta(fd.filename).filename());
                    if (n.empty() || n == "." || n == ".." || n[0] == '.') { ok = false; return false; }
                    actual = d / ruta(n);
                    for (int i = 2; fs::exists(actual, ec) && i < 1000; ++i)
                        actual = d / ruta(ruta_txt(ruta(n).stem()) + " (" + std::to_string(i) + ")" + ruta_txt(ruta(n).extension()));
                    f.open(actual, std::ios::binary);
                    if (!f) { ok = false; return false; }
                    subidos.push_back(ruta_txt(actual.filename()));
                    return true;
                },
                [&](const char * datos, size_t n) {
                    f.write(datos, (std::streamsize) n);
                    return (bool) f;
                });
            if (f.is_open()) f.close();
            if (!ok) {
                if (!actual.empty()) fs::remove(actual, ec);
                return mal(r, 400, "no pude guardar el archivo");
            }
            responder(r, {{"ok", true}, {"subidos", subidos}});
        });
    }

    Opciones o_;
    httplib::Server srv_;
    std::thread hilo_;
    Vinculos vinculos_;
    std::mutex mu_carpetas_;
    std::map<std::string, fs::path> carpetas_;  // la carpeta de la consola de cada móvil
};

}  // namespace movil
}  // namespace cece
