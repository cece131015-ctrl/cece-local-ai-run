// medios.hpp - 🎬 Los archivos, las fotos, la música y las películas de este ordenador, en el móvil y en el panel.
//
// Dos sitios: la biblioteca de Cece (películas, series, música…, donde también se sube desde el móvil) y los demás archivos del
// ordenador (sus carpetas y sus discos), que se ven, se oyen y se descargan, pero desde aquí no se borran.  Los vídeos se ven como en
// un reproductor: tal cual si el navegador puede; si no, convertidos al vuelo por ffmpeg (solo el sonido, si con eso basta).
//
// Las rutas: «peliculas/x.mkv» es de la biblioteca; «pc:C:/Users/yo/Videos/x.mkv», de cualquier otro sitio del ordenador.  Lo de fuera
// de la biblioteca necesita permiso para controlar el ordenador (por Internet, solo si se encendió), y los datos de Cece (claves,
// ajustes, móviles vinculados) no se enseñan nunca.
#pragma once

#include "equipo.hpp"
#include "hechos.hpp"
#include "util.hpp"

#include <cpp-httplib/httplib.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#  include <shlobj.h>
#else
#  include <fcntl.h>
#  include <signal.h>
#  include <spawn.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

namespace cece {
namespace movil {

using json = nlohmann::json;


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

// 🔂 Lo que manda una página lleva su número: si la conexión se corta y lo vuelve a mandar, no se hace dos veces.
class Veces {
  public:
    bool nueva(const httplib::Request & q) {
        const std::string n = q.method == "POST" ? q.get_header_value("X-Cece-Vez") : std::string();
        if (n.empty() || n.size() > 64) return true;
        std::lock_guard<std::mutex> l(mu_);
        if (!vistas_.insert(n).second) return false;
        orden_.push_back(n);
        if (orden_.size() > 500) { vistas_.erase(orden_.front()); orden_.pop_front(); }
        return true;
    }

