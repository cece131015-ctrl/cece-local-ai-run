// archivo_zip.hpp - 🗜 Comprimir y descomprimir sin programas de fuera: .zip, .gz, .tar y .tar.gz.
//
// Usa el deflate y el crc32 propios (equipo.hpp, los mismos del PNG) y, para descomprimir, el inflate de stb.  Así el
// agente crea y abre archivos comprimidos en cualquier sistema, también donde no hay `zip` ni `tar`.
//   · Crear: se escribe en el disco según se comprime, por trozos y con todos los núcleos: no hace falta que quepa en la memoria.
//   · Abrir: nada sale de la carpeta elegida, no se pisa lo que ya hay (salvo que se pida) y se comprueba el crc de cada archivo.
#pragma once

#include "equipo.hpp"
#include "internet.hpp"
#include "util.hpp"

#include <cstdint>
#include <ctime>
#include <functional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace cece {
namespace archivo {

using cece::equipo::detalle::crc32;
using cece::equipo::detalle::deflate;

constexpr uint64_t kMaxAbrir = 2000ull << 20;      // lo que se abre va entero en memoria (y stb cuenta con 31 bits)
constexpr uint64_t kMaxSacado = 50ull << 30;       // una «bomba»: poco que se convierte en muchísimo
constexpr int kMaxArchivos = 200000;

inline void p16(std::string & o, uint32_t v) { o += (char) (uint8_t) v; o += (char) (uint8_t) (v >> 8); }
inline void p32(std::string & o, uint32_t v) { p16(o, v & 0xFFFF); p16(o, v >> 16); }
inline uint32_t g16(const std::string & z, size_t i) { return i + 2 <= z.size() ? (uint32_t) (uint8_t) z[i] | (uint32_t) (uint8_t) z[i + 1] << 8 : 0u; }
inline uint32_t g32(const std::string & z, size_t i) { return g16(z, i) | g16(z, i + 2) << 16; }
inline bool acaba(const std::string & s, const std::string & en) { return s.size() >= en.size() && s.compare(s.size() - en.size(), en.size(), en) == 0; }

// ------------------------------------------------------------------ crear
struct Entrada {
    fs::path origen;     // el archivo en el disco
    std::string nombre;  // cómo se llama dentro (con «/»; una carpeta acaba en «/»)
    bool carpeta = false;
};

// Una carpeta entra con todo lo de dentro.  `salida` no se mete en sí misma si se crea dentro de lo que se comprime.
inline std::vector<Entrada> recoger(const std::vector<fs::path> & rutas, const fs::path & salida, std::string & err) {
    std::vector<Entrada> v;
    std::error_code ec;
    const auto es_la_salida = [&](const fs::path & p) { std::error_code e; return fs::equivalent(p, salida, e) && !e; };
    std::set<std::string> vistos;
    const auto poner = [&](const fs::path & p, std::string nombre, bool carpeta) {
        for (char & c : nombre) if (c == '\\' && fs::path::preferred_separator == '\\') c = '/';
        if (!vistos.insert(nombre).second) {
            if (carpeta) return true;
            err = "two things would have the same name inside: " + nombre;
            return false;
        }
        v.push_back({p, nombre, carpeta});
        if ((int) v.size() > kMaxArchivos) { err = "too many files (more than " + std::to_string(kMaxArchivos) + ")"; return false; }
        return true;
    };
    for (fs::path p : rutas) {
        p = p.lexically_normal();
        if (!p.has_filename()) p = p.parent_path();  // («carpeta/»)
        if (!fs::exists(p, ec)) { err = "it doesn't exist: " + ruta_txt(p); return {}; }
        std::string base = ruta_txt(p.filename());
        if (base.empty() || base == "." || base == "..") base = ruta_txt(fs::weakly_canonical(p, ec).filename());
        if (base.empty() || base == "/" || base == "\\") { err = "a whole disk doesn't go into an archive: choose a folder"; return {}; }
        if (!fs::is_directory(p, ec)) {
            if (!fs::is_regular_file(p, ec)) { err = "it isn't a file or a folder: " + ruta_txt(p); return {}; }
            if (es_la_salida(p)) { err = "the archive can't contain itself"; return {}; }
            if (!poner(p, base, false)) return {};
            continue;
        }
        if (!poner(p, base + "/", true)) return {};
        fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), fin;
        if (ec) { err = "couldn't read " + ruta_txt(p); return {}; }
        for (; it != fin; it.increment(ec)) {
            if (ec) { err = "couldn't read everything in " + ruta_txt(p); return {}; }
            std::error_code e;
            const std::string rel = base + "/" + ruta_txt(it->path().lexically_relative(p));
            if (it->is_directory(e) && !it->is_symlink(e)) { if (!poner(it->path(), rel + "/", true)) return {}; }
            else if (it->is_regular_file(e) && !es_la_salida(it->path())) { if (!poner(it->path(), rel, false)) return {}; }
        }
    }
    return v;
}

