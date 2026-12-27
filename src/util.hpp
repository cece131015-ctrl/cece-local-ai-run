// util.hpp - consola, rutas, procesos y pequeñas utilidades (Windows, macOS y Linux).
#pragma once

#include <algorithm>
#include <atomic>
#include <mutex>
#include <functional>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <cctype>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#include <shellapi.h>
#else
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char ** environ;
#endif

namespace cece {

namespace fs = std::filesystem;

// ------------------------------------------------------------------ colores
inline bool g_color = true;
inline const char * col(const char * c) { return g_color ? c : ""; }
#define RESET   cece::col("\x1b[0m")
#define NEGRITA cece::col("\x1b[1m")
#define TENUE   cece::col("\x1b[2m")
#define ROJO    cece::col("\x1b[31m")
#define VERDE   cece::col("\x1b[32m")
#define AMARILLO cece::col("\x1b[33m")
#define AZUL    cece::col("\x1b[34m")
#define MAGENTA cece::col("\x1b[35m")
#define CIAN    cece::col("\x1b[36m")

inline std::string fmt(const char * f, ...) {
    va_list ap;
    va_start(ap, f);
    char buf[4096];
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

inline std::string gb(uint64_t bytes) {
    const double g = (double) bytes / 1e9;
    if (g < 1) return fmt("%.0f MB", (double) bytes / 1e6);
    return g >= 100 ? fmt("%.0f GB", g) : fmt("%.1f GB", g);
}

// Mientras el plan mide combinaciones, los errores esperados de llama.cpp no se enseñan.
inline std::atomic<bool> g_silenciar_llama{false};
// El error de llama.cpp mientras estaba callado (para decir por qué no pudo abrir un modelo).
inline std::mutex g_mu_error_llama;
inline std::string g_error_llama;
inline void anotar_error_llama(const char * t) {
    if (t == nullptr) return;
    std::string s = t;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    if (s.empty()) return;
    std::lock_guard<std::mutex> l(g_mu_error_llama);
    // El más útil es el que dice qué falló («error loading model…: unknown pre-tokenizer type…»), no el «failed to load» del final.
    const size_t i = s.find("error loading model");
    if (i != std::string::npos) g_error_llama = s.substr(i);
    else if (g_error_llama.empty()) g_error_llama = s;
}

inline std::string minus(std::string s) {
    for (char & c : s) c = (char) std::tolower((unsigned char) c);
    return s;
}

inline std::string recortar(const std::string & s) {
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char) s[a] <= ' ') ++a;
    while (b > a && (unsigned char) s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}

inline std::vector<std::string> partir(const std::string & s, char sep) {
    std::vector<std::string> r;
    std::string cur;
    for (char c : s) {
        if (c == sep) { r.push_back(cur); cur.clear(); }
        else cur += c;
    }
    r.push_back(cur);
    return r;
}

inline bool empieza(const std::string & s, const std::string & p) { return s.rfind(p, 0) == 0; }
inline bool termina(const std::string & s, const std::string & p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
inline bool contiene(const std::string & s, const std::string & p) { return s.find(p) != std::string::npos; }

// Rutas UTF-8 <-> filesystem (en Windows std::string no es UTF-8 por defecto).
inline fs::path ruta(const std::string & utf8) { return fs::u8path(utf8); }
inline std::string ruta_txt(const fs::path & p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

inline bool leer_archivo(const fs::path & p, std::string & out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

// Un archivo que se escribe sin que lo hereden los programas que Cece lance mientras tanto (en Windows, un curl que se quedara con él
// no dejaría renombrarlo ni borrarlo hasta acabar).
class Escritor {
  public:
    explicit Escritor(const fs::path & p) {
#if defined(_WIN32)
        f_ = _wfopen(p.c_str(), L"wbN");
        if (!f_) f_ = _wfopen(p.c_str(), L"wb");
#else
        f_ = std::fopen(p.c_str(), "wb");
#endif
    }
    ~Escritor() { cerrar(); }
    Escritor(const Escritor &) = delete;
    Escritor & operator=(const Escritor &) = delete;
    bool escribir(const char * d, size_t n) {
        if (!f_ || std::fwrite(d, 1, n, f_) != n) mal_ = true;
        return !mal_;
    }
    bool ir_a(uint64_t sitio) {
#if defined(_WIN32)
        if (!f_ || _fseeki64(f_, (long long) sitio, SEEK_SET) != 0) mal_ = true;
#else
        if (!f_ || fseeko(f_, (off_t) sitio, SEEK_SET) != 0) mal_ = true;
#endif
        return !mal_;
    }
    bool cerrar() {  // (false: algo no se pudo escribir)
        if (f_ && std::fclose(f_) != 0) mal_ = true;
        f_ = nullptr;
        return !mal_;
    }
    bool abierto() const { return f_ != nullptr; }

  private:
    FILE * f_ = nullptr;
    bool mal_ = false;
};
// Renombrar con paciencia: en Windows otro programa (el antivirus, el buscador…) puede tener cogido el archivo un momento.
inline bool renombrar(const fs::path & de, const fs::path & a) {
    std::error_code ec;
#if defined(_WIN32)
    for (int i = 0; i < 9; ++i) {
        fs::rename(de, a, ec);
        std::error_code no;
        if (!ec || !fs::exists(de, no)) break;
        Sleep(i < 5 ? 20u << i : 400u);
    }
#else
    fs::rename(de, a, ec);
#endif
    return !ec;
}
// El .tmp pasa a ser el archivo.  Si no se deja renombrar, se copia; lo que había no se borra antes, para no perderlo.
inline bool poner_en_su_sitio(const fs::path & tmp, const fs::path & p) {
    if (renombrar(tmp, p)) return true;
    std::error_code ec, ec2;
    fs::copy_file(tmp, p, fs::copy_options::overwrite_existing, ec);
    fs::remove(tmp, ec2);
    return !ec;
}

// Escribe en un .tmp y lo renombra: un corte de luz no deja el archivo a medias.
inline bool escribir_archivo(const fs::path & p, const std::string & datos) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";  // sin pasar por std::string: en Windows fallaría con nombres que no caben en la página de códigos
    Escritor f(tmp);
    if (!f.abierto()) return false;
    f.escribir(datos.data(), datos.size());
    if (!f.cerrar()) { fs::remove(tmp, ec); return false; }
    return poner_en_su_sitio(tmp, p);
}

// Bloques binarios (el contexto de un chat): mismo .tmp y renombrado que escribir_archivo.
inline bool escribir_binario(const fs::path & p, const std::vector<uint8_t> & datos) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    fs::path tmp = p;
    tmp += ".tmp";
    Escritor f(tmp);
    if (!f.abierto()) return false;
    f.escribir((const char *) datos.data(), datos.size());
    if (!f.cerrar()) { fs::remove(tmp, ec); return false; }
    return poner_en_su_sitio(tmp, p);
}
inline bool leer_binario(const fs::path & p, std::vector<uint8_t> & out) {
    std::error_code ec;
    const auto tam = fs::file_size(p, ec);
    if (ec) return false;
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.resize((size_t) tam);
    f.read((char *) out.data(), (std::streamsize) tam);
    return (bool) f;
}

inline std::string ahora(const char * formato = "%Y-%m-%d %H:%M:%S") {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char b[64];
    std::strftime(b, sizeof b, formato, &tm);
    return b;
}

// "¿Qué tal, Cece?" -> "que-tal-cece"
inline std::string slug(const std::string & texto, size_t max = 40) {
    static const std::pair<const char *, char> acentos[] = {
        {"á", 'a'}, {"é", 'e'}, {"í", 'i'}, {"ó", 'o'}, {"ú", 'u'}, {"ü", 'u'}, {"ñ", 'n'},
        {"Á", 'a'}, {"É", 'e'}, {"Í", 'i'}, {"Ó", 'o'}, {"Ú", 'u'}, {"Ñ", 'n'}, {"ç", 'c'},
    };
    std::string r;
    for (size_t i = 0; i < texto.size() && r.size() < max;) {
        bool hecho = false;
        for (const auto & a : acentos) {
            const size_t n = std::strlen(a.first);
            if (texto.compare(i, n, a.first) == 0) {
                r += a.second;
                i += n;
                hecho = true;
                break;
            }
        }
        if (hecho) continue;
        const unsigned char c = (unsigned char) texto[i++];
        if (std::isalnum(c) && c < 128) r += (char) std::tolower(c);
        else if (!r.empty() && r.back() != '-') r += '-';
    }
    while (!r.empty() && r.back() == '-') r.pop_back();
    return r.empty() ? "chat" : r;
}

// ------------------------------------------------------------------ consola
inline void preparar_consola(bool sin_color) {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD modo = 0;
    if (out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &modo)) SetConsoleMode(out, modo | 0x0004);
    const bool tty = _isatty(_fileno(stdout)) != 0;
#else
    const bool tty = isatty(fileno(stdout)) != 0;
#endif
    g_color = tty && !sin_color && std::getenv("NO_COLOR") == nullptr;
}

#if defined(_WIN32)
inline std::string utf8_de(const std::wstring & w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t) n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int) w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
inline std::wstring wide_de(const std::string & s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), nullptr, 0);
    std::wstring w((size_t) n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int) s.size(), w.data(), n);
    return w;
}
#endif

