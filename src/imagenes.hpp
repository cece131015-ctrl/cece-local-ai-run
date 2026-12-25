// imagenes.hpp - 🖼 Imágenes que el usuario enseña al modelo: de qué tipo son, dónde se guardan y cómo llegan por las API
// (data URL / base64).  Solo depende de util.hpp: lo usan la API, el chat y el panel.
#pragma once

#include "util.hpp"

#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace cece::adjuntos {

// Tipo de imagen por sus primeros bytes ("" si no es una imagen conocida).
inline std::string mime(const std::string & d) {
    auto es = [&](const char * m, size_t n, size_t desde = 0) { return d.size() >= desde + n && d.compare(desde, n, m, n) == 0; };
    if (es("\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (es("\xFF\xD8\xFF", 3)) return "image/jpeg";
    if (es("GIF87a", 6) || es("GIF89a", 6)) return "image/gif";
    if (es("RIFF", 4) && es("WEBP", 4, 8)) return "image/webp";
    if (es("BM", 2) && d.size() > 26) return "image/bmp";
    return "";
}

// ¿Lo puede leer el motor local (llama.cpp con stb)?  WebP no: hay que convertirla.
inline bool legible_en_local(const std::string & tipo) { return !tipo.empty() && tipo != "image/webp"; }

inline const char * extension(const std::string & tipo) {
    if (tipo == "image/png") return ".png";
    if (tipo == "image/jpeg") return ".jpg";
    if (tipo == "image/gif") return ".gif";
    if (tipo == "image/webp") return ".webp";
    if (tipo == "image/bmp") return ".bmp";
    return ".bin";
}

inline fs::path carpeta() { return carpeta_usuario() / "adjuntos"; }

// Guarda los bytes de una imagen en la carpeta de adjuntos (el mismo contenido, el mismo archivo).  "" si falla.
inline std::string guardar_imagen(const std::string & datos) {
    const std::string tipo = mime(datos);
    if (tipo.empty()) return "";
    uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : datos) h = (h ^ c) * 1099511628211ULL;
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    const fs::path f = carpeta() / ruta(fmt("img-%016llx", (unsigned long long) h) + extension(tipo));
    if (fs::exists(f, ec) && fs::file_size(f, ec) == datos.size()) return ruta_txt(f);
    return escribir_archivo(f, datos) ? ruta_txt(f) : std::string();
}

// 🎥 Lo que el modelo ve en directo vive solo en la memoria («mem:12»): ni en el disco ni en el chat.  Las últimas 12.
struct EnMemoria {
    std::mutex mu;
    std::map<std::string, std::string> datos;
    std::deque<std::string> orden;
    uint64_t n = 0;
    static EnMemoria & una() {
        static EnMemoria m;
        return m;
    }
};
inline bool es_memoria(const std::string & f) { return empieza(f, "mem:"); }
inline std::string en_memoria(std::string datos) {
    EnMemoria & m = EnMemoria::una();
    std::lock_guard<std::mutex> l(m.mu);
    const std::string id = "mem:" + std::to_string(++m.n);
    m.datos[id] = std::move(datos);
    m.orden.push_back(id);
    while (m.orden.size() > 12) { m.datos.erase(m.orden.front()); m.orden.pop_front(); }
    return id;
}
// Los bytes de una imagen, esté donde esté.
inline bool leer_imagen(const std::string & f, std::string & datos) {
    if (!es_memoria(f)) return leer_archivo(ruta(f), datos);
    EnMemoria & m = EnMemoria::una();
    std::lock_guard<std::mutex> l(m.mu);
    const auto it = m.datos.find(f);
    if (it == m.datos.end()) return false;
    datos = it->second;
    return true;
}
inline bool existe_imagen(const std::string & f) {
    if (es_memoria(f)) { std::string d; return leer_imagen(f, d); }
    std::error_code ec;
    return fs::exists(ruta(f), ec);
}

inline bool es_captura(const std::string & ruta_imagen) {
    if (es_memoria(ruta_imagen)) return true;
    const std::string n = ruta_txt(ruta(ruta_imagen).filename());
    return empieza(n, "pantalla-") || empieza(n, "captura-");
}

// Base64 (también la variante «URL», y con saltos de línea) → bytes.  Vacío si no es base64.
inline std::string desde_base64(const std::string & b) {
    auto val = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    std::string r;
    r.reserve(b.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (unsigned char c : b) {
        if (c == '=') break;
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') continue;
        const int v = val(c);
        if (v < 0) return "";
        acc = (acc << 6) | (uint32_t) v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            r += (char) ((acc >> bits) & 0xFF);
        }
    }
    return r;
}

// 🎬 Un vídeo de una API (sus bytes) → fotogramas y el texto que los explica.  Lo pone video.hpp.
inline bool (*g_video_de_bytes)(const std::string & datos, std::string & texto, std::vector<std::string> & imagenes) = nullptr;

// Una imagen de una API: «data:image/png;base64,....» o base64 suelto → guardada en adjuntos.  "" si no es una imagen.
// (Las URL http(s) no se descargan: el servidor no sale a internet por su cuenta.)
inline std::string imagen_de_api(const std::string & url_o_b64) {
    std::string b = url_o_b64;
    if (empieza(b, "data:")) {
        const size_t coma = b.find(',');
        if (coma == std::string::npos || b.substr(0, coma).find(";base64") == std::string::npos) return "";
        b = b.substr(coma + 1);
    } else if (empieza(b, "http://") || empieza(b, "https://")) {
        return "";
    }
    return guardar_imagen(desde_base64(b));
}

}  // namespace cece::adjuntos
