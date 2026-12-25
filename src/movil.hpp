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

// ------------------------------------------------------------------ la biblioteca

inline const std::vector<std::string> & secciones() {
    static const std::vector<std::string> s = {"peliculas", "series", "musica", "videos", "fotos", "documentos"};
    return s;
}
// 📱 The phone as a server (cece in Termux, like homedroid): the library can be the phone's shared storage, with its own
// folders (Movies, Music, DCIM…).  Then cece's sections aren't created and those folders can't be deleted either.
inline bool es_almacenamiento_android(const fs::path & raiz) {
    std::error_code ec;
    return fs::is_directory(raiz / "DCIM", ec) && fs::is_directory(raiz / "Download", ec);
}
inline const std::vector<std::string> & carpetas_android() {
    static const std::vector<std::string> s = {"Movies", "Music", "DCIM", "Pictures", "Documents", "Download", "Podcasts",
                                               "Audiobooks", "Recordings", "Ringtones", "Alarms", "Notifications", "Android"};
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
    // (inside means the same folder or below it: «/x/bib2» is not inside «/x/bib», even if it starts the same way)
    if (sa.size() > sb.size() && sa[sb.size()] != '/' && sa[sb.size()] != '\\' && !sb.empty() && sb.back() != '/' && sb.back() != '\\')
        return {};
    return raiz / r;
}

// ------------------------------------------------------------------ vídeo como Jellyfin: convertir al vuelo