// Variable de entorno en UTF-8 ("" si no está).  En Windows getenv la da en la página de códigos local y rompe los
// nombres con acentos u otros alfabetos (C:\Users\José, C:\Users\张伟...).
inline std::string entorno(const char * k) {
#if defined(_WIN32)
    const wchar_t * v = _wgetenv(wide_de(k).c_str());
    return v ? utf8_de(v) : std::string();
#else
    const char * v = std::getenv(k);
    return v ? std::string(v) : std::string();
#endif
}
inline void poner_entorno(const char * k, const std::string & v) {
#if defined(_WIN32)
    _wputenv_s(wide_de(k).c_str(), wide_de(v).c_str());
#else
    setenv(k, v.c_str(), 1);
#endif
}
inline void quitar_entorno(const char * k) {
#if defined(_WIN32)
    _wputenv_s(wide_de(k).c_str(), L"");
#else
    unsetenv(k);
#endif
}
// Procesos con la orden en UTF-8; en Windows por la API ancha, así valen rutas con cualquier carácter.
inline FILE * abrir_proceso(const std::string & orden, const char * modo = "r") {
#if defined(_WIN32)
    return _wpopen(wide_de(orden).c_str(), wide_de(modo).c_str());
#else
    return popen(orden.c_str(), modo);
#endif
}
// Cierra y devuelve el código de salida del proceso (-1 si no se sabe).
inline int cerrar_proceso(FILE * f) {
#if defined(_WIN32)
    return _pclose(f);
#else
    const int st = pclose(f);
    if (st == -1) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0);