inline std::time_t fecha_de(const fs::path & p) {
    std::error_code ec;
    const auto t = fs::last_write_time(p, ec);
    if (ec) return std::time(nullptr);
    return std::time(nullptr) + (std::time_t) std::chrono::duration_cast<std::chrono::seconds>(t - fs::file_time_type::clock::now()).count();
}
inline uint32_t permisos_de(const fs::path & p, bool carpeta) {
#if defined(_WIN32)
    (void) p;
    return carpeta ? 0755 : 0644;
#else
    std::error_code ec;
    const auto s = fs::status(p, ec);
    return ec ? (carpeta ? 0755u : 0644u) : (uint32_t) s.permissions() & 0777u;
#endif
}

using Sumidero = std::function<bool(const char *, size_t)>;  // a dónde va lo que sale (false: no se pudo escribir)

// Comprime según llega: junta trozos de 4 MB y los comprime a la vez, uno por núcleo.  Lo que no encoge va tal cual.
class Compresor {
  public:
    explicit Compresor(Sumidero a) : a_(std::move(a)), hilos_(std::clamp((int) std::thread::hardware_concurrency(), 1, 16)) {}
    bool meter(const char * d, size_t n) {
        suma = crc32((const uint8_t *) d, n, suma);
        leidos += n;
        while (n > 0) {
            if (cola_.empty() || cola_.back().size() == kTrozo) {
                if ((int) cola_.size() == hilos_ && !vaciar()) return false;
                cola_.emplace_back();
            }
            const size_t k = std::min(n, kTrozo - cola_.back().size());
            cola_.back().append(d, k);
            d += k;
            n -= k;
        }
        return true;
    }
    bool acabar() { return vaciar() && sale(std::string("\x01\x00\x00\xFF\xFF", 5)); }  // (un último bloque, vacío)
    uint32_t suma = 0;
    uint64_t leidos = 0, escritos = 0;

  private:
    static constexpr size_t kTrozo = 4 << 20;
    Sumidero a_;
    int hilos_;
    std::vector<std::string> cola_;
    bool sale(const std::string & s) { escritos += s.size(); return a_(s.data(), s.size()); }
    static std::string trozo(const std::string & d) {
        std::vector<uint8_t> o;
        deflate((const uint8_t *) d.data(), d.size(), o, false);
        if (o.size() < d.size()) return std::string((const char *) o.data(), o.size());
        std::string r;  // (ya venía comprimido: un vídeo, un .jpg…)
        for (size_t i = 0; i < d.size(); i += 65535) {
            const uint32_t k = (uint32_t) std::min<size_t>(65535, d.size() - i);
            r += '\0';
            p16(r, k);
            p16(r, ~k & 0xFFFF);
            r.append(d, i, k);
        }
        return r;
    }
    bool vaciar() {
        std::vector<std::string> sal(cola_.size());
        std::vector<std::thread> h;
        for (size_t i = 1; i < cola_.size(); ++i) h.emplace_back([&, i] { sal[i] = trozo(cola_[i]); });
        if (!cola_.empty()) sal[0] = trozo(cola_[0]);
        for (auto & x : h) x.join();
        cola_.clear();
        for (const auto & s : sal) if (!sale(s)) return false;
        return true;
    }
};