// Un programa cuya salida se lee a trozos (sin shell: los nombres raros de archivo no se interpretan).  Al cerrarlo se
// corta (con sus hijos).
class Tubo {
  public:
    Tubo() = default;
    Tubo(const Tubo &) = delete;
    Tubo & operator=(const Tubo &) = delete;
    ~Tubo() { cerrar(); }
    bool abrir(const std::vector<std::string> & args) {
#if defined(_WIN32)
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        HANDLE escribe = nullptr;
        if (!CreatePipe(&lee_, &escribe, &sa, 1 << 20)) return false;
        SetHandleInformation(lee_, HANDLE_FLAG_INHERIT, 0);
        std::wstring linea;
        for (const auto & a : args) linea += (linea.empty() ? L"" : L" ") + citar(wide_de(a));
        HANDLE nada = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = escribe;
        si.hStdError = si.hStdInput = nada;
        job_ = CreateJobObjectW(nullptr, nullptr);
        const bool ok = CreateProcessW(nullptr, linea.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi_);
        CloseHandle(escribe);
        if (nada != INVALID_HANDLE_VALUE) CloseHandle(nada);
        if (!ok) { cerrar(); return false; }
        if (job_) AssignProcessToJobObject(job_, pi_.hProcess);
        ResumeThread(pi_.hThread);
        return true;
#else
        int t[2];
        if (pipe(t) != 0) return false;
        posix_spawn_file_actions_t acc;
        posix_spawn_file_actions_init(&acc);
        posix_spawn_file_actions_adddup2(&acc, t[1], 1);
        posix_spawn_file_actions_addclose(&acc, t[0]);
        posix_spawn_file_actions_addopen(&acc, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_addopen(&acc, 2, "/dev/null", O_WRONLY, 0);
        posix_spawnattr_t at;
        posix_spawnattr_init(&at);
        posix_spawnattr_setflags(&at, POSIX_SPAWN_SETPGROUP);
        posix_spawnattr_setpgroup(&at, 0);
        std::vector<char *> av;
        for (const auto & a : args) av.push_back(const_cast<char *>(a.c_str()));
        av.push_back(nullptr);
        const int e = posix_spawnp(&pid_, av[0], &acc, &at, av.data(), environ);
        posix_spawn_file_actions_destroy(&acc);
        posix_spawnattr_destroy(&at);
        close(t[1]);
        if (e != 0) { close(t[0]); pid_ = 0; return false; }
        fd_ = t[0];
        return true;
#endif
    }
    // >0 bytes leídos, 0 se acabó, <0 error.
    long leer(char * b, size_t n) {
#if defined(_WIN32)
        DWORD x = 0;
        if (!lee_) return -1;
        if (!ReadFile(lee_, b, (DWORD) std::min<size_t>(n, 1 << 20), &x, nullptr)) return GetLastError() == ERROR_BROKEN_PIPE ? 0 : -1;
        return (long) x;
#else
        if (fd_ < 0) return -1;
        for (;;) {
            const ssize_t x = ::read(fd_, b, n);
            if (x < 0 && errno == EINTR) continue;
            return (long) x;
        }
#endif
    }
    void cerrar() {
#if defined(_WIN32)
        if (job_) { TerminateJobObject(job_, 1); CloseHandle(job_); job_ = nullptr; }
        else if (pi_.hProcess) TerminateProcess(pi_.hProcess, 1);
        if (pi_.hThread) { CloseHandle(pi_.hThread); pi_.hThread = nullptr; }
        if (pi_.hProcess) { WaitForSingleObject(pi_.hProcess, 3000); CloseHandle(pi_.hProcess); pi_.hProcess = nullptr; }
        if (lee_) { CloseHandle(lee_); lee_ = nullptr; }
#else
        if (pid_ > 0) {
            ::kill(-pid_, SIGKILL);
            int st = 0;
            ::waitpid(pid_, &st, 0);
            pid_ = 0;
        }
        if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
#endif
    }

  private:
#if defined(_WIN32)
    HANDLE lee_ = nullptr, job_ = nullptr;
    PROCESS_INFORMATION pi_{};
#else
    int fd_ = -1;
    pid_t pid_ = 0;
#endif
};

inline bool hay_ffmpeg() { return hay_programa("ffmpeg", fs::current_path()); }

// El codificador H.264 que va en este equipo: el de la gráfica (NVENC en NVIDIA, QSV en Intel, AMF en AMD,
// VideoToolbox en Mac) si de verdad codifica (se prueba una vez), o x264 en la CPU.
struct Codificador {
    std::string nombre, para_ver;  // («h264_nvenc», «NVENC (gráfica NVIDIA)»)
    std::vector<std::string> opciones;
};
inline const Codificador & codificador() {
    static const Codificador c = [] {
        const std::vector<Codificador> lista = {
            {"h264_nvenc", "NVENC (NVIDIA graphics)", {"-preset", "p4", "-rc", "vbr", "-cq", "23"}},
            {"h264_qsv", "Quick Sync (Intel graphics)", {"-preset", "veryfast", "-global_quality", "25"}},
            {"h264_amf", "AMF (AMD graphics)", {"-quality", "speed", "-rc", "cqp", "-qp_i", "23", "-qp_p", "25"}},
            {"h264_videotoolbox", "VideoToolbox (Mac)", {"-b:v", "6M", "-realtime", "1"}},
            {"h264_mediacodec", "MediaCodec (Android)", {"-b:v", "6M"}}};
        std::string enc;
        if (hay_ffmpeg()) correr_con_tiempo({"ffmpeg", "-hide_banner", "-encoders"}, fs::temp_directory_path(), 20, enc, 400000);
        for (const auto & x : lista) {
            if (enc.find(" " + x.nombre + " ") == std::string::npos) continue;
            std::vector<std::string> a = {"ffmpeg", "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "color=c=black:s=640x360:d=0.3", "-c:v", x.nombre};
            a.insert(a.end(), x.opciones.begin(), x.opciones.end());
            a.insert(a.end(), {"-pix_fmt", "yuv420p", "-f", "null", "-"});
            std::string o;
            if (correr_con_tiempo(a, fs::temp_directory_path(), 30, o, 20000) == 0) return x;
        }
        return Codificador{"libx264", "x264 (processor)", {"-preset", "veryfast", "-crf", "23", "-tune", "zerolatency"}};
    }();
    return c;
}

// Lo que se puede ver sin convertir en el navegador del móvil.
inline bool directo(const fs::path & p) {
    const std::string e = minus(ruta_txt(p.extension()));
    return e == ".mp4" || e == ".m4v" || e == ".webm" || e == ".mp3" || e == ".m4a" || e == ".aac" || e == ".ogg" || e == ".opus" || e == ".wav";
}

// SRT → WebVTT (corriendo los tiempos `desde` segundos hacia atrás, para cuando el vídeo empieza más tarde).
inline std::string srt_a_vtt(const std::string & srt, double desde) {
    std::string r = "WEBVTT\n\n", l;
    std::istringstream in(srt);
    auto tiempo = [&](const std::string & t, double & s) {
        int h = 0, m = 0, sg = 0, ms = 0;
        if (std::sscanf(t.c_str(), "%d:%d:%d%*[,.]%d", &h, &m, &sg, &ms) < 3) return false;
        s = h * 3600.0 + m * 60.0 + sg + ms / 1000.0 - desde;
        return true;
    };
    auto fmt_t = [](double s) {
        if (s < 0) s = 0;
        const long ms = std::lround(s * 1000);
        return fmt("%02ld:%02ld:%02ld.%03ld", ms / 3600000, ms / 60000 % 60, ms / 1000 % 60, ms % 1000);
    };
    bool saltar = false;
    while (std::getline(in, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (l.size() >= 3 && (unsigned char) l[0] == 0xEF && (unsigned char) l[1] == 0xBB && (unsigned char) l[2] == 0xBF) l = l.substr(3);
        const size_t f = l.find("-->");
        if (f != std::string::npos) {
            double a = 0, b = 0;
            if (tiempo(recortar(l.substr(0, f)), a) && tiempo(recortar(l.substr(f + 3)), b)) {
                saltar = b <= 0;
                if (!saltar) r += fmt_t(a) + " --> " + fmt_t(b) + "\n";
                continue;
            }
        }
        if (l.empty()) { saltar = false; r += "\n"; continue; }
        if (saltar) continue;
        bool numero = !l.empty();
        for (char c : l) numero = numero && std::isdigit((unsigned char) c);
        if (numero) continue;  // (el número de cada subtítulo)
        r += l + "\n";
    }
    return r;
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
    };

    bool arrancar(const Opciones & o, std::string & err) {
        o_ = o;
        vinculos_.cargar();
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
    std::string url() const {
        const std::string ip = ip_lan();
        return "http://" + (ip.empty() ? std::string("127.0.0.1") : ip) + ":" + std::to_string(o_.puerto) + "/movil";
    }
    // Lo que enseña el panel del PC: la dirección, el código, su QR y los móviles vinculados.
    json estado() {
        const std::string c = vinculos_.codigo(), u = url();
        json j = {{"activo", true},        {"url", u},          {"codigo", c},          {"qr", qr_svg(u + "#c=" + c)},
                  {"red", !ip_lan().empty()}, {"puerto", o_.puerto}, {"biblioteca", ruta_txt(o_.biblioteca)}, {"dispositivos", vinculos_.lista()},
                  {"ffmpeg", hay_ffmpeg()}};
        if (!apk().empty()) j["apk"] = u + "/cece.apk";
        std::lock_guard<std::mutex> l(mu_red_);
        if (red_.sabido) j["windows"] = {{"red", red_.nombre}, {"publica", red_.publica}, {"firewall", red_.regla}};
        return j;
    }

  private:
    // The Android app next to the program (cece.apk), or nothing.
    static fs::path apk() {
        std::error_code ec;
        const fs::path f = carpeta_del_programa() / "cece.apk";
        return fs::is_regular_file(f, ec) && fs::file_size(f, ec) > 10000 ? f : fs::path();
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
                            : q.method == "POST" ? c.Post(destino, h, q.body, q.path == "/api/adjuntos/subir" ? "application/octet-stream" : "application/json")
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
                               q.path == "/movil/icono.svg" || q.path == "/movil/vincular" || q.path == "/movil/cece.apk";
            if (!libre) {
                std::string quien;
                if (!vinculos_.valido(token_de(q), &quien)) {
                    mal(r, 401, "this phone isn't paired");
                    return httplib::Server::HandlerResponse::Handled;
                }
            }
            const bool subir = q.path == "/api/movil/biblioteca/subir" || (q.path == "/api/adjuntos/subir" && q.get_header_value("Content-Type") == "application/octet-stream" && q.get_header_value_u64("Content-Length") <= (32u << 20));
            if (q.method == "POST" && !subir && !contiene(minus(q.get_header_value("Content-Type")), "json")) {
                mal(r, 415, "Content-Type has to be application/json");
                return httplib::Server::HandlerResponse::Handled;
            }
            return httplib::Server::HandlerResponse::Unhandled;
        });
        srv_.Get("/", [](const httplib::Request &, httplib::Response & r) { r.set_redirect("/movil"); });
        auto pagina = [](const httplib::Request &, httplib::Response & r) {
            const std::string h = archivo_panel("movil.html");
            r.set_header("Cache-Control", "no-store");
            r.set_content(h.empty() ? "<!doctype html><p>movil.html is missing" : h, "text/html; charset=utf-8");
        };
        srv_.Get("/movil", pagina);
        srv_.Get("/movil/", pagina);
        // 📲 Cece for Android (the installers download it next to the program): public, it's just the app.
        srv_.Get("/movil/cece.apk", [](const httplib::Request &, httplib::Response & r) {
            const fs::path f = apk();
            if (f.empty()) return mal(r, 404, "the Android app isn't downloaded on this PC yet (update cece)");
            r.set_header("Content-Disposition", "attachment; filename=\"cece.apk\"");
            r.set_file_content(ruta_txt(f), "application/vnd.android.package-archive");
        });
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
        srv_.Get(R"(/api/chats/([A-Za-z0-9._-]{1,120})/marcha)", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Post(R"(/api/chats/([A-Za-z0-9._-]{1,120})/parar)", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Post(R"(/api/chats/([A-Za-z0-9._-]{1,120})/decir)", [this](const httplib::Request & q, httplib::Response & r) {
            if (sin_control(q)) return mal(r, 403, sin_control_por(q));  // (podría dar órdenes a un agente)
            pasar(q, r);
        });
        srv_.Delete(R"(/api/chats/([A-Za-z0-9._-]{1,120}))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Get(R"(/api/captura/([A-Za-z0-9_\-]+\.(png|jpg|gif|bmp|webp)))", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });
        srv_.Post("/api/adjuntos/subir", [this](const httplib::Request & q, httplib::Response & r) { pasar(q, r); });  // 🎬 un vídeo, en trozos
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
        // 🎞 La biblioteca.
        srv_.Get("/api/movil/biblioteca", [this](const httplib::Request & q, httplib::Response & r) {
            const std::string rel = q.get_param_value("ruta");
            const fs::path d = rel.empty() ? o_.biblioteca : dentro(o_.biblioteca, rel);
            std::error_code ec;
            if (d.empty() || !fs::is_directory(d, ec)) return mal(r, 404, "that folder doesn't exist");
            responder(r, {{"ruta", rel}, {"cosas", listar(d, rel)}});
        });
        srv_.Get("/movil/archivo", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (f.empty() || !fs::is_regular_file(f, ec)) return mal(r, 404, "doesn't exist");
            if (q.has_param("descargar"))
                r.set_header("Content-Disposition", "attachment; filename*=UTF-8''" + httplib::encode_uri_component(ruta_txt(f.filename())));
            r.set_file_content(ruta_txt(f), mime_de(f));  // (con Range: se puede saltar en los vídeos)
        });
        srv_.Post("/api/movil/biblioteca/carpeta", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const fs::path d = j.is_object() ? dentro(o_.biblioteca, j.value("ruta", "")) : fs::path();
            std::error_code ec;
            if (!d.empty()) fs::create_directories(d, ec);
            if (d.empty() || !fs::is_directory(d, ec)) return mal(r, 400, "couldn't create that folder");
            responder(r, {{"ok", true}});
        });
        srv_.Post("/api/movil/biblioteca/borrar", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const std::string rel = j.is_object() ? j.value("ruta", "") : "";
            const fs::path p = dentro(o_.biblioteca, rel);
            std::error_code ec;
            if (p.empty() || rel.empty() || !fs::exists(p, ec)) return mal(r, 404, "doesn't exist");
            for (const auto & s : secciones())
                if (rel == s) return mal(r, 400, "the library's own folders can't be deleted");
            if (es_almacenamiento_android(o_.biblioteca))
                for (const auto & s : carpetas_android())
                    if (rel == s) return mal(r, 400, "the phone's own folders can't be deleted");
            // (a la papelera de la biblioteca, por si acaso)
            const fs::path pap = o_.biblioteca / ".papelera" / (ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4));
            fs::create_directories(pap, ec);
            fs::rename(p, pap / p.filename(), ec);
            if (ec) return mal(r, 500, "couldn't delete it: " + ec.message());
            responder(r, {{"ok", true}});
        });
        // 🎬 Como Jellyfin: lo que dura, sus subtítulos, y verlo convertido al vuelo (con la gráfica si se puede).
        srv_.Get("/api/movil/info", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (f.empty() || !fs::is_regular_file(f, ec)) return mal(r, 404, "doesn't exist");
            json j = {{"directo", directo(f)}, {"convertir", hay_ffmpeg()}, {"tipo", tipo_de(f)}, {"subtitulos", json::array()}};
            const std::string rel = q.get_param_value("ruta");
            const std::string carpeta_rel = rel.find('/') == std::string::npos ? std::string() : rel.substr(0, rel.rfind('/') + 1);
            // los .srt / .vtt de al lado («Capítulo 1.srt», «Capítulo 1.es.srt»…)
            const std::string base = minus(ruta_txt(f.stem()));
            for (const auto & e : fs::directory_iterator(f.parent_path(), ec)) {
                const std::string x = minus(ruta_txt(e.path().extension())), n = ruta_txt(e.path().filename());
                if ((x == ".srt" || x == ".vtt") && minus(n).rfind(base, 0) == 0) {
                    std::string etiqueta = ruta_txt(e.path().stem()).substr(std::min(base.size(), ruta_txt(e.path().stem()).size()));
                    while (!etiqueta.empty() && (etiqueta[0] == '.' || etiqueta[0] == ' ' || etiqueta[0] == '-' || etiqueta[0] == '_')) etiqueta.erase(0, 1);
                    j["subtitulos"].push_back({{"nombre", etiqueta.empty() ? std::string("Subtitles") : etiqueta}, {"ruta", carpeta_rel + n}});
                }
            }
            if (hay_ffmpeg() && hay_programa("ffprobe", fs::current_path())) {
                std::string o;
                if (correr_con_tiempo({"ffprobe", "-v", "error", "-show_entries", "format=duration:stream=index,codec_type:stream_tags=language,title", "-of", "json",
                                       ruta_txt(f)},
                                      fs::temp_directory_path(), 30, o, 400000) == 0) {
                    const json p = json::parse(o, nullptr, false);
                    if (p.is_object() && p.contains("format") && p["format"].contains("duration"))
                        j["duracion"] = std::atof(p["format"]["duration"].get<std::string>().c_str());
                    int n = 0;
                    if (p.is_object() && p.contains("streams"))
                        for (const auto & st : p["streams"])
                            if (st.value("codec_type", "") == "subtitle") {
                                std::string nom = "Track " + std::to_string(n + 1);
                                if (st.contains("tags")) {
                                    const std::string t = st["tags"].value("title", ""), lg = st["tags"].value("language", "");
                                    if (!t.empty()) nom = t + (lg.empty() ? "" : " (" + lg + ")");
                                    else if (!lg.empty()) nom = lg;
                                }
                                j["subtitulos"].push_back({{"nombre", nom}, {"ruta", rel}, {"pista", n++}});
                            }
                }
                j["codificador"] = codificador().para_ver;
            }
            responder(r, j);
        });
        srv_.Get("/movil/ver", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (f.empty() || !fs::is_regular_file(f, ec)) return mal(r, 404, "doesn't exist");
            if (!hay_ffmpeg()) return mal(r, 501, "to play this format the PC needs ffmpeg");
            if (convirtiendo_ >= 3) return mal(r, 503, "3 videos are already being converted");
            const double t = std::max(0.0, std::atof(q.get_param_value("t").c_str()));
            const bool audio = tipo_de(f) == "audio";
            std::vector<std::string> a = {"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin"};
            if (t > 0) a.insert(a.end(), {"-ss", fmt("%.3f", t)});
            a.insert(a.end(), {"-i", ruta_txt(f)});
            if (audio) {
                a.insert(a.end(), {"-vn", "-c:a", "aac", "-b:a", "192k", "-ac", "2"});
            } else {
                const Codificador & c = codificador();
                a.insert(a.end(), {"-map", "0:v:0?", "-map", "0:a:0?", "-sn", "-c:v", c.nombre});
                a.insert(a.end(), c.opciones.begin(), c.opciones.end());
                a.insert(a.end(), {"-vf", "scale='min(1920,iw)':-2", "-pix_fmt", "yuv420p", "-c:a", "aac", "-b:a", "160k", "-ac", "2"});
            }
            a.insert(a.end(), {"-f", "mp4", "-movflags", "frag_keyframe+empty_moov+default_base_moof", "-"});
            auto tubo = std::make_shared<Tubo>();
            if (!tubo->abrir(a)) return mal(r, 500, "couldn't start ffmpeg");
            ++convirtiendo_;
            auto cuenta = std::make_shared<std::atomic<bool>>(false);
            r.set_header("Cache-Control", "no-store");
            r.set_chunked_content_provider(
                audio ? "audio/mp4" : "video/mp4",
                [tubo](size_t, httplib::DataSink & sink) {
                    std::vector<char> b(256 * 1024);
                    const long n = tubo->leer(b.data(), b.size());
                    if (n > 0) return sink.write(b.data(), (size_t) n);
                    sink.done();
                    return true;
                },
                [this, tubo, cuenta](bool) {
                    tubo->cerrar();
                    if (!cuenta->exchange(true)) --convirtiendo_;
                });
        });
        srv_.Get("/movil/subtitulos", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (f.empty() || !fs::is_regular_file(f, ec)) return mal(r, 404, "doesn't exist");
            const double t = std::max(0.0, std::atof(q.get_param_value("t").c_str()));
            const std::string x = minus(ruta_txt(f.extension()));
            std::string vtt;
            if (x == ".srt" || x == ".vtt") {
                std::string texto;
                leer_archivo(f, texto);
                vtt = x == ".srt" || t > 0 ? srt_a_vtt(texto, t) : texto;
            } else {
                if (!hay_ffmpeg()) return mal(r, 501, "ffmpeg is needed");
                std::vector<std::string> a = {"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin"};
                if (t > 0) a.insert(a.end(), {"-ss", fmt("%.3f", t)});
                a.insert(a.end(), {"-i", ruta_txt(f), "-map", "0:s:" + std::to_string(std::max(0, std::atoi(q.get_param_value("pista").c_str()))), "-f", "webvtt", "-"});
                Tubo tb;
                if (!tb.abrir(a)) return mal(r, 500, "couldn't start ffmpeg");
                char b[65536];
                long n;
                while ((n = tb.leer(b, sizeof b)) > 0 && vtt.size() < (32u << 20)) vtt.append(b, (size_t) n);
            }
            if (vtt.rfind("WEBVTT", 0) != 0) return mal(r, 404, "there are no subtitles to read");
            r.set_content(vtt, "text/vtt; charset=utf-8");
        });

        // Subir desde el móvil (multipart, a trozos al disco: sirve para películas enteras).
        srv_.Post("/api/movil/biblioteca/subir", [this](const httplib::Request & q, httplib::Response & r, const httplib::ContentReader & leer) {
            const fs::path d = q.get_param_value("ruta").empty() ? o_.biblioteca : dentro(o_.biblioteca, q.get_param_value("ruta"));
            std::error_code ec;
            if (d.empty() || !fs::is_directory(d, ec)) return mal(r, 404, "that folder doesn't exist");
            if (!q.is_multipart_form_data()) return mal(r, 400, "upload with multipart/form-data");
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
                return mal(r, 400, "couldn't save the file");
            }
            responder(r, {{"ok", true}, {"subidos", subidos}});
        });
    }

    Opciones o_;
    httplib::Server srv_;
    std::thread hilo_, hilo_red_;
    std::mutex mu_red_;
    Red red_;
    std::atomic<int> convirtiendo_{0};
    Vinculos vinculos_;
    std::mutex mu_carpetas_;
    std::map<std::string, fs::path> carpetas_;  // la carpeta de la consola de cada móvil
};

}  // namespace movil
}  // namespace cece