#endif
}
inline int ejecutar_orden(const std::string & orden) {
#if defined(_WIN32)
    return _wsystem(wide_de(orden).c_str());
#else
    const int st = std::system(orden.c_str());
    if (st == -1) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 128;
#endif
}

// Argumentos en UTF-8 (en Windows argv llega en la página de códigos local).
inline std::vector<std::string> argumentos(int argc, char ** argv) {
    std::vector<std::string> r;
#if defined(_WIN32)
    int n = 0;
    LPWSTR * w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (w != nullptr) {
        for (int i = 0; i < n; ++i) r.push_back(utf8_de(w[i]));
        LocalFree(w);
        return r;
    }
#endif
    for (int i = 0; i < argc; ++i) r.push_back(argv[i]);
    return r;
}

// Una línea del teclado en UTF-8.  false = fin de la entrada (Ctrl+D / Ctrl+Z).
inline bool leer_linea(std::string & out) {
#if defined(_WIN32)
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    DWORD modo = 0;
    if (in != INVALID_HANDLE_VALUE && GetConsoleMode(in, &modo)) {
        std::wstring w;
        wchar_t buf[512];
        for (;;) {
            DWORD leidos = 0;
            if (!ReadConsoleW(in, buf, 512, &leidos, nullptr) || leidos == 0) {
                if (w.empty()) return false;
                break;
            }
            w.append(buf, leidos);
            if (!w.empty() && w.back() == L'\n') break;
        }
        while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r')) w.pop_back();
        if (w.size() == 1 && w[0] == 26) return false;  // Ctrl+Z
        out = utf8_de(w);
        return true;
    }
#endif
    if (!std::getline(std::cin, out)) return false;
    if (!out.empty() && out.back() == '\r') out.pop_back();
    return true;
}

#ifndef CECE_LLAMA_TAG
#define CECE_LLAMA_TAG "?"
#endif

// ------------------------------------------------------------------ Ctrl+C
// Generando: corta la respuesta.  Esperando a que escribas: sale del chat guardándolo (y su contexto).  Si no, sale.
inline std::atomic<bool> g_generando{false};
inline std::atomic<bool> g_parar{false};
// 🗜 Mientras el modelo resume la conversación (compactación), lo que genera no se enseña.
inline std::atomic<bool> g_callado{false};
inline std::atomic<bool> g_esperando{false};
// 🌐 Servidor: lo que escribe el modelo en este hilo va a `g_destino` (al cliente) en vez de a la terminal, y cada
// petición se corta por su cuenta (`g_parar_hilo`, p. ej. si el cliente se va) sin parar las demás.
using DestinoTrozo = std::function<bool(const std::string & trozo, bool razonamiento)>;
inline thread_local DestinoTrozo * g_destino = nullptr;
inline thread_local bool g_puede_encoger = false;  // ☁️ si las instrucciones no caben en el plan de la empresa, quien pregunta sabe mandar menos
inline thread_local std::function<void(const std::string &)> * g_aviso_api = nullptr;  // ☁️ lo que conviene que veas (contestó otra IA…): el panel lo enseña
inline thread_local std::atomic<int64_t> * g_espera_api = nullptr;  // ☁️ hasta cuándo se espera a la empresa (límite por minuto): lo cuenta el panel
inline thread_local bool g_parar_hilo = false;
inline thread_local bool g_cortar_hilo = false;  // 🔁 el vigía de bucles corta esta generación (no es una parada del usuario)
inline bool hay_que_parar() { return g_parar.load() || g_parar_hilo || g_cortar_hilo; }