  private:
    std::mutex mu_;
    std::set<std::string> vistas_;
    std::deque<std::string> orden_;
};

// ------------------------------------------------------------------ los sitios del ordenador
struct Sitio { std::string nombre, icono; fs::path p; };

inline bool ocultar(const fs::directory_entry & e) {
    const std::string n = ruta_txt(e.path().filename());
    if (n.empty() || n[0] == '.' || n[0] == '$' || n == "desktop.ini" || n == "Thumbs.db") return true;
#if defined(_WIN32)
    const DWORD a = GetFileAttributesW(e.path().c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
#else
    return false;
#endif
}

// Las carpetas de siempre (Vídeos, Descargas, Escritorio…) y los discos.
inline std::vector<Sitio> sitios_pc() {
    std::vector<Sitio> r;
    std::error_code ec;
    const auto mete = [&](const char * nombre, const char * icono, const fs::path & p) {
        if (p.empty() || !fs::is_directory(p, ec)) return;
        for (const auto & x : r) if (x.p == p) return;
        r.push_back({nombre, icono, p});
    };
#if defined(_WIN32)
    const auto conocida = [](const KNOWNFOLDERID & id) {
        PWSTR w = nullptr;
        fs::path p;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &w)) && w) p = w;
        CoTaskMemFree(w);
        return p;
    };
    static const KNOWNFOLDERID kVideos = {0x18989B1D, 0x99B5, 0x455B, {0x84, 0x1C, 0xAB, 0x7C, 0x74, 0xE4, 0xDD, 0xFC}}, kDescargas = {0x374DE290, 0x123F, 0x4565, {0x91, 0x64, 0x39, 0xC4, 0x92, 0x5E, 0x46, 0x7B}},
                               kEscritorio = {0xB4BFCC3A, 0xDB2C, 0x424C, {0xB0, 0x29, 0x7F, 0xE9, 0x9A, 0x87, 0xC6, 0x41}}, kFotos = {0x33E28130, 0x4E1E, 0x4676, {0x83, 0x5A, 0x98, 0x39, 0x5C, 0x3B, 0xC3, 0xBB}},
                               kMusica = {0x4BD8D571, 0x6D19, 0x48D3, {0xBE, 0x97, 0x42, 0x22, 0x20, 0x08, 0x0E, 0x43}}, kDocumentos = {0xFDD39AD0, 0x238F, 0x46AF, {0xAD, 0xB4, 0x6C, 0x85, 0x48, 0x03, 0x69, 0xC7}};
    mete("Videos", "video", conocida(kVideos));
    mete("Downloads", "bajar", conocida(kDescargas));
    mete("Desktop", "pantalla", conocida(kEscritorio));
    mete("Pictures", "foto", conocida(kFotos));
    mete("Music", "musica", conocida(kMusica));
    mete("Documents", "doc", conocida(kDocumentos));
    const DWORD hay = GetLogicalDrives();
    for (int i = 0; i < 26; ++i) {
        if (!(hay & (1u << i))) continue;
        const std::wstring raiz = std::wstring(1, (wchar_t) (L'A' + i)) + L":\\";
        const UINT t = GetDriveTypeW(raiz.c_str());
        if (t == DRIVE_FIXED || t == DRIVE_REMOVABLE) mete((std::string(1, (char) ('A' + i)) + ":").c_str(), "disco", fs::path(raiz));
    }
#else
    const std::string casa = entorno("HOME");
    if (!casa.empty()) {
        std::map<std::string, std::string> xdg;  // (en Linux, cada idioma las llama de una forma)
        std::string t;
        if (leer_archivo(fs::path(casa) / ".config" / "user-dirs.dirs", t)) {
            std::istringstream in(t);
            for (std::string l; std::getline(in, l);) {
                const size_t i = l.find("=\""), f = l.rfind('"');
                if (l.rfind("XDG_", 0) != 0 || i == std::string::npos || f <= i + 2) continue;
                std::string v = l.substr(i + 2, f - i - 2);
                if (v.rfind("$HOME", 0) == 0) v = casa + v.substr(5);
                xdg[l.substr(4, i - 4)] = v;
            }
        }
        const auto una = [&](const char * nombre, const char * icono, const char * clave, std::initializer_list<const char *> otras) {
            if (const auto it = xdg.find(clave); it != xdg.end() && it->second != casa && it->second != casa + "/") return mete(nombre, icono, it->second);
            for (const char * o : otras) if (fs::is_directory(fs::path(casa) / o, ec)) return mete(nombre, icono, fs::path(casa) / o);
        };
        una("Videos", "video", "VIDEOS_DIR", {"Videos", "Vídeos", "Movies", "storage/movies"});
        una("Downloads", "bajar", "DOWNLOAD_DIR", {"Downloads", "Descargas", "storage/downloads"});
        una("Desktop", "pantalla", "DESKTOP_DIR", {"Desktop", "Escritorio"});
        una("Pictures", "foto", "PICTURES_DIR", {"Pictures", "Imágenes", "storage/pictures"});
        una("Music", "musica", "MUSIC_DIR", {"Music", "Música", "storage/music"});
        una("Documents", "doc", "DOCUMENTS_DIR", {"Documents", "Documentos"});
        mete("Home", "casa", casa);
    }
    for (const fs::path & base : {fs::path("/Volumes"), fs::path("/media") / entorno("USER"), fs::path("/run/media") / entorno("USER")})
        if (fs::is_directory(base, ec))
            for (const auto & e : fs::directory_iterator(base, fs::directory_options::skip_permission_denied, ec))
                if (!ocultar(e)) mete(ruta_txt(e.path().filename()).c_str(), "disco", e.path());
#endif
    return r;
}

// ------------------------------------------------------------------ las rutas web
class Medios {
  public:
    fs::path biblioteca;
    std::function<const char *(const httplib::Request &)> sin_pc = [](const httplib::Request &) { return (const char *) nullptr; };  // por qué no puede ver el ordenador (o nada)

    std::function<void()> usar = [] {};  // (mientras se ve algo: que el ordenador no se duerma)

    // El archivo que piden, o vacío (y ya contestado).
    fs::path resolver(const httplib::Request & q, httplib::Response & r, const std::string & rel, bool carpeta_ = false) const {
        std::error_code ec;
        fs::path p;
        if (empieza(rel, "pc:")) {
            if (const char * por = sin_pc(q)) { mal(r, 403, por); return {}; }
            p = ruta(rel.substr(3));
            const bool sube = std::any_of(p.begin(), p.end(), [](const fs::path & x) { return x == ".."; });
            const std::string raiz = ruta_txt(p.root_name());  // (nada de «\\\\otro-equipo\\…»: Windows le mandaría tu usuario)
            if (sube || raiz.size() > 2 || !p.is_absolute() || privado(p)) p.clear();
        } else p = rel.empty() ? (carpeta_ ? biblioteca : fs::path()) : dentro(biblioteca, rel);
        if (p.empty() || (carpeta_ ? !fs::is_directory(p, ec) : !fs::is_regular_file(p, ec))) { mal(r, 404, carpeta_ ? "that folder doesn't exist" : "doesn't exist"); return {}; }
        return p;
    }