// Lee un archivo por trozos y se lo da a `a`.
inline bool leer_por_trozos(const fs::path & p, const Sumidero & a, std::string & err) {
    std::ifstream f(p, std::ios::binary);
    if (!f) { err = "couldn't read " + ruta_txt(p) + " (is another program using it?)"; return false; }
    std::vector<char> b(1 << 20);
    while (f) {
        f.read(b.data(), (std::streamsize) b.size());
        if (f.gcount() > 0 && !a(b.data(), (size_t) f.gcount())) { err = "couldn't write the archive: is the disk full?"; return false; }
    }
    if (f.bad()) { err = "couldn't read all of " + ruta_txt(p); return false; }
    return true;
}

// Se escribe en un .tmp y se renombra al acabar: si algo falla, no queda un archivo a medias ni se pierde el que hubiera.
inline bool con_salida(const fs::path & salida, std::string & err, const std::function<bool(std::ofstream &)> & f) {
    std::error_code ec;
    if (salida.has_parent_path()) fs::create_directories(salida.parent_path(), ec);
    if (fs::is_directory(salida, ec)) { err = "there's a folder with that name: " + ruta_txt(salida); return false; }
    fs::path tmp = salida;
    tmp += ".tmp";
    bool bien;
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        if (!o) { err = "couldn't write " + ruta_txt(salida); return false; }
        bien = f(o);
        o.flush();
        if (bien && !o) { bien = false; err = "couldn't write " + ruta_txt(salida) + ": is the disk full?"; }
    }
    if (bien) {
        fs::rename(tmp, salida, ec);
        if (ec) { bien = false; err = "couldn't write " + ruta_txt(salida) + " (is it open in another program?)"; }
    }
    if (!bien) fs::remove(tmp, ec);
    return bien;
}