// 🔁 Vigía de bucles: corta la generación cuando el modelo se queda escribiendo lo mismo una y otra vez (el mismo trozo
// seguido, sin cambiar nada), y deja una sola copia.  Así no llena el contexto de repeticiones (que luego relee y le
// hacen repetir más) ni se pasa minutos escribiendo basura.  Solo salta con repeticiones exactas y largas: tres veces
// seguidas el mismo trozo de 64 caracteres o más, o 400 caracteres (600 si el trozo es muy corto) de un patrón corto.
struct VigiaBucle {
    std::string texto[2];  // 0: la respuesta · 1: el razonamiento
    size_t revisado[2] = {0, 0};
    bool linea_nueva[2] = {false, false};  // ha llegado un salto de línea desde la última revisión
    bool disparado = false;

    // Mete un trozo; true si ya es un bucle (hay que cortar).
    bool meter(const std::string & s, bool razon) {
        if (disparado) return true;
        std::string & t = texto[razon ? 1 : 0];
        t += s;
        if (s.find('\n') != std::string::npos) linea_nueva[razon ? 1 : 0] = true;
        size_t & r = revisado[razon ? 1 : 0];
        if (t.size() < r + 16) return false;
        r = t.size();
        size_t p = 0, tramo = 0;
        if (periodo_final(t, p, tramo) && bucle(p, tramo)) disparado = true;
        else if (linea_nueva[razon ? 1 : 0] && lineas_en_bucle(t)) disparado = true;
        linea_nueva[razon ? 1 : 0] = false;
        return disparado;
    }
    // Una línea para comparar: el número de lista del principio no cuenta («94. Lo mismo» = «95. Lo mismo») y los
    // espacios de más tampoco.  Los demás números sí (una tabla o unos INSERT que cambian de número no son un bucle).
    static std::string normal(const std::string & l, size_t & letras) {
        size_t i = 0;
        while (i < l.size() && (l[i] == ' ' || l[i] == '\t' || l[i] == '-' || l[i] == '*' || l[i] == '>' || l[i] == '#')) ++i;
        size_t j = i;
        while (j < l.size() && l[j] >= '0' && l[j] <= '9') ++j;
        std::string r = l.substr(0, i);
        if (j > i && j < l.size() && (l[j] == '.' || l[j] == ')')) r += "#";
        else j = i;
        letras = 0;
        bool esp = false;
        for (size_t k = j; k < l.size(); ++k) {
            const unsigned char c = (unsigned char) l[k];
            if (c == ' ' || c == '\t' || c == '\r') { if (!esp) r += ' '; esp = true; continue; }
            esp = false;
            if (std::isalpha(c) || c >= 0x80) ++letras;
            r += (char) c;
        }
        while (!r.empty() && r.back() == ' ') r.pop_back();
        return r;
    }
    // Las últimas líneas (sin contar las vacías) repiten el mismo bloque de 1 a 3 líneas 6 veces seguidas: el modelo
    // alarga una lista con lo mismo una y otra vez.  `corte`: dónde empieza la segunda copia (para dejar solo una).
    static bool lineas_en_bucle(const std::string & t, size_t * corte = nullptr) {
        const size_t fin = t.rfind('\n');
        if (fin == std::string::npos) return false;
        std::vector<std::string> v;
        std::vector<size_t> ini_v, letras_v;
        size_t e = fin;
        for (int vuelta = 0; v.size() < 40 && vuelta < 400; ++vuelta) {
            const size_t b = e == 0 ? std::string::npos : t.rfind('\n', e - 1);
            const size_t ini = b == std::string::npos ? 0 : b + 1;
            size_t le = 0;
            std::string n = normal(t.substr(ini, e - ini), le);
            if (!n.empty()) { v.push_back(std::move(n)); ini_v.push_back(ini); letras_v.push_back(le); }
            if (b == std::string::npos) break;
            e = b;
        }
        const size_t veces = 6;
        for (size_t p = 1; p <= 3; ++p) {
            if (v.size() < p * veces) continue;
            size_t letras = 0;
            for (size_t i = 0; i < p; ++i) letras += letras_v[i];
            if (letras < 20) continue;  // (líneas cortas que se repiten de verdad: llaves, «pass», separadores…)
            bool igual = true;
            for (size_t i = p; i < p * veces && igual; ++i) igual = v[i] == v[i - p];
            if (!igual) continue;
            size_t k = p * veces;
            while (k < v.size() && v[k] == v[k - p]) ++k;
            if (corte) *corte = ini_v[k - p - 1];  // (v va de la última línea hacia atrás)
            return true;
        }
        return false;
    }
    static bool bucle(size_t p, size_t tramo) {
        if (p == 0) return false;
        if (p >= 64) return tramo >= 3 * p;   // la misma frase o párrafo largo, 3 veces seguidas
        if (p >= 32) return tramo >= std::min<size_t>(5 * p, 400);
        return tramo >= (p < 16 ? 600u : 400u);
    }
    // El final de t se repite con periodo p a lo largo de `tramo` caracteres (tramo ≥ p).
    static bool periodo_final(const std::string & t, size_t & p, size_t & tramo) {
        const size_t n = t.size(), aguja = 48;
        if (n < 2 * aguja + 8) return false;
        const size_t desde = n > 12000 ? n - 12000 : 0;
        const size_t q = t.rfind(t.c_str() + (n - aguja), n - aguja - 1, aguja);
        if (q == std::string::npos || q < desde) return false;
        p = n - aguja - q;
        size_t i = 0;
        while (i + p < n - desde && t[n - 1 - i] == t[n - 1 - i - p]) ++i;
        tramo = i + p;
        return true;
    }
    // Deja una sola copia de lo repetido al final (para el historial: que el modelo no relea su bucle).
    static bool quitar_repeticion(std::string & t) {
        size_t p = 0, tramo = 0;
        if (!periodo_final(t, p, tramo) || !bucle(p, tramo)) {
            // (la última línea, si quedó a medias, no cuenta)
            const size_t ult = t.rfind('\n');
            size_t c = 0;
            if (ult == std::string::npos || !lineas_en_bucle(t.substr(0, ult + 1), &c) || c == 0 || c >= t.size()) return false;
            t.resize(c);
            return true;
        }
        // Se corta tras la primera copia, donde acabe una línea (o una frase) si se puede.
        const size_t ini = t.size() - tramo, tope = std::min(t.size(), ini + 2 * p);
        size_t corte = 0;
        for (size_t c = ini + p; c <= tope && !corte; ++c)
            if (t[c - 1] == '\n') corte = c;
        for (size_t c = ini + p; c <= tope && !corte; ++c)
            if (t[c - 1] == '.' || t[c - 1] == '!' || t[c - 1] == '?') corte = c;
        t.resize(corte ? corte : ini + p);
        return true;
    }
};
inline thread_local VigiaBucle * g_vigia = nullptr;
// Pone un vigía para la generación de este hilo mientras dure (y lo quita al acabar).
struct GuardaVigia {
    VigiaBucle v;
    VigiaBucle * antes;
    GuardaVigia() : antes(g_vigia) {
        g_vigia = &v;
        g_cortar_hilo = false;
    }
    ~GuardaVigia() {
        g_vigia = antes;
        g_cortar_hilo = false;
    }
};
// Cada trozo que escribe el modelo pasa por aquí (lo llaman los motores).
inline void vigiar(const std::string & s, bool razon) {
    if (g_vigia && !s.empty() && g_vigia->meter(s, razon)) g_cortar_hilo = true;
}
// 🚦 Lote continuo (servir --paralelo N): la conversación y el muestreo de la petición de este hilo.
inline thread_local uint64_t g_conversacion = 0;
inline thread_local double g_temp_hilo = -1, g_top_p_hilo = -1;
// Manda un trozo al destino del hilo (si lo hay).  true: se envió (no hay que imprimirlo).
inline bool al_destino(const std::string & s, bool razon) {
    if (!g_destino) return false;
    if (!s.empty() && !(*g_destino)(s, razon)) g_parar_hilo = true;
    return true;
}