    void rutas(httplib::Server & srv) {
        srv.Get("/api/movil/biblioteca", [this](const httplib::Request & q, httplib::Response & r) {
            const std::string rel = q.get_param_value("ruta");
            const fs::path d = resolver(q, r, rel, true);
            if (!d.empty()) responder(r, {{"ruta", rel}, {"cosas", listar(d, rel)}});
        });
        // 🖥 Por dónde empezar: la biblioteca, las carpetas de siempre y los discos.
        srv.Get("/api/movil/sitios", [this](const httplib::Request & q, httplib::Response & r) {
            json a = json::array();
            a.push_back({{"nombre", "Library"}, {"icono", "biblioteca"}, {"ruta", ""}});
            if (!sin_pc(q))
                for (const auto & s : sitios_pc()) {
                    json x = {{"nombre", s.nombre}, {"icono", s.icono}, {"ruta", "pc:" + barras(ruta_txt(s.p))}};
                    if (s.icono == "disco") {
                        std::error_code ec;
                        const auto e = fs::space(s.p, ec);
                        if (!ec) { x["libre"] = e.available; x["total"] = e.capacity; }
                    }
                    a.push_back(x);
                }
            responder(r, {{"sitios", a}, {"por_que_no", sin_pc(q) ? sin_pc(q) : ""}});
        });
        // 🎬 Todos los vídeos del ordenador, los nuevos primero, y por dónde ibas.
        srv.Get("/api/movil/videos", [this](const httplib::Request & q, httplib::Response & r) {
            responder(r, videos(!sin_pc(q), q.has_param("de_nuevo")));
        });
        srv.Post("/api/movil/posicion", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const std::string rel = j.is_object() ? j.value("ruta", "") : "";
            if (rel.empty() || rel.size() > 2000 || !j.contains("t") || !j["t"].is_number()) return mal(r, 400, "JSON");
            std::lock_guard<std::mutex> l(mu_pos_);
            json p = posiciones();
            p[rel] = {{"t", std::max(0.0, j["t"].get<double>())}, {"dura", j.contains("dura") && j["dura"].is_number() ? j["dura"].get<double>() : 0.0}, {"cuando", ahora()}};
            while (p.size() > 400) {  // (fuera la más vieja)
                auto v = p.begin();
                for (auto it = p.begin(); it != p.end(); ++it) if (it.value().value("cuando", "") < v.value().value("cuando", "")) v = it;
                p.erase(v);
            }
            std::error_code ec;
            fs::create_directories(archivo_pos().parent_path(), ec);
            escribir_archivo(archivo_pos(), p.dump());
            responder(r, {{"ok", true}});
        });
        srv.Get("/movil/archivo", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = resolver(q, r, q.get_param_value("ruta"));
            if (f.empty()) return;
            const std::string m = mime_de(f);
            // (lo que no es un medio se descarga: una página web de tu disco no se abre aquí con los permisos de Cece)
            if (q.has_param("descargar") || (tipo_de(f) == "archivo" && m != "application/pdf" && !empieza(m, "text/")))
                r.set_header("Content-Disposition", "attachment; filename*=UTF-8''" + httplib::encode_uri_component(ruta_txt(f.filename())));
            r.set_header("X-Content-Type-Options", "nosniff");
            r.set_file_content(ruta_txt(f), m);  // (con Range: se puede saltar en los vídeos)
        });
        // 🎁 Lo que la IA ha creado en un chat (hechos.hpp), por su número: se ve en el chat (fotos, vídeos y sonidos) o se descarga.
        srv.Get(R"(/movil/hecho/([A-Za-z0-9]{20}))", [](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = hechos::buscar(q.matches[1]);
            std::error_code ec;
            if (f.empty() || !fs::is_regular_file(f, ec)) return mal(r, 404, "that file isn't there any more");
            if (q.has_param("descargar") || tipo_de(f) == "archivo") r.set_header("Content-Disposition", "attachment; filename*=UTF-8''" + httplib::encode_uri_component(ruta_txt(f.filename())));
            r.set_header("X-Content-Type-Options", "nosniff");
            r.set_header("Cache-Control", "no-cache");
            r.set_file_content(ruta_txt(f), mime_de(f));
        });
        // 🖼 Una foto pequeña de una foto o de un vídeo; se guarda para la próxima.
        srv.Get("/movil/miniatura", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = resolver(q, r, q.get_param_value("ruta"));
            if (f.empty()) return;
            const std::string tipo = tipo_de(f);
            if (tipo != "video" && tipo != "foto") return mal(r, 404, "no picture");
            if (!hay_ffmpeg()) {
                if (tipo == "video") return mal(r, 404, "ffmpeg is needed");
                r.set_file_content(ruta_txt(f), mime_de(f));
                return;
            }
            std::error_code ec;
            const fs::path dir = carpeta_datos() / "tmp" / "miniaturas";
            const uint64_t h = huella(f, "mini");
            const fs::path m = dir / fmt("%016llx.jpg", (unsigned long long) h);
            if (!fs::exists(m, ec)) {
                std::unique_lock<std::mutex> l(mu_mini_[h % 2]);  // (de dos en dos: que no se coma el procesador)
                if (!fs::exists(m, ec)) {
                    fs::create_directories(dir, ec);
                    const fs::path t = dir / fmt("%016llx.tmp.jpg", (unsigned long long) h);
                    for (const char * en : {"40", "4", "0"}) {
                        std::vector<std::string> a = {"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-y"};
                        if (tipo == "video") a.insert(a.end(), {"-ss", en});
                        a.insert(a.end(), {"-i", ruta_txt(f), "-frames:v", "1", "-vf", "scale='min(480,iw)':-2", "-q:v", "5", ruta_txt(t)});
                        std::string o;
                        if (correr_con_tiempo(a, fs::temp_directory_path(), 25, o, 4000) == 0 && fs::exists(t, ec) && fs::file_size(t, ec) > 200) { fs::rename(t, m, ec); break; }
                        fs::remove(t, ec);
                        if (tipo != "video") break;
                    }
                }
            }
            if (!fs::exists(m, ec)) return mal(r, 404, "no picture");
            r.set_header("Cache-Control", "private, max-age=604800");
            r.set_file_content(ruta_txt(m), "image/jpeg");
        });
        srv.Post("/api/movil/biblioteca/carpeta", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const std::string rel = j.is_object() ? j.value("ruta", "") : "";
            fs::path d;
            std::error_code ec;
            if (empieza(rel, "pc:")) {
                const fs::path madre = resolver(q, r, "pc:" + ruta_txt(ruta(rel.substr(3)).parent_path()), true);
                if (madre.empty()) return;
                d = ruta(rel.substr(3));
            } else d = dentro(biblioteca, rel);
            if (!d.empty()) fs::create_directories(d, ec);
            if (rel.empty() || d.empty() || !fs::is_directory(d, ec)) return mal(r, 400, "couldn't create that folder");
            responder(r, {{"ok", true}});
        });
        srv.Post("/api/movil/biblioteca/borrar", [this](const httplib::Request & q, httplib::Response & r) {
            const json j = json::parse(q.body, nullptr, false);
            const std::string rel = j.is_object() ? j.value("ruta", "") : "";
            if (empieza(rel, "pc:")) return mal(r, 403, "from here only what's in the library can be deleted");
            const fs::path p = dentro(biblioteca, rel);
            std::error_code ec;
            if (p.empty() || rel.empty() || !fs::exists(p, ec)) return mal(r, 404, "doesn't exist");
            for (const auto & s : secciones())
                if (rel == s) return mal(r, 400, "the library's own folders can't be deleted");
            if (es_almacenamiento_android(biblioteca))
                for (const auto & s : carpetas_android())
                    if (rel == s) return mal(r, 400, "the phone's own folders can't be deleted");
            // (a la papelera de la biblioteca, por si acaso)
            const fs::path pap = biblioteca / ".papelera" / (ahora("%Y%m%d-%H%M%S") + fmt("-%04x", (unsigned) (std::chrono::steady_clock::now().time_since_epoch().count() & 0xffff)));
            fs::create_directories(pap, ec);
            fs::rename(p, pap / p.filename(), ec);
            if (ec) return mal(r, 500, "couldn't delete it: " + ec.message());
            responder(r, {{"ok", true}});
        });
        // 🖥 Verlo en la pantalla del ordenador, con su programa de siempre (solo medios y documentos: nada que se ejecute).
        srv.Post("/api/movil/en-el-pc", [this](const httplib::Request & q, httplib::Response & r) {
            if (const char * por = sin_pc(q)) return mal(r, 403, por);
            const json j = json::parse(q.body, nullptr, false);
            const fs::path f = resolver(q, r, j.is_object() ? j.value("ruta", "") : "");
            if (f.empty()) return;
            if (tipo_de(f) == "archivo" && mime_de(f) == "application/octet-stream") return mal(r, 400, "only videos, music, pictures and documents");
            std::string err;
            if (!equipo::abrir(ruta_txt(f), err)) return mal(r, 500, err);
            responder(r, {{"ok", true}});
        });
        // 🎬 Lo que dura, con qué está hecho, sus sonidos y sus subtítulos.
        srv.Get("/api/movil/info", [this](const httplib::Request & q, httplib::Response & r) {
            const std::string rel = q.get_param_value("ruta");
            const fs::path f = resolver(q, r, rel);
            if (!f.empty()) responder(r, info(f, rel));
        });
        srv.Get("/movil/ver", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = resolver(q, r, q.get_param_value("ruta"));
            if (!f.empty()) convertir(f, q, r);
        });
        srv.Get("/movil/subtitulos", [this](const httplib::Request & q, httplib::Response & r) {
            const fs::path f = resolver(q, r, q.get_param_value("ruta"));
            if (!f.empty()) subtitulos(f, q, r);
        });
        // Subir desde el móvil (multipart, a trozos al disco: sirve para películas enteras).
        srv.Post("/api/movil/biblioteca/subir", [this](const httplib::Request & q, httplib::Response & r, const httplib::ContentReader & leer) {
            const fs::path d = resolver(q, r, q.get_param_value("ruta"), true);
            std::error_code ec;
            if (d.empty()) return;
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

  private:
    std::atomic<int> convirtiendo_{0};
    std::mutex mu_pos_, mu_mini_[2], mu_vid_;
    json videos_ = json::array();
    std::chrono::steady_clock::time_point videos_de_{};
    bool videos_pc_ = false;

    static void responder(httplib::Response & r, const json & j, int estado = 200) {
        r.status = estado;
        r.set_content(j.dump(-1, ' ', false, json::error_handler_t::replace), "application/json; charset=utf-8");
    }
    static void mal(httplib::Response & r, int estado, const std::string & m) { responder(r, {{"error", {{"message", m}}}}, estado); }

    // Los datos de Cece (claves, ajustes, móviles vinculados, conversaciones): no.  La biblioteca y los proyectos, sí.
    bool privado(const fs::path & p) const {
        std::error_code ec;
        const std::string a = minus(ruta_txt(fs::weakly_canonical(p, ec))), d = minus(ruta_txt(fs::weakly_canonical(carpeta_datos(), ec)));
        const auto bajo = [&](const std::string & x) { return a.size() >= x.size() && a.compare(0, x.size(), x) == 0 && (a.size() == x.size() || a[x.size()] == '/' || a[x.size()] == '\\'); };
        if (!bajo(d)) return false;
        for (const fs::path & si : {biblioteca, carpeta_usuario() / "projects"}) if (bajo(minus(ruta_txt(fs::weakly_canonical(si, ec))))) return false;
        return a != d;  // (la carpeta en sí se puede cruzar; lo de dentro no se enseña)
    }

    // El archivo tal como está ahora (para guardar lo que se saca de él).
    static uint64_t huella(const fs::path & f, const std::string & que) {
        std::error_code ec;
        uint64_t h = 1469598103934665603ull;
        for (unsigned char c : que + "|" + ruta_txt(f) + "|" + std::to_string(fs::file_size(f, ec)) + "|" + std::to_string((long long) fs::last_write_time(f, ec).time_since_epoch().count()))
            h = (h ^ c) * 1099511628211ull;
        return h;
    }
    // Los subtítulos viejos vienen en la codificación de Windows (con «Ã±» se ven mal): a UTF-8.
    static std::string en_utf8(const std::string & s) {
        bool vale = true;
        for (size_t i = 0; i < s.size() && vale;) {
            const unsigned char c = (unsigned char) s[i];
            const int n = c < 0x80 ? 1 : c >= 0xC2 && c < 0xE0 ? 2 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xF0 && c < 0xF5 ? 4 : 0;
            if (n == 0) vale = false;
            for (int k = 1; k < n && vale; ++k) vale = i + (size_t) k < s.size() && ((unsigned char) s[i + (size_t) k] & 0xC0) == 0x80;
            i += (size_t) std::max(1, n);
        }
        if (vale) return s;
        std::string r;
        for (unsigned char c : s) {
            if (c < 0x80) r += (char) c;
            else { r += (char) (0xC0 | (c >> 6)); r += (char) (0x80 | (c & 0x3F)); }
        }
        return r;
    }

    json listar(const fs::path & d, const std::string & rel) const {
        json a = json::array();
        std::error_code ec;
        const std::string base = rel.empty() || rel.back() == '/' || rel.back() == '\\' ? rel : rel + "/";
        for (auto it = fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const auto & e = *it;
            std::error_code e2;
            if (ocultar(e) || a.size() >= 5000 || (empieza(rel, "pc:") && privado(e.path()))) continue;
            const std::string n = ruta_txt(e.path().filename());
            const bool carpeta_ = e.is_directory(e2);
            json x = {{"nombre", n}, {"ruta", base + n}, {"tipo", carpeta_ ? std::string("carpeta") : tipo_de(e.path())}};
            if (!carpeta_) { x["bytes"] = (uint64_t) e.file_size(e2); x["fecha"] = hace(e.last_write_time(e2)); }
            a.push_back(x);
        }
        std::sort(a.begin(), a.end(), [](const json & x, const json & y) {
            const bool cx = x["tipo"] == "carpeta", cy = y["tipo"] == "carpeta";
            if (cx != cy) return cx;
            return minus(x["nombre"].get<std::string>()) < minus(y["nombre"].get<std::string>());
        });
        return a;
    }
    // Segundos desde 1970 (lo que entiende el navegador).
    static int64_t hace(fs::file_time_type t) {
        const auto d = fs::file_time_type::clock::now() - t;
        return (int64_t) std::time(nullptr) - (int64_t) std::chrono::duration_cast<std::chrono::seconds>(d).count();
    }

    static fs::path archivo_pos() { return carpeta_usuario() / "movil" / "posiciones.json"; }
    static json posiciones() {
        std::string t;
        if (!leer_archivo(archivo_pos(), t)) return json::object();
        json j = json::parse(t, nullptr, false);
        return j.is_object() ? j : json::object();
    }

    json videos(bool pc, bool de_nuevo) {
        json lista;
        {
            std::lock_guard<std::mutex> l(mu_vid_);  // (si lo piden dos a la vez, se busca una)
            const auto t0 = std::chrono::steady_clock::now();
            if (de_nuevo || videos_de_ == std::chrono::steady_clock::time_point{} || videos_pc_ != pc || t0 - videos_de_ > std::chrono::minutes(3)) {
                videos_ = json::array();
                std::set<std::string> vistos;
                static const std::set<std::string> kNo = {"node_modules", "windows", "program files", "program files (x86)", "programdata", "appdata", "steamapps", "library", "system volume information", "$recycle.bin", "proc", "sys", "dev", "snap", "lib", "usr"};
                const auto busca = [&](const fs::path & raiz, const std::string & prefijo, const std::string & sitio, int hondo) {
                    std::error_code ec;
                    std::vector<std::pair<fs::path, int>> cola = {{raiz, 0}};
                    while (!cola.empty()) {
                        const auto [d, n] = cola.back();
                        cola.pop_back();
                        std::error_code e1;
                        for (auto it = fs::directory_iterator(d, fs::directory_options::skip_permission_denied, e1); !e1 && it != fs::directory_iterator(); it.increment(e1)) {
                            if (videos_.size() >= 5000 || std::chrono::steady_clock::now() - t0 > std::chrono::seconds(12)) return;
                            std::error_code e2;
                            const auto & e = *it;
                            if (e.is_symlink(e2) || ocultar(e)) continue;
                            if (e.is_directory(e2)) {
                                if (n < hondo && !kNo.count(minus(ruta_txt(e.path().filename()))) && (prefijo.empty() || !privado(e.path()) || misma(e.path(), biblioteca))) cola.push_back({e.path(), n + 1});
                                continue;
                            }
                            if (tipo_de(e.path()) != "video") continue;
                            const uint64_t b = e.file_size(e2);
                            const std::string x = minus(ruta_txt(e.path().extension()));
                            if (b < 300000 || (x == ".ts" && b < 20000000)) continue;  // (un .ts pequeño es TypeScript)
                            const std::string cual = ruta_txt(e.path());
                            if (!vistos.insert(cual).second) continue;
                            const std::string rel = prefijo.empty() ? ruta_txt(fs::relative(e.path(), biblioteca, ec)) : prefijo + cual;
                            videos_.push_back({{"nombre", ruta_txt(e.path().stem())}, {"ruta", barras(rel)}, {"tipo", "video"}, {"bytes", b}, {"fecha", hace(e.last_write_time(e2))},
                                               {"sitio", sitio}, {"carpeta", e.path().parent_path() == raiz ? std::string() : ruta_txt(e.path().parent_path().filename())}});
                        }
                    }
                };
                busca(biblioteca, "", "Library", 6);
                if (pc)
                    for (const auto & s : sitios_pc()) {
                        if (s.icono == "casa") continue;
#if defined(_WIN32)
                        // (el disco del sistema no se recorre entero: sus vídeos están en las carpetas de siempre)
                        wchar_t w[MAX_PATH] = {0};
                        if (s.icono == "disco" && GetWindowsDirectoryW(w, MAX_PATH) > 0 && towupper(w[0]) == (wint_t) s.nombre[0]) continue;
#endif
                        busca(s.p, "pc:", s.nombre, s.icono == "disco" ? 5 : 6);
                    }
                std::sort(videos_.begin(), videos_.end(), [](const json & a, const json & b) { return a["fecha"].get<int64_t>() > b["fecha"].get<int64_t>(); });
                videos_de_ = std::chrono::steady_clock::now();
                videos_pc_ = pc;
            }
            lista = videos_;
        }
        std::lock_guard<std::mutex> l(mu_pos_);
        const json p = posiciones();
        for (auto & v : lista) if (const auto it = p.find(v["ruta"].get<std::string>()); it != p.end()) v["visto"] = *it;
        return {{"videos", lista}, {"miniaturas", hay_ffmpeg()}};
    }
    static std::string barras(std::string s) { std::replace(s.begin(), s.end(), '\\', '/'); return s; }
    static bool misma(const fs::path & a, const fs::path & b) { std::error_code ec; return fs::equivalent(a, b, ec) && !ec; }

    static json info(const fs::path & f, const std::string & rel) {
        std::error_code ec;
        json j = {{"directo", directo(f)}, {"convertir", hay_ffmpeg()}, {"tipo", tipo_de(f)}, {"subtitulos", json::array()}};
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
            if (correr_con_tiempo({"ffprobe", "-v", "error", "-show_entries", "format=duration:stream=index,codec_type,codec_name,pix_fmt,width,height:stream_tags=language,title:stream_disposition=attached_pic", "-of", "json",
                                   ruta_txt(f)},
                                  fs::temp_directory_path(), 30, o, 400000) == 0) {
                const json p = json::parse(o, nullptr, false);
                if (p.is_object() && p.contains("format") && p["format"].contains("duration"))
                    j["duracion"] = std::atof(p["format"]["duration"].get<std::string>().c_str());
                int n = 0, na = 0;
                j["sonidos"] = json::array();
                if (p.is_object() && p.contains("streams"))
                    for (const auto & st : p["streams"]) {
                        const std::string que = st.value("codec_type", ""), con = st.value("codec_name", "");
                        if (que == "video" && !j.contains("video") && !(st.contains("disposition") && st["disposition"].value("attached_pic", 0))) {
                            j["video"] = con;
                            j["ancho"] = st.value("width", 0);
                            j["alto"] = st.value("height", 0);
                            j["bits10"] = st.value("pix_fmt", "").find("10") != std::string::npos;
                        }
                        if (que != "subtitle" && que != "audio") continue;
                        {
                            const bool sub = que == "subtitle";
                            std::string nom = "Track " + std::to_string((sub ? n : na) + 1);
                            if (st.contains("tags")) {
                                const std::string t = st["tags"].value("title", ""), lg = st["tags"].value("language", "");
                                if (!t.empty()) nom = t + (lg.empty() ? "" : " (" + lg + ")");
                                else if (!lg.empty()) nom = lg;
                            }
                            if (!sub) { j["sonidos"].push_back({{"nombre", nom}, {"pista", na++}, {"con", con}}); continue; }
                            const int esta = n++;  // (los que son dibujos, los de Blu-ray y DVD, no se pueden pasar a texto)
                            if (con.find("pgs") == std::string::npos && con.find("dvd") == std::string::npos && con.find("dvb") == std::string::npos && con.find("xsub") == std::string::npos)
                                j["subtitulos"].push_back({{"nombre", nom}, {"ruta", rel}, {"pista", esta}});
                        }
                    }
            }
            j["codificador"] = codificador().para_ver;
        }
        return j;
    }

    void convertir(const fs::path & f, const httplib::Request & q, httplib::Response & r) {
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
            a.insert(a.end(), {"-map", "0:v:0?", "-map", "0:a:" + std::to_string(std::clamp(std::atoi(q.get_param_value("sonido").c_str()), 0, 99)) + "?", "-sn"});
            if (q.has_param("copia")) a.insert(a.end(), {"-c:v", "copy"});  // (la imagen vale: solo se cambia el envoltorio y el sonido; no gasta nada)
            else {
                const Codificador & c = codificador();
                const int alto = std::clamp(std::atoi(q.get_param_value("alto").c_str()), 0, 2160);
                a.insert(a.end(), {"-c:v", c.nombre});
                a.insert(a.end(), c.opciones.begin(), c.opciones.end());
                a.insert(a.end(), {"-vf", alto >= 144 ? "scale=-2:'min(" + std::to_string(alto) + ",ih)'" : std::string("scale='min(1920,iw)':-2"), "-pix_fmt", "yuv420p"});
            }
            a.insert(a.end(), {"-c:a", "aac", "-b:a", "160k", "-ac", "2"});
        }
        a.insert(a.end(), {"-f", "mp4", "-movflags", "frag_keyframe+empty_moov+default_base_moof", "-"});
        auto tubo = std::make_shared<Tubo>();
        if (!tubo->abrir(a)) return mal(r, 500, "couldn't start ffmpeg");
        ++convirtiendo_;
        auto cuenta = std::make_shared<std::atomic<bool>>(false);
        r.set_header("Cache-Control", "no-store");
        r.set_chunked_content_provider(
            audio ? "audio/mp4" : "video/mp4",
            [this, tubo](size_t, httplib::DataSink & sink) {
                usar();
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
    }

    void subtitulos(const fs::path & f, const httplib::Request & q, httplib::Response & r) {
        const double t = std::max(0.0, std::atof(q.get_param_value("t").c_str()));
        const std::string x = minus(ruta_txt(f.extension()));
        std::string vtt;
        if (x == ".srt" || x == ".vtt") {
            std::string texto;
            leer_archivo(f, texto);
            texto = en_utf8(texto);
            vtt = x == ".srt" || t > 0 ? srt_a_vtt(texto, t) : texto;
        } else {
            if (!hay_ffmpeg()) return mal(r, 501, "ffmpeg is needed");
            // (se sacan una vez, enteros, y se guardan: al saltar por la película ya no hay que volver a leerla)
            std::error_code ec;
            const std::string pista = std::to_string(std::max(0, std::atoi(q.get_param_value("pista").c_str())));
            const fs::path guardado = carpeta_datos() / "tmp" / "miniaturas" / fmt("%016llx.vtt", (unsigned long long) huella(f, "sub" + pista));
            if (leer_archivo(guardado, vtt) && !vtt.empty()) { r.set_content(t > 0 ? srt_a_vtt(vtt, t) : vtt, "text/vtt; charset=utf-8"); return; }
            std::vector<std::string> a = {"ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin"};
            a.insert(a.end(), {"-i", ruta_txt(f), "-map", "0:s:" + pista, "-f", "webvtt", "-"});
            Tubo tb;
            if (!tb.abrir(a)) return mal(r, 500, "couldn't start ffmpeg");
            char b[65536];
            long n;
            while ((n = tb.leer(b, sizeof b)) > 0 && vtt.size() < (32u << 20)) vtt.append(b, (size_t) n);
            if (vtt.rfind("WEBVTT", 0) == 0) {
                fs::create_directories(guardado.parent_path(), ec);
                escribir_archivo(guardado, vtt);
                if (t > 0) vtt = srt_a_vtt(vtt, t);
            }
        }
        if (vtt.rfind("WEBVTT", 0) != 0) return mal(r, 404, "there are no subtitles to read");
        r.set_content(vtt, "text/vtt; charset=utf-8");
    }
};

}  // namespace movil
}  // namespace cece