// 🗜 Un .zip (deflate; nombres en UTF-8, fechas y permisos).
inline bool crear_zip(const fs::path & salida, const std::vector<Entrada> & entradas, std::string & err) {
    constexpr uint64_t kTope = 0xFFFFFFFEull;  // (el .zip de siempre, sin zip64: 4 GB)
    if (entradas.size() > 65534) { err = "too many files for a .zip (more than 65534): use .tar.gz"; return false; }
    return con_salida(salida, err, [&](std::ofstream & o) {
        std::string central;
        uint64_t pos = 0;
        const auto pon = [&](const char * d, size_t n) { pos += n; return (bool) o.write(d, (std::streamsize) n); };
        for (const auto & e : entradas) {
            const uint64_t sitio = pos;
            std::tm tm{};
            const std::time_t f = fecha_de(e.origen);
#if defined(_WIN32)
            localtime_s(&tm, &f);
#else
            localtime_r(&f, &tm);
#endif
            const bool vale = tm.tm_year >= 80 && tm.tm_year < 208;
            const uint32_t hora = vale ? (uint32_t) (tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2) : 0, dia = vale ? (uint32_t) ((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday) : 0x21;
            const uint32_t metodo = e.carpeta ? 0 : 8;
            const auto comun = [&](std::string & s, uint32_t suma, uint32_t dentro, uint32_t fuera) {
                p16(s, 20); p16(s, 0x0800); p16(s, metodo); p16(s, hora); p16(s, dia);  // (0x0800: el nombre va en UTF-8)
                p32(s, suma); p32(s, dentro); p32(s, fuera);
                p16(s, (uint32_t) e.nombre.size()); p16(s, 0);
            };
            if (e.nombre.size() > 65000) { err = "a name is too long"; return false; }
            std::string cab("PK\3\4", 4);
            comun(cab, 0, 0, 0);
            cab += e.nombre;
            pon(cab.data(), cab.size());
            Compresor c(pon);
            if (!e.carpeta) {
                if (!leer_por_trozos(e.origen, [&](const char * d, size_t n) { return c.meter(d, n) && pos < kTope && c.leidos < kTope; }, err)) {
                    if (pos >= kTope || c.leidos >= kTope) err = "it's too big for a .zip (more than 4 GB): use .tar.gz";
                    return false;
                }
                if (!c.acabar()) { err = "couldn't write the archive: is the disk full?"; return false; }
                if (c.leidos >= kTope || pos >= kTope) { err = "it's too big for a .zip (more than 4 GB): use .tar.gz"; return false; }
                cab.assign("PK\3\4", 4);  // ahora que se sabe cuánto ocupa
                comun(cab, c.suma, (uint32_t) c.escritos, (uint32_t) c.leidos);
                o.seekp((std::streamoff) sitio);
                o.write(cab.data(), (std::streamsize) cab.size());
                o.seekp((std::streamoff) pos);
            }
            central.append("PK\1\2", 4);
            p16(central, 3 << 8 | 20);  // (hecho en Unix: así guarda los permisos)
            comun(central, c.suma, (uint32_t) c.escritos, (uint32_t) c.leidos);
            p16(central, 0); p16(central, 0); p16(central, 0);
            p32(central, ((e.carpeta ? 0040000u : 0100000u) | permisos_de(e.origen, e.carpeta)) << 16 | (e.carpeta ? 0x10u : 0u));
            p32(central, (uint32_t) sitio);
            central += e.nombre;
        }
        const uint64_t ini = pos;
        if (ini + central.size() >= kTope) { err = "it's too big for a .zip (more than 4 GB): use .tar.gz"; return false; }
        std::string fin("PK\5\6", 4);
        p32(fin, 0);
        p16(fin, (uint32_t) entradas.size()); p16(fin, (uint32_t) entradas.size());
        p32(fin, (uint32_t) central.size()); p32(fin, (uint32_t) ini); p16(fin, 0);
        return pon(central.data(), central.size()) && pon(fin.data(), fin.size());
    });
}

// Un .tar (ustar; los nombres de más de 100 letras, como GNU tar), dado por trozos a `a`.
inline bool hacer_tar(const std::vector<Entrada> & entradas, const Sumidero & a, std::string & err) {
    const auto relleno = [&](uint64_t n) { static const char cero[512] = {0}; return n % 512 == 0 || a(cero, 512 - (size_t) (n % 512)); };
    const auto cabecera = [&](const std::string & nombre, char tipo, uint64_t n, uint32_t permisos, std::time_t fecha) {
        char h[512] = {0};
        std::memcpy(h, nombre.data(), std::min<size_t>(100, nombre.size()));
        std::snprintf(h + 100, 8, "%07o", (unsigned) permisos);
        std::snprintf(h + 108, 8, "%07o", 0u);
        std::snprintf(h + 116, 8, "%07o", 0u);
        std::snprintf(h + 124, 12, "%011llo", (unsigned long long) n & 077777777777ull);
        std::snprintf(h + 136, 12, "%011llo", (unsigned long long) std::max<std::time_t>(0, fecha) & 077777777777ull);
        std::memset(h + 148, ' ', 8);
        h[156] = tipo;
        std::memcpy(h + 257, "ustar\0" "00", 8);
        unsigned s = 0;
        for (char c : h) s += (unsigned char) c;
        std::snprintf(h + 148, 7, "%06o", s);
        return a(h, 512);
    };
    for (const auto & e : entradas) {
        std::error_code ec;
        const uint64_t n = e.carpeta ? 0 : (uint64_t) fs::file_size(e.origen, ec);
        if (ec) { err = "couldn't read " + ruta_txt(e.origen); return false; }
        if (n >= (8ull << 30)) { err = ruta_txt(e.origen) + " is too big (more than 8 GB)"; return false; }
        bool bien = true;
        if (e.nombre.size() > 100) {
            const std::string largo = e.nombre + '\0';
            bien = cabecera("././@LongLink", 'L', largo.size(), 0644, 0) && a(largo.data(), largo.size()) && relleno(largo.size());
        }
        bien = bien && cabecera(e.nombre, e.carpeta ? '5' : '0', n, permisos_de(e.origen, e.carpeta), fecha_de(e.origen));
        uint64_t van = 0;  // (si el archivo crece o mengua mientras tanto, lo que dice la cabecera es lo que va)
        if (bien && !e.carpeta) {
            if (!leer_por_trozos(e.origen, [&](const char * d, size_t k) { k = (size_t) std::min<uint64_t>(k, n - van); van += k; return k == 0 || a(d, k); }, err)) return false;
            if (van < n) { err = ruta_txt(e.origen) + " changed while it was being read: try again"; return false; }
        }
        if (!bien || !relleno(n)) { err = "couldn't write the archive: is the disk full?"; return false; }
    }
    const std::string fin(1024, '\0');
    return a(fin.data(), fin.size());
}
inline bool crear_tar(const fs::path & salida, const std::vector<Entrada> & entradas, std::string & err) {
    return con_salida(salida, err, [&](std::ofstream & o) { return hacer_tar(entradas, [&](const char * d, size_t n) { return (bool) o.write(d, (std::streamsize) n); }, err); });
}

// gzip = cabecera + deflate + crc + tamaño; `llenar` va dando los datos.
inline bool con_gzip(const fs::path & salida, std::string & err, const std::function<bool(const Sumidero &)> & llenar) {
    return con_salida(salida, err, [&](std::ofstream & o) {
        const Sumidero pon = [&](const char * d, size_t n) { return (bool) o.write(d, (std::streamsize) n); };
        pon("\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
        Compresor c(pon);
        if (!llenar([&](const char * d, size_t n) { return c.meter(d, n); })) return false;
        if (!c.acabar()) { err = "couldn't write the archive: is the disk full?"; return false; }
        std::string fin;
        p32(fin, c.suma);
        p32(fin, (uint32_t) (c.leidos & 0xFFFFFFFFu));
        return pon(fin.data(), fin.size());
    });
}
inline bool crear_gz(const fs::path & salida, const fs::path & entrada, std::string & err) {
    return con_gzip(salida, err, [&](const Sumidero & a) { return leer_por_trozos(entrada, a, err); });
}
inline bool crear_tar_gz(const fs::path & salida, const std::vector<Entrada> & entradas, std::string & err) {
    return con_gzip(salida, err, [&](const Sumidero & a) { return hacer_tar(entradas, a, err); });
}

// ------------------------------------------------------------------ abrir
struct Sacado {
    int archivos = 0, habia = 0, saltados = 0;  // escritos · ya estaban (no se pisan) · no se pudieron sacar
    uint64_t bytes = 0;
    std::string err, porque;  // `porque`: por qué se saltó el primero
    void saltar(const std::string & nombre, const std::string & p) { ++saltados; if (porque.empty()) porque = nombre + ": " + p; }
};

// Lo de dentro de un deflate (sin cabecera).  `fuera`: cuánto tiene que dar.
inline bool inflar(const char * d, size_t n, uint64_t fuera, std::string & out) {
#if !defined(CECE_EQUIPO_SIN_STB)
    if (fuera > kMaxAbrir || n > kMaxAbrir || fuera / 1040 > n) return false;  // (deflate no puede dar más de 1032 por 1)
    out.assign((size_t) fuera + 1, '\0');
    const int hay = stbi_zlib_decode_noheader_buffer(&out[0], (int) fuera + 1, d, (int) n);
    if (hay != (int) fuera) return false;
    out.resize((size_t) fuera);
    return true;
#else
    (void) d; (void) n; (void) fuera; (void) out;
    return false;
#endif
}

// El nombre que trae el archivo, con «/» y en UTF-8 (los .zip viejos de Windows van en la página 850).
inline std::string nombre_de_dentro(std::string n) {
    if (!internet::es_utf8(n)) {
        static const uint16_t k850[128] = {
            0xC7, 0xFC, 0xE9, 0xE2, 0xE4, 0xE0, 0xE5, 0xE7, 0xEA, 0xEB, 0xE8, 0xEF, 0xEE, 0xEC, 0xC4, 0xC5, 0xC9, 0xE6, 0xC6, 0xF4, 0xF6, 0xF2, 0xFB, 0xF9, 0xFF, 0xD6, 0xDC, 0xF8, 0xA3, 0xD8, 0xD7, 0x192,
            0xE1, 0xED, 0xF3, 0xFA, 0xF1, 0xD1, 0xAA, 0xBA, 0xBF, 0xAE, 0xAC, 0xBD, 0xBC, 0xA1, 0xAB, 0xBB, 0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0xC1, 0xC2, 0xC0, 0xA9, 0x2563, 0x2551, 0x2557, 0x255D, 0xA2, 0xA5, 0x2510,
            0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0xE3, 0xC3, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0xA4, 0xF0, 0xD0, 0xCA, 0xCB, 0xC8, 0x131, 0xCD, 0xCE, 0xCF, 0x2518, 0x250C, 0x2588, 0x2584, 0xA6, 0xCC, 0x2580,
            0xD3, 0xDF, 0xD4, 0xD2, 0xF5, 0xD5, 0xB5, 0xFE, 0xDE, 0xDA, 0xDB, 0xD9, 0xFD, 0xDD, 0xAF, 0xB4, 0xAD, 0xB1, 0x2017, 0xBE, 0xB6, 0xA7, 0xF7, 0xB8, 0xB0, 0xA8, 0xB7, 0xB9, 0xB3, 0xB2, 0x25A0, 0xA0};
        std::string r;
        for (unsigned char c : n) internet::utf8(r, c < 0x80 ? c : k850[c - 0x80]);
        n = r;
    }
    for (char & c : n) if (c == '\\') c = '/';
    while (empieza(n, "./")) n = n.substr(2);
    return n;
}
// ¿Se queda dentro de la carpeta?  (Ni «..», ni rutas enteras, ni unidades de Windows, ni letras de control.)
inline bool nombre_seguro(const std::string & n) {
    if (n.empty() || n[0] == '/' || n[0] == '\\' || (n.size() >= 2 && n[1] == ':')) return false;
    std::string p;
    for (size_t i = 0; i <= n.size(); ++i) {
        const char c = i < n.size() ? n[i] : '/';
        if (c == '/' || c == '\\') {
            if (p.find("..") == 0 && p.find_first_not_of(". ") == std::string::npos) return false;  // (Windows quita los puntos y espacios del final: «.. » es «..»)
            p.clear();
        } else {
            if ((unsigned char) c < 0x20) return false;
#if defined(_WIN32)
            if (c == ':') return false;
#endif
            p += c;
        }
    }
    return true;
}

// Escribe uno en la carpeta.  false: hay que parar (demasiado).
inline bool escribir_sacado(const fs::path & dir, const std::string & nombre, const std::string & datos, bool carpeta, bool ejecutable, bool reemplazar, Sacado & s) {
    if (nombre.empty() || nombre == ".") return true;
    if (!nombre_seguro(nombre)) { s.saltar(nombre, "its name points outside the folder"); return true; }
    if (s.archivos + s.saltados + s.habia >= kMaxArchivos || s.bytes + datos.size() > kMaxSacado) { s.err = "it holds too much: stopped to protect your disk"; return false; }
    const fs::path p = dir / ruta(nombre);
    std::error_code ec;
    if (carpeta) { fs::create_directories(p, ec); return true; }
    fs::create_directories(p.parent_path(), ec);
    if (fs::is_directory(p, ec)) { s.saltar(nombre, "there's a folder with that name"); return true; }
    if (!reemplazar && fs::exists(fs::symlink_status(p, ec))) { ++s.habia; return true; }
    if (!escribir_archivo(p, datos)) { s.saltar(nombre, "couldn't be written"); return true; }
#if !defined(_WIN32)
    if (ejecutable) fs::permissions(p, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
#else
    (void) ejecutable;
#endif
    ++s.archivos;
    s.bytes += datos.size();
    return true;
}

inline Sacado sacar_zip(const std::string & z, const fs::path & dir, bool reemplazar) {
    Sacado s;
    if (z.size() < 22) { s.err = "the zip is cut or damaged"; return s; }
    size_t fin = z.size() - 22;
    const size_t tope = fin > 65536 ? fin - 65536 : 0;
    while (fin > tope && z.compare(fin, 4, "PK\5\6", 4) != 0) --fin;
    if (z.compare(fin, 4, "PK\5\6", 4) != 0) { s.err = "the zip is cut or damaged (its index is missing)"; return s; }
    const uint32_t cuantos = g16(z, fin + 10);
    size_t i = g32(z, fin + 16);
    if (i == 0xFFFFFFFFu || cuantos == 0xFFFFu) { s.err = "it's a zip64 (huge): open it with the terminal (tar -xf, or Expand-Archive in Windows)"; return s; }
    uint32_t k = 0;
    for (; k < cuantos && i + 46 <= z.size() && z.compare(i, 4, "PK\1\2", 4) == 0; ++k) {
        const uint32_t hecho = g16(z, i + 4), banderas = g16(z, i + 8), metodo = g16(z, i + 10), suma = g32(z, i + 16), dentro = g32(z, i + 20), fuera = g32(z, i + 24);
        const uint32_t ln = g16(z, i + 28), le = g16(z, i + 30), lc = g16(z, i + 32), atrib = g32(z, i + 38);
        const size_t sitio = g32(z, i + 42);
        if (i + 46 + ln > z.size()) break;
        const std::string nombre = nombre_de_dentro(z.substr(i + 46, ln));
        i += (size_t) 46 + ln + le + lc;
        const uint32_t modo = hecho >> 8 == 3 ? atrib >> 16 : 0;
        if ((modo & 0170000) == 0120000) { s.saltar(nombre, "it's a link"); continue; }
        if (!nombre.empty() && nombre.back() == '/') { if (!escribir_sacado(dir, nombre, "", true, false, reemplazar, s)) return s; continue; }
        if (banderas & 1) { s.saltar(nombre, "it has a password"); continue; }
        const size_t a = sitio + 30 + g16(z, sitio + 26) + g16(z, sitio + 28);
        if (sitio + 30 > z.size() || z.compare(sitio, 4, "PK\3\4", 4) != 0 || a > z.size() || dentro > z.size() - a) { s.saltar(nombre, "damaged"); continue; }
        std::string datos;
        if (metodo == 0 && dentro == fuera) datos.assign(z, a, dentro);
        else if (metodo != 8) { s.saltar(nombre, "a compression I don't know"); continue; }
        else if (!inflar(z.data() + a, dentro, fuera, datos)) { s.saltar(nombre, fuera > kMaxAbrir ? "too big to open here" : "damaged"); continue; }
        if (crc32((const uint8_t *) datos.data(), datos.size()) != suma) { s.saltar(nombre, "damaged"); continue; }
        if (!escribir_sacado(dir, nombre, datos, false, (modo & 0111) != 0, reemplazar, s)) return s;
    }
    if (k < cuantos) s.err = "the zip is damaged: part of its index is missing";
    return s;
}

// Lo que lleva dentro un .gz.
inline bool abrir_gzip(const std::string & g, std::string & datos, std::string & err) {
    err = "the gzip is cut or damaged";
    if (g.size() < 18 || (uint8_t) g[0] != 0x1f || (uint8_t) g[1] != 0x8b || g[2] != 8) return false;
    size_t i = 10;
    const uint8_t f = (uint8_t) g[3];
    if (f & 4) i += 2 + (size_t) g16(g, i);                        // campo extra
    if (f & 8) { while (i < g.size() && g[i]) ++i; ++i; }   // nombre
    if (f & 16) { while (i < g.size() && g[i]) ++i; ++i; }  // comentario
    if (f & 2) i += 2;                                      // crc de la cabecera
    if (i + 8 > g.size()) return false;
    const uint64_t fuera = g32(g, g.size() - 4);
    if (fuera > kMaxAbrir && fuera / 1040 <= g.size()) { err = "it's too big to open here (more than 2 GB): open it with the terminal (tar -xf, or gzip -d)"; return false; }
    if (!inflar(g.data() + i, g.size() - i - 8, fuera, datos) || crc32((const uint8_t *) datos.data(), datos.size()) != g32(g, g.size() - 8)) return false;
    err.clear();
    return true;
}

inline Sacado sacar_tar(const std::string & t, const fs::path & dir, bool reemplazar) {
    Sacado s;
    std::string largo;  // el nombre, si vino aparte (GNU «L» o pax «path=»)
    bool acabado = false;
    size_t i = 0;
    while (i + 512 <= t.size()) {
        if (t[i] == 0) { acabado = true; break; }  // bloque vacío: fin
        const auto campo = [&](size_t d, size_t n) { return std::string(t.data() + i + d, strnlen(t.data() + i + d, n)); };
        unsigned mia = 0;
        for (size_t k = 0; k < 512; ++k) mia += k >= 148 && k < 156 ? (unsigned) ' ' : (unsigned char) t[i + k];
        if (std::strtoul(campo(148, 8).c_str(), nullptr, 8) != mia) { s.err = s.archivos ? "the tar is damaged from the middle on" : "the tar is damaged"; return s; }
        const uint64_t n = std::strtoull(campo(124, 12).c_str(), nullptr, 8);
        const char tipo = t[i + 156];
        const unsigned long modo = std::strtoul(campo(100, 8).c_str(), nullptr, 8);
        std::string nombre = campo(0, 100);
        if (const std::string pre = campo(345, 155); t.compare(i + 257, 6, std::string("ustar\0", 6)) == 0 && !pre.empty()) nombre = pre + "/" + nombre;
        i += 512;
        if (n > t.size() - i) { s.err = "the tar is cut: the last files are missing"; return s; }
        const size_t sitio = i;
        i += (size_t) ((n + 511) / 512 * 512);
        if (tipo == 'L') { largo = std::string(t.data() + sitio, strnlen(t.data() + sitio, (size_t) n)); continue; }
        if (tipo == 'x') {  // pax: líneas «LARGO clave=valor\n»
            for (size_t p = sitio; p < sitio + n;) {
                const size_t l = std::strtoul(t.c_str() + p, nullptr, 10), esp = t.find(' ', p);
                if (l == 0 || l > sitio + n - p || esp >= p + l) break;
                const std::string kv = t.substr(esp + 1, p + l - esp - 2);
                if (empieza(kv, "path=")) largo = kv.substr(5);
                p += l;
            }
            continue;
        }
        if (tipo == 'g' || tipo == 'K') continue;
        if (!largo.empty()) { nombre = largo; largo.clear(); }
        nombre = nombre_de_dentro(nombre);
        const bool carpeta = tipo == '5' || (!nombre.empty() && nombre.back() == '/');
        if (!carpeta && tipo != '0' && tipo != 0 && tipo != '7') { s.saltar(nombre, "it's a link"); continue; }
        if (!escribir_sacado(dir, nombre, carpeta ? std::string() : t.substr(sitio, (size_t) n), carpeta, (modo & 0111) != 0, reemplazar, s)) return s;
    }
    if (!acabado && s.archivos == 0 && s.err.empty()) s.err = "the tar is empty or damaged";
    return s;
}

// Abre cualquiera de los formatos, por lo que lleva dentro.  Un .gz suelto da un archivo; los demás, una carpeta.
inline Sacado sacar(const fs::path & entrada, const fs::path & dir, bool reemplazar) {
    Sacado s;
    std::error_code ec;
    const uint64_t n = (uint64_t) fs::file_size(entrada, ec);
    if (ec) { s.err = "couldn't read " + ruta_txt(entrada); return s; }
    if (n > kMaxAbrir) { s.err = "it's too big to open here (more than 2 GB): open it with the terminal (tar -xf)"; return s; }
    std::string datos;
    if (!leer_archivo(entrada, datos)) { s.err = "couldn't read " + ruta_txt(entrada); return s; }
    const auto es_tar = [](const std::string & t) { return t.size() >= 512 && t.compare(257, 5, "ustar") == 0; };
    const std::string nombre = minus(ruta_txt(entrada.filename()));
    if (empieza(datos, "PK")) return sacar_zip(datos, dir, reemplazar);
    if (empieza(datos, "\x1f\x8b")) {
        std::string d;
        if (!abrir_gzip(datos, d, s.err)) return s;
        if (es_tar(d) || acaba(nombre, ".tar.gz") || acaba(nombre, ".tgz")) return sacar_tar(d, dir, reemplazar);
        std::string base = ruta_txt(entrada.filename());
        base = acaba(minus(base), ".gz") ? base.substr(0, base.size() - 3) : base + ".out";
        escribir_sacado(dir, base, d, false, false, reemplazar, s);
        return s;
    }
    if (es_tar(datos) || acaba(nombre, ".tar")) return sacar_tar(datos, dir, reemplazar);
    s.err = "I don't know this format (I open .zip, .gz, .tar and .tar.gz)";
    return s;
}

}  // namespace archivo
}  // namespace cece