// 🌐 En «servir», Ctrl+C (o SIGTERM) pide una parada ordenada: deja de aceptar peticiones, corta las que van y sale.
inline std::atomic<bool> g_modo_servidor{false}, g_salir_servidor{false};

#if defined(_WIN32)
inline BOOL WINAPI manejador_ctrl(DWORD tipo) {
    if (g_modo_servidor.load() && (tipo == CTRL_C_EVENT || tipo == CTRL_BREAK_EVENT || tipo == CTRL_CLOSE_EVENT)) {
        if (g_salir_servidor.exchange(true)) return FALSE;  // (la segunda vez: salida inmediata)
        return TRUE;
    }
    if (tipo == CTRL_C_EVENT && g_generando.load()) {
        g_parar = true;
        return TRUE;
    }
    if (tipo == CTRL_C_EVENT && g_esperando.load()) return TRUE;  // ReadConsoleW vuelve sin texto: fin del chat
    return FALSE;
}
inline void instalar_ctrl_c() { SetConsoleCtrlHandler(manejador_ctrl, TRUE); }
#else
inline void manejador_sigint(int sig) {
    if (g_modo_servidor.load() && !g_salir_servidor.exchange(true)) return;  // la segunda vez: salida inmediata
    if (g_modo_servidor.load()) {
        std::signal(sig, SIG_DFL);
        std::raise(sig);
        return;
    }
    if (g_generando.load()) {
        g_parar = true;
        return;
    }
    if (g_esperando.load()) return;  // sin SA_RESTART, la lectura falla con EINTR: fin del chat (guardando)
    std::signal(SIGINT, SIG_DFL);
    std::raise(SIGINT);
}
inline void instalar_ctrl_c() {
    struct sigaction sa{};
    sa.sa_handler = manejador_sigint;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    if (g_modo_servidor.load()) sigaction(SIGTERM, &sa, nullptr);
}
#endif

// ------------------------------------------------------------------ procesos (sin shell: nada se interpreta)
#if defined(_WIN32)
// Reglas de comillas de CommandLineToArgvW.
inline std::wstring citar(const std::wstring & a) {
    if (!a.empty() && a.find_first_of(L" \t\n\v\"") == std::wstring::npos) return a;
    std::wstring r = L"\"";
    for (size_t i = 0;; ++i) {
        size_t barras = 0;
        while (i < a.size() && a[i] == L'\\') { ++i; ++barras; }
        if (i == a.size()) { r.append(barras * 2, L'\\'); break; }
        if (a[i] == L'"') { r.append(barras * 2 + 1, L'\\'); r += L'"'; }
        else { r.append(barras, L'\\'); r += a[i]; }
    }
    return r + L"\"";
}
#endif

inline int ejecutar(const std::vector<std::string> & args) {
    if (args.empty()) return -1;
#if defined(_WIN32)
    std::wstring linea;
    for (const auto & a : args) {
        if (!linea.empty()) linea += L' ';
        linea += citar(wide_de(a));
    }
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, linea.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD codigo = 1;
    GetExitCodeProcess(pi.hProcess, &codigo);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int) codigo;
#else
    std::vector<char *> av;
    for (const auto & a : args) av.push_back(const_cast<char *>(a.c_str()));
    av.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawnp(&pid, av[0], nullptr, nullptr, av.data(), environ) != 0) return -1;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
}

// ------------------------------------------------------------------ carpeta de datos
// ¿Este programa ya corre como administrador?
inline bool es_administrador() {
#if defined(_WIN32)
    HANDLE t = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t)) return false;
    TOKEN_ELEVATION e{};
    DWORD n = 0;
    const bool si = GetTokenInformation(t, TokenElevation, &e, sizeof e, &n) && e.TokenIsElevated;
    CloseHandle(t);
    return si;
#else
    return geteuid() == 0;
#endif
}

// CECE_HOME manda; si no: %LOCALAPPDATA%\cece-local-ai, ~/Library/Application Support/cece-local-ai o
// $XDG_DATA_HOME|~/.local/share/cece-local-ai.
inline fs::path carpeta_datos() {
    if (const std::string h = entorno("CECE_HOME"); !h.empty()) return ruta(h);
#if defined(_WIN32)
    wchar_t buf[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n > 0 && n < MAX_PATH) return fs::path(buf) / "cece-local-ai";
    return fs::path("cece-local-ai");
#elif defined(__APPLE__)
    const char * home = std::getenv("HOME");
    return fs::path(home ? home : ".") / "Library" / "Application Support" / "cece-local-ai";
#else
    if (const char * x = std::getenv("XDG_DATA_HOME"); x && *x) return fs::path(x) / "cece-local-ai";
    const char * home = std::getenv("HOME");
    return fs::path(home ? home : ".") / ".local" / "share" / "cece-local-ai";
#endif
}

// ------------------------------------------------------------------ carpetas dentro de la de datos
//   <datos>/Modelos        todos los modelos: los que se descargan y los .gguf que dejes ahí a mano (CECE_MODELOS la cambia;
//                          para ponerlos en otro disco, «cece disk»: ver discos.hpp)
//   <datos>/UserAndChats   los recuerdos y datos del usuario: chats, memoria, ajustes y el contexto guardado de cada
//                          chat (CECE_USUARIO la cambia)
// Las versiones anteriores lo guardaban todo suelto en <datos> (y los modelos en "modelos"): la primera vez que se
// usa, se mueve a su sitio.
inline fs::path ruta_modelos_normal() {
    if (const std::string m = entorno("CECE_MODELOS"); !m.empty()) return ruta(m);
    return carpeta_datos() / "Modelos";
}
// 💽 La carpeta del disco que se eligió (vacía: la de siempre) y las que se usaron antes, que aún pueden tener modelos.
struct CarpetasModelos {
    std::mutex mu;
    fs::path elegida;
    std::vector<fs::path> otras;
};
inline CarpetasModelos & g_carpetas_modelos() { static CarpetasModelos c; return c; }
inline void poner_carpetas_modelos(const fs::path & elegida, const std::vector<fs::path> & otras) {
    CarpetasModelos & c = g_carpetas_modelos();
    std::lock_guard<std::mutex> l(c.mu);
    c.elegida = elegida;
    c.otras = otras;
}
// La elegida, si su disco está conectado (la carpeta se crea al elegirlo: si no está, es que falta el disco); si no, la de siempre.
inline fs::path ruta_modelos() {
    CarpetasModelos & c = g_carpetas_modelos();
    {
        std::lock_guard<std::mutex> l(c.mu);
        std::error_code ec;
        if (!c.elegida.empty() && fs::is_directory(c.elegida, ec)) return c.elegida;
    }
    return ruta_modelos_normal();
}
// La que se eligió y ahora no está (vacía: ninguna).
inline fs::path carpeta_modelos_que_falta() {
    CarpetasModelos & c = g_carpetas_modelos();
    std::lock_guard<std::mutex> l(c.mu);
    std::error_code ec;
    return c.elegida.empty() || fs::is_directory(c.elegida, ec) ? fs::path() : c.elegida;
}
inline fs::path ruta_usuario() {
    if (const std::string u = entorno("CECE_USUARIO"); !u.empty()) return ruta(u);
    return carpeta_datos() / "UserAndChats";
}

// Mueve `de` a `a`; si `a` ya existe y las dos son carpetas, mueve lo de dentro (sin pisar nada).
inline void mover_a(const fs::path & de, const fs::path & a) {
    std::error_code ec;
    if (!fs::exists(de, ec)) return;
    if (!fs::exists(a, ec)) {
        fs::create_directories(a.parent_path(), ec);
        ec.clear();
        fs::rename(de, a, ec);
        if (ec) {  // otro disco o en uso: copiar y borrar
            ec.clear();
            fs::copy(de, a, fs::copy_options::recursive, ec);
            if (!ec) fs::remove_all(de, ec);
        }
        return;
    }
    if (fs::is_directory(de, ec) && fs::is_directory(a, ec)) {
        std::vector<fs::path> hijos;
        for (const auto & x : fs::directory_iterator(de, ec)) hijos.push_back(x.path());
        for (const auto & h : hijos) mover_a(h, a / h.filename());
        fs::remove(de, ec);  // solo si quedó vacía
    }
}

inline void organizar_carpetas() {
    static const bool hecho = [] {
        std::error_code ec;
        const fs::path datos = carpeta_datos();
        fs::create_directories(datos, ec);
        // Los nombres exactos que hay: Windows y macOS no distinguen mayúsculas, así que "modelos" y "Modelos" serían la
        // misma carpeta y hay que cambiarle el nombre a la antigua.
        std::vector<std::string> nombres;
        for (const auto & x : fs::directory_iterator(datos, ec)) nombres.push_back(ruta_txt(x.path().filename()));
        const auto hay = [&](const char * n) { return std::find(nombres.begin(), nombres.end(), std::string(n)) != nombres.end(); };
        if (entorno("CECE_MODELOS").empty()) {
            // En dos pasos: un cambio de solo mayúsculas directo no siempre lo hace el sistema de archivos.
            if (!hay("Modelos") && hay("Modelos.migrando")) fs::rename(datos / "Modelos.migrando", datos / "Modelos", ec);  // quedó a medias
            else if (!hay("Modelos") && hay("modelos")) {
                fs::rename(datos / "modelos", datos / "Modelos.migrando", ec);
                if (!ec) fs::rename(datos / "Modelos.migrando", datos / "Modelos", ec);
                // si no se puede, sigue valiendo con el nombre de antes
            }
        }
        ec.clear();
        fs::create_directories(ruta_modelos_normal(), ec);
        fs::create_directories(ruta_usuario(), ec);
        for (const char * n : {"chats", "memoria.json", "contexto", "config.json"}) mover_a(datos / n, ruta_usuario() / n);
        return true;
    }();
    (void) hecho;
}
inline fs::path carpeta_modelos() { organizar_carpetas(); return ruta_modelos(); }
inline fs::path carpeta_modelos_normal() { organizar_carpetas(); return ruta_modelos_normal(); }
// Todas las que hay: la de ahora, la de siempre y las de antes (sin repetir).
inline std::vector<fs::path> carpetas_modelos() {
    std::vector<fs::path> v = {carpeta_modelos()}, r;
    v.push_back(ruta_modelos_normal());
    {
        CarpetasModelos & c = g_carpetas_modelos();
        std::lock_guard<std::mutex> l(c.mu);
        v.insert(v.end(), c.otras.begin(), c.otras.end());
    }
    std::error_code ec;
    for (const auto & p : v) {
        if (!fs::is_directory(p, ec)) continue;
        if (std::none_of(r.begin(), r.end(), [&](const fs::path & x) { std::error_code e; return x == p || fs::equivalent(x, p, e); })) r.push_back(p);
    }
    return r;
}
// ¿`p` está dentro de `base`?  (En Windows y macOS, sin distinguir mayúsculas.)
inline bool esta_dentro(const fs::path & p, const fs::path & base) {
    if (base.empty() || p.empty()) return false;
    std::error_code e1, e2;
    fs::path b = fs::weakly_canonical(base, e1), c = fs::weakly_canonical(p, e2);
    if (e1 || e2 || b.empty() || c.empty()) { b = base.lexically_normal(); c = p.lexically_normal(); }  // (un disco que no contesta)
    const auto n = [](const fs::path & x) {
#if defined(_WIN32) || defined(__APPLE__)
        return minus(ruta_txt(x));
#else
        return ruta_txt(x);
#endif
    };
    auto i = b.begin(), j = c.begin();
    for (; i != b.end() && j != c.end(); ++i, ++j) {
        if (i->empty()) break;  // (una barra al final)
        if (n(*i) != n(*j)) return false;
    }
    return i == b.end() || i->empty();
}
// La carpeta de modelos donde está `p` (vacía: en ninguna de Cece).
inline fs::path carpeta_modelos_de(const fs::path & p) {
    for (const auto & c : carpetas_modelos()) if (esta_dentro(p, c)) return c;
    return {};
}
inline fs::path carpeta_usuario() { organizar_carpetas(); return ruta_usuario(); }
// 📁 Donde se guarda lo que hace la IA si no se elige otra carpeta.  (Antes de la 5.8.1 era «espacio»: lo que había pasa aquí.)
inline fs::path carpeta_proyectos() {
    static std::once_flag una;
    const fs::path p = carpeta_usuario() / "projects";
    std::call_once(una, [&] { mover_a(carpeta_usuario() / "espacio", p); });
    std::error_code ec;
    fs::create_directories(p, ec);
    return p;
}

inline uint64_t disco_libre(const fs::path & p) {
    if (const std::string f = entorno("CECE_PRUEBA_SITIO"); !f.empty()) return (uint64_t) (std::atof(f.c_str()) * 1e9);  // (solo pruebas, en GB)
    std::error_code ec;
    fs::path q = p;
    while (!q.empty() && !fs::exists(q, ec) && q.has_parent_path() && q.parent_path() != q) q = q.parent_path();
    const auto si = fs::space(q, ec);
    return ec ? 0 : (uint64_t) si.available;
}

// 📎 Archivos que acompañan a un modelo pero no lo son: el proyector de imágenes (mmproj), las cabezas MTP sueltas, los
// borradores de la especulativa (DFlash, EAGLE3, DSpark), la imatrix...  Nunca se instalan ni se abren como el modelo.
inline bool es_acompanante(const std::string & ruta_o_nombre) {
    std::string n = minus(ruta_o_nombre);
    if (n.rfind('/') != std::string::npos) n = n.substr(n.rfind('/') + 1);
    if (n.rfind('\\') != std::string::npos) n = n.substr(n.rfind('\\') + 1);
    for (const char * k : {"mmproj", "imatrix", "tokenizer", "mtp-only", "dflash", "eagle3", "eagle-3", "dspark"})
        if (n.find(k) != std::string::npos) return true;
    for (const char * k : {"-lora.gguf", "_lora.gguf", "-adapter.gguf"})  // (un LoRA no es un modelo)
        if (n.size() > std::strlen(k) && n.compare(n.size() - std::strlen(k), std::string::npos, k) == 0) return true;
    return n.rfind("lora-", 0) == 0 || n.rfind("mtp", 0) == 0 || n.find("-mtp-") != std::string::npos || n.rfind("draft-", 0) == 0;
}

// Arquitecturas que son el borrador de otro modelo (necesitan el modelo grande al lado: solos no se pueden usar).
inline bool arch_de_borrador(const std::string & arch) {
    return arch == "dflash" || arch == "dflash2" || arch == "eagle3" || arch == "dspark" || arch == "gemma4-assistant";
}

}  // namespace cece
