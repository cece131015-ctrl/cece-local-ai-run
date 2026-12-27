// equipo.hpp - 🖥️ Control del equipo para el modo agente: ver la pantalla, mover el ratón, escribir con el teclado, ver y
// enfocar ventanas y abrir apps, archivos o webs.  Windows, macOS y Linux (X11; en Wayland, con grim y ydotool).
//
// Sin dependencias al compilar: en macOS y Linux las bibliotecas del sistema se abren al usarlas (dlopen), así el programa
// arranca igual en un equipo sin pantalla.  Lo que el sistema protege (en macOS: Accesibilidad y Grabación de pantalla)
// no se salta: si falta el permiso, se dice cómo darlo.
//
// Coordenadas: las de la última captura (la imagen que ve el modelo, reducida).  Se pasan solas a las de la pantalla.
#pragma once

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <array>
#include <vector>

#if defined(_WIN32)
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>
#  if defined(_MSC_VER)
#    pragma comment(lib, "user32.lib")
#    pragma comment(lib, "gdi32.lib")
#    pragma comment(lib, "shell32.lib")
#  endif
#else
#  include <dlfcn.h>
#  include <sys/wait.h>
#  include <unistd.h>
#endif

#if !defined(CECE_EQUIPO_SIN_STB)
#  define STB_IMAGE_STATIC
#  define STB_IMAGE_IMPLEMENTATION
#  define STBI_ONLY_PNG
#  define STBI_ONLY_JPEG
#  define STBI_ONLY_BMP
#  define STBI_ONLY_PNM
#  if defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wunused-function"
#  endif
#  include <stb/stb_image.h>
#  if defined(__GNUC__)
#    pragma GCC diagnostic pop
#  endif
#endif

namespace cece::equipo {

// ------------------------------------------------------------------ imagen y PNG

struct Imagen {
    int ancho = 0, alto = 0;
    std::vector<uint8_t> rgb;  // ancho·alto·3
};

// Reduce la imagen para que su lado mayor no pase de `lado` (media de cada caja de píxeles: el texto se sigue leyendo).
inline Imagen reducir(const Imagen & a, int lado) {
    if (a.ancho <= 0 || a.alto <= 0 || std::max(a.ancho, a.alto) <= lado) return a;
    const double f = (double) lado / std::max(a.ancho, a.alto);
    Imagen b;
    b.ancho = std::max(1, (int) std::lround(a.ancho * f));
    b.alto = std::max(1, (int) std::lround(a.alto * f));
    b.rgb.resize((size_t) b.ancho * b.alto * 3);
    for (int y = 0; y < b.alto; ++y) {
        const int y0 = (int) ((int64_t) y * a.alto / b.alto), y1 = std::max(y0 + 1, (int) ((int64_t) (y + 1) * a.alto / b.alto));
        for (int x = 0; x < b.ancho; ++x) {
            const int x0 = (int) ((int64_t) x * a.ancho / b.ancho), x1 = std::max(x0 + 1, (int) ((int64_t) (x + 1) * a.ancho / b.ancho));
            uint32_t s[3] = {0, 0, 0}, n = 0;
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx) {
                    const uint8_t * p = &a.rgb[((size_t) yy * a.ancho + xx) * 3];
                    s[0] += p[0]; s[1] += p[1]; s[2] += p[2];
                    ++n;
                }
            uint8_t * q = &b.rgb[((size_t) y * b.ancho + x) * 3];
            for (int c = 0; c < 3; ++c) q[c] = (uint8_t) ((s[c] + n / 2) / n);
        }
    }
    return b;
}

// 🖼 Una foto en JPEG (básico, sin submuestreo de color): lo que se manda por internet pesa unas diez veces menos que en PNG.
inline std::vector<uint8_t> jpeg(const Imagen & im, int calidad = 85) {
    static const uint8_t zz[64] = {0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
                                   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};
    static const uint8_t ql[64] = {16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
                                   18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99};
    static const uint8_t qc[64] = {17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
                                   99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99};
    // Las tablas de Huffman de siempre (anexo K del estándar): cuántos códigos hay de cada largo y sus valores.
    static const uint8_t dcl_n[16] = {0, 1, 5, 1, 1, 1, 1, 1, 1}, dcc_n[16] = {0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    static const uint8_t dc_v[12] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11};
    static const uint8_t acl_n[16] = {0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d}, acc_n[16] = {0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77};
    static const uint8_t acl_v[162] = {
        0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1,
        0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37,
        0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a,
        0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
        0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3,
        0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
    static const uint8_t acc_v[162] = {
        0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1,
        0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36,
        0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
        0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
        0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca,
        0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa};
    struct Tabla { uint16_t cod[256] = {}; uint8_t lar[256] = {}; };
    const auto tabla = [](const uint8_t * n, const uint8_t * v) {
        Tabla t;
        uint16_t c = 0;
        for (int l = 0, k = 0; l < 16; ++l, c = (uint16_t) (c << 1))
            for (int i = 0; i < n[l]; ++i, ++k) { t.cod[v[k]] = c++; t.lar[v[k]] = (uint8_t) (l + 1); }
        return t;
    };
    static const Tabla t_dc[2] = {tabla(dcl_n, dc_v), tabla(dcc_n, dc_v)}, t_ac[2] = {tabla(acl_n, acl_v), tabla(acc_n, acc_v)};
    std::vector<uint8_t> o;
    if (im.ancho <= 0 || im.alto <= 0 || im.ancho > 65500 || im.alto > 65500) return o;
    const int q = std::clamp(calidad, 1, 100), esc = q < 50 ? 5000 / q : 200 - 2 * q;
    int cuant[2][64];
    for (int i = 0; i < 64; ++i) {
        cuant[0][i] = std::clamp((ql[i] * esc + 50) / 100, 1, 255);
        cuant[1][i] = std::clamp((qc[i] * esc + 50) / 100, 1, 255);
    }
    const auto dos = [&](int v) { o.push_back((uint8_t) (v >> 8)); o.push_back((uint8_t) v); };
    o = {0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0};
    for (int t = 0; t < 2; ++t) {
        o.push_back(0xFF); o.push_back(0xDB); dos(67); o.push_back((uint8_t) t);
        for (int i = 0; i < 64; ++i) o.push_back((uint8_t) cuant[t][zz[i]]);
    }
    o.push_back(0xFF); o.push_back(0xC0); dos(17); o.push_back(8); dos(im.alto); dos(im.ancho); o.push_back(3);
    for (int c = 0; c < 3; ++c) { o.push_back((uint8_t) (c + 1)); o.push_back(0x11); o.push_back(c ? 1 : 0); }
    const auto dht = [&](int id, const uint8_t * n, const uint8_t * v, int total) {
        o.push_back(0xFF); o.push_back(0xC4); dos(19 + total); o.push_back((uint8_t) id);
        o.insert(o.end(), n, n + 16);
        o.insert(o.end(), v, v + total);
    };
    dht(0x00, dcl_n, dc_v, 12); dht(0x10, acl_n, acl_v, 162); dht(0x01, dcc_n, dc_v, 12); dht(0x11, acc_n, acc_v, 162);
    o.push_back(0xFF); o.push_back(0xDA); dos(12); o.push_back(3);
    for (int c = 0; c < 3; ++c) { o.push_back((uint8_t) (c + 1)); o.push_back(c ? 0x11 : 0x00); }
    o.push_back(0); o.push_back(63); o.push_back(0);
    uint32_t acc = 0;
    int nb = 0;
    const auto bits = [&](uint32_t v, int n) {  // (nunca más de 16 a la vez)
        acc = (acc << n) | (v & ((1u << n) - 1));
        nb += n;
        while (nb >= 8) {
            const uint8_t x = (uint8_t) (acc >> (nb - 8));
            o.push_back(x);
            if (x == 0xFF) o.push_back(0);
            nb -= 8;
        }
    };
    static const auto cosenos = [] {
        std::array<float, 64> c{};
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x) c[(size_t) (u * 8 + x)] = (float) (std::cos((2 * x + 1) * u * 3.14159265358979323846 / 16) * (u ? 0.5 : 0.35355339059327373));
        return c;
    }();
    int antes[3] = {0, 0, 0};
    for (int by = 0; by < im.alto; by += 8)
        for (int bx = 0; bx < im.ancho; bx += 8) {
            float p[3][64];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const uint8_t * s = &im.rgb[((size_t) std::min(by + y, im.alto - 1) * im.ancho + std::min(bx + x, im.ancho - 1)) * 3];
                    const float r = s[0], g = s[1], b = s[2];
                    p[0][y * 8 + x] = 0.299f * r + 0.587f * g + 0.114f * b - 128;
                    p[1][y * 8 + x] = -0.168736f * r - 0.331264f * g + 0.5f * b;
                    p[2][y * 8 + x] = 0.5f * r - 0.418688f * g - 0.081312f * b;
                }
            for (int c = 0; c < 3; ++c) {
                float t[64], f[64];
                for (int y = 0; y < 8; ++y)
                    for (int u = 0; u < 8; ++u) {
                        float v = 0;
                        for (int x = 0; x < 8; ++x) v += p[c][y * 8 + x] * cosenos[(size_t) (u * 8 + x)];
                        t[y * 8 + u] = v;
                    }
                for (int u = 0; u < 8; ++u)
                    for (int w = 0; w < 8; ++w) {
                        float v = 0;
                        for (int y = 0; y < 8; ++y) v += t[y * 8 + u] * cosenos[(size_t) (w * 8 + y)];
                        f[w * 8 + u] = v;
                    }
                const int k = c ? 1 : 0;
                int co[64];
                for (int i = 0; i < 64; ++i) co[i] = (int) std::lround(f[zz[i]] / (float) cuant[k][zz[i]]);
                const auto largo = [](int v) { int n = 0; for (v = std::abs(v); v; v >>= 1) ++n; return n; };
                const auto valor = [&](int v, int n) { if (n) bits((uint32_t) (v < 0 ? v + (1 << n) - 1 : v), n); };
                const int dif = co[0] - antes[c], nd = largo(dif);
                antes[c] = co[0];
                bits(t_dc[k].cod[nd], t_dc[k].lar[nd]);
                valor(dif, nd);
                int fin = 63, ceros = 0;
                while (fin > 0 && co[fin] == 0) --fin;
                for (int i = 1; i <= fin; ++i) {
                    if (co[i] == 0) { ++ceros; continue; }
                    for (; ceros > 15; ceros -= 16) bits(t_ac[k].cod[0xF0], t_ac[k].lar[0xF0]);
                    const int n = std::min(10, largo(co[i])), s = (ceros << 4) | n;
                    bits(t_ac[k].cod[s], t_ac[k].lar[s]);
                    valor(co[i], n);
                    ceros = 0;
                }
                if (fin < 63) bits(t_ac[k].cod[0], t_ac[k].lar[0]);
            }
        }
    if (nb > 0) bits(0x7F, 8 - nb);
    o.push_back(0xFF); o.push_back(0xD9);
    return o;
}

namespace detalle {

inline uint32_t crc32(const uint8_t * d, size_t n, uint32_t c = 0) {
    static uint32_t t[256];
    static std::once_flag una;
    std::call_once(una, [] {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t k = i;
            for (int j = 0; j < 8; ++j) k = (k & 1) ? 0xEDB88320u ^ (k >> 1) : k >> 1;
            t[i] = k;
        }
    });
    c = ~c;
    for (size_t i = 0; i < n; ++i) c = t[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}

// Deflate sencillo (bloque único con códigos de Huffman fijos y LZ77 con tabla hash): las capturas de pantalla tienen
// mucho color plano y se quedan en una fracción de su tamaño.
struct Bits {
    std::vector<uint8_t> & o;
    uint32_t acc = 0;
    int n = 0;
    explicit Bits(std::vector<uint8_t> & out) : o(out) {}
    void poner(uint32_t v, int bits) {  // bits menos significativos primero
        acc |= v << n;
        n += bits;
        while (n >= 8) { o.push_back((uint8_t) acc); acc >>= 8; n -= 8; }
    }
    void huffman(uint32_t codigo, int bits) {  // los códigos de Huffman van del bit más alto al más bajo
        uint32_t r = 0;
        for (int i = 0; i < bits; ++i) r |= ((codigo >> i) & 1u) << (bits - 1 - i);
        poner(r, bits);
    }
    void cerrar() { if (n > 0) o.push_back((uint8_t) acc); acc = 0; n = 0; }
};

inline void literal(Bits & b, int v) {
    if (v < 144) b.huffman(0x30 + v, 8);
    else if (v < 256) b.huffman(0x190 + v - 144, 9);
    else if (v < 280) b.huffman(v - 256, 7);
    else b.huffman(0xC0 + v - 280, 8);
}

// (`ultimo`=false: detrás van más trozos; termina en un byte entero, con un bloque vacío, para poder poner el siguiente a continuación)
inline void deflate(const uint8_t * d, size_t n, std::vector<uint8_t> & o, bool ultimo = true) {
    static const uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    Bits b(o);
    b.poner(ultimo ? 1 : 0, 1);  // ¿último bloque?
    b.poner(1, 2);  // Huffman fijo
    const int kHash = 1 << 15, kVentana = 32768, kCadena = 24;
    std::vector<int32_t> cabeza((size_t) kHash, -1), previo(n, -1);
    auto hash = [&](size_t i) { return (int) (((uint32_t) d[i] * 506832829u ^ (uint32_t) d[i + 1] * 2654435761u ^ (uint32_t) d[i + 2] * 40503u) >> 17) & (kHash - 1); };
    size_t i = 0;
    while (i < n) {
        int mejor = 0, dist = 0;
        if (i + 3 <= n) {
            const int h = hash(i);
            int c = cabeza[(size_t) h], vueltas = 0;
            const size_t tope = std::min<size_t>(258, n - i);
            while (c >= 0 && (int64_t) i - c <= kVentana && vueltas++ < kCadena) {
                size_t l = 0;
                while (l < tope && d[(size_t) c + l] == d[i + l]) ++l;
                if ((int) l > mejor) { mejor = (int) l; dist = (int) (i - (size_t) c); if (l == tope) break; }
                c = previo[(size_t) c];
            }
            previo[i] = cabeza[(size_t) h];
            cabeza[(size_t) h] = (int32_t) i;
        }
        if (mejor >= 3) {
            int k = 28;
            while (lbase[k] > mejor) --k;
            literal(b, 257 + k);
            if (lext[k]) b.poner((uint32_t) (mejor - lbase[k]), lext[k]);
            int q = 29;
            while (dbase[q] > dist) --q;
            b.huffman((uint32_t) q, 5);
            if (dext[q]) b.poner((uint32_t) (dist - dbase[q]), dext[q]);
            for (size_t j = i + 1; j < i + (size_t) mejor && j + 3 <= n; ++j) {  // (también en la tabla lo que se saltó)
                const int h = hash(j);
                previo[j] = cabeza[(size_t) h];
                cabeza[(size_t) h] = (int32_t) j;
            }
            i += (size_t) mejor;
        } else {
            literal(b, d[i]);
            ++i;
        }
    }
    literal(b, 256);
    if (!ultimo) b.poner(0, 3);
    b.cerrar();
    if (!ultimo) o.insert(o.end(), {0, 0, 0xFF, 0xFF});
}

inline void be32(std::vector<uint8_t> & o, uint32_t v) {
    o.push_back((uint8_t) (v >> 24)); o.push_back((uint8_t) (v >> 16)); o.push_back((uint8_t) (v >> 8)); o.push_back((uint8_t) v);
}

inline void trozo_png(std::vector<uint8_t> & o, const char * tipo, const std::vector<uint8_t> & datos) {
    be32(o, (uint32_t) datos.size());
    const size_t ini = o.size();
    o.insert(o.end(), tipo, tipo + 4);
    o.insert(o.end(), datos.begin(), datos.end());
    be32(o, crc32(o.data() + ini, o.size() - ini));
}

}  // namespace detalle

// PNG (RGB de 8 bits) de la imagen.
inline std::vector<uint8_t> png(const Imagen & im) {
    std::vector<uint8_t> o = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> h;
    detalle::be32(h, (uint32_t) im.ancho);
    detalle::be32(h, (uint32_t) im.alto);
    h.insert(h.end(), {8, 2, 0, 0, 0});
    detalle::trozo_png(o, "IHDR", h);
    // Filas con el filtro «arriba» (lo que no cambia de una fila a la siguiente se queda en ceros: comprime mucho mejor).
    const size_t fila = (size_t) im.ancho * 3;
    std::vector<uint8_t> crudo;
    crudo.reserve((fila + 1) * (size_t) im.alto);
    for (int y = 0; y < im.alto; ++y) {
        crudo.push_back(y == 0 ? 0 : 2);
        const uint8_t * p = &im.rgb[(size_t) y * fila];
        if (y == 0) crudo.insert(crudo.end(), p, p + fila);
        else for (size_t x = 0; x < fila; ++x) crudo.push_back((uint8_t) (p[x] - p[x - fila]));
    }
    std::vector<uint8_t> z = {0x78, 0x01};
    detalle::deflate(crudo.data(), crudo.size(), z);
    uint32_t a = 1, b = 0;
    for (uint8_t c : crudo) { a = (a + c) % 65521; b = (b + a) % 65521; }
    detalle::be32(z, (b << 16) | a);
    detalle::trozo_png(o, "IDAT", z);
    detalle::trozo_png(o, "IEND", {});
    return o;
}

inline std::string base64(const std::vector<uint8_t> & d) {
    static const char * t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    o.reserve((d.size() + 2) / 3 * 4);
    for (size_t i = 0; i < d.size(); i += 3) {
        const uint32_t v = (uint32_t) d[i] << 16 | (i + 1 < d.size() ? (uint32_t) d[i + 1] << 8 : 0) | (i + 2 < d.size() ? d[i + 2] : 0);
        o += t[(v >> 18) & 63];
        o += t[(v >> 12) & 63];
        o += i + 1 < d.size() ? t[(v >> 6) & 63] : '=';
        o += i + 2 < d.size() ? t[v & 63] : '=';
    }
    return o;
}

// BMP (24 o 32 bits) y PPM (P6): lo que dan `screencapture -t bmp` en macOS y `grim -t ppm` en Wayland.
inline bool leer_bmp(const std::vector<uint8_t> & f, Imagen & im) {
    if (f.size() < 54 || f[0] != 'B' || f[1] != 'M') return false;
    auto u32 = [&](size_t i) { return (uint32_t) f[i] | (uint32_t) f[i + 1] << 8 | (uint32_t) f[i + 2] << 16 | (uint32_t) f[i + 3] << 24; };
    const uint32_t off = u32(10);
    const int32_t w = (int32_t) u32(18), h = (int32_t) u32(22);
    const int bpp = f[28] | f[29] << 8;
    if (w <= 0 || h == 0 || (bpp != 24 && bpp != 32)) return false;
    const int alto = std::abs(h), bytes = bpp / 8;
    const size_t fila = ((size_t) w * bytes + 3) & ~(size_t) 3;
    if (off + fila * (size_t) alto > f.size()) return false;
    im.ancho = w;
    im.alto = alto;
    im.rgb.resize((size_t) w * alto * 3);
    for (int y = 0; y < alto; ++y) {
        const uint8_t * p = &f[off + fila * (size_t) (h > 0 ? alto - 1 - y : y)];
        uint8_t * q = &im.rgb[(size_t) y * w * 3];
        for (int x = 0; x < w; ++x) { q[3 * x] = p[bytes * x + 2]; q[3 * x + 1] = p[bytes * x + 1]; q[3 * x + 2] = p[bytes * x]; }
    }
    return true;
}

inline bool leer_ppm(const std::vector<uint8_t> & f, Imagen & im) {
    size_t i = 0;
    auto palabra = [&]() {
        std::string s;
        while (i < f.size()) {
            if (f[i] == '#') { while (i < f.size() && f[i] != '\n') ++i; continue; }
            if (isspace(f[i])) { if (!s.empty()) break; ++i; continue; }
            s += (char) f[i++];
        }
        return s;
    };
    if (palabra() != "P6") return false;
    const int w = std::atoi(palabra().c_str()), h = std::atoi(palabra().c_str()), mx = std::atoi(palabra().c_str());
    ++i;
    if (w <= 0 || h <= 0 || mx != 255 || i + (size_t) w * h * 3 > f.size()) return false;
    im.ancho = w;
    im.alto = h;
    im.rgb.assign(f.begin() + (long) i, f.begin() + (long) (i + (size_t) w * h * 3));
    return true;
}

#if !defined(CECE_EQUIPO_SIN_STB)
// PNG, BMP o PPM (lo que den las herramientas de captura del sistema).
inline bool leer_imagen(const std::vector<uint8_t> & f, Imagen & im) {
    int w = 0, h = 0, c = 0;
    unsigned char * p = stbi_load_from_memory(f.data(), (int) f.size(), &w, &h, &c, 3);
    if (!p) return leer_bmp(f, im) || leer_ppm(f, im);
    im.ancho = w;
    im.alto = h;
    im.rgb.assign(p, p + (size_t) w * h * 3);
    stbi_image_free(p);
    return w > 0 && h > 0;
}
#else
inline bool leer_imagen(const std::vector<uint8_t> & f, Imagen & im) { return leer_bmp(f, im) || leer_ppm(f, im); }
#endif

// ------------------------------------------------------------------ estado y utilidades

struct Ventana {
    uint64_t id = 0;
    std::string titulo, app;
    int x = 0, y = 0, ancho = 0, alto = 0;  // en coordenadas de pantalla (las de entrada)
    bool activa = false;
};

struct Estado {
    std::mutex mu;
    // Tamaño de la pantalla en las coordenadas de entrada (píxeles; puntos en macOS) y de la última captura enviada.
    int pant_w = 0, pant_h = 0, cap_w = 0, cap_h = 0;
    std::string error;
};
inline Estado & estado() {
    static Estado e;
    return e;
}

// De la captura (lo que ve el modelo) a la pantalla, y al revés.
inline void a_pantalla(int & x, int & y) {
    Estado & e = estado();
    if (e.cap_w > 0 && e.cap_h > 0 && e.pant_w > 0 && e.pant_h > 0) {
        x = (int) std::lround((double) x * e.pant_w / e.cap_w);
        y = (int) std::lround((double) y * e.pant_h / e.cap_h);
    }
}
inline void a_captura(int & x, int & y) {
    Estado & e = estado();
    if (e.cap_w > 0 && e.cap_h > 0 && e.pant_w > 0 && e.pant_h > 0) {
        x = (int) std::lround((double) x * e.cap_w / e.pant_w);
        y = (int) std::lround((double) y * e.cap_h / e.pant_h);
    }
}

inline std::vector<std::string> partir_teclas(const std::string & combo) {
    std::vector<std::string> v;
    std::string t;
    for (char c : combo) {
        if ((c == '+' && !t.empty()) || c == ' ') { if (!t.empty()) v.push_back(t); t.clear(); continue; }
        t += (char) std::tolower((unsigned char) c);
    }
    if (!t.empty()) v.push_back(t);
    return v;
}
inline bool es_modificador(const std::string & k) {
    return k == "ctrl" || k == "control" || k == "alt" || k == "option" || k == "opcion" || k == "shift" || k == "mayus" ||
           k == "super" || k == "win" || k == "windows" || k == "cmd" || k == "command" || k == "meta";
}

// UTF-8 → puntos de código.
inline std::vector<uint32_t> utf32(const std::string & s) {
    std::vector<uint32_t> o;
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = (uint8_t) s[i];
        uint32_t cp = 0;
        int n = 0;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
        else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
        else if ((c >> 3) == 30) { cp = c & 0x07; n = 4; }
        else { ++i; continue; }
        if (i + (size_t) n > s.size()) break;
        for (int k = 1; k < n; ++k) cp = (cp << 6) | ((uint8_t) s[i + (size_t) k] & 0x3F);
        o.push_back(cp);
        i += (size_t) n;
    }
    return o;
}

inline void dormir_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

#if !defined(_WIN32)
// Ejecuta una orden y devuelve su salida (para screencapture, grim, ydotool, osascript, xdg-open…).
inline int orden(const std::string & cmd, std::vector<uint8_t> * salida = nullptr) {
    FILE * f = popen((cmd + (salida ? "" : " >/dev/null") + " 2>/dev/null").c_str(), "r");
    if (!f) return -1;
    if (salida) {
        uint8_t b[65536];
        size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0) salida->insert(salida->end(), b, b + n);
    } else {
        char b[4096];
        while (fread(b, 1, sizeof b, f) > 0) {}
    }
    const int st = pclose(f);
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}
inline std::string comillas(const std::string & s) {
    std::string r = "'";
    for (char c : s) r += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return r + "'";
}
inline bool hay_programa(const char * nombre) { return orden(std::string("command -v ") + nombre) == 0; }
// Un archivo temporal de la carpeta temporal del usuario con esta extensión (vacío si no se pudo).
inline std::string temporal(const char * ext) {
    std::error_code ec;
    std::string base = std::filesystem::temp_directory_path(ec).string();
    if (ec || base.empty()) base = "/tmp";
    std::string plantilla = base + "/cece-captura-XXXXXX";
    std::vector<char> nombre(plantilla.begin(), plantilla.end());
    nombre.push_back('\0');
    const int fd = mkstemp(nombre.data());
    if (fd < 0) return "";
    close(fd);
    const std::string r = std::string(nombre.data()) + ext;
    std::rename(nombre.data(), r.c_str());
    return r;
}
// Captura con una orden que deja la imagen en el archivo (lo que va en {} es su ruta).
inline bool capturar_con(const std::string & plantilla, const char * ext, Imagen & im) {
    const std::string f = temporal(ext);
    if (f.empty()) return false;
    std::string cmd = plantilla;
    const size_t i = cmd.find("{}");
    if (i != std::string::npos) cmd.replace(i, 2, comillas(f));
    const int rc = orden(cmd);
    std::vector<uint8_t> d;
    {
        std::ifstream in(f, std::ios::binary);
        d.assign(std::istreambuf_iterator<char>(in), {});
    }
    std::remove(f.c_str());
    return rc == 0 && !d.empty() && leer_imagen(d, im);
}
#endif

// ================================================================== Windows
#if defined(_WIN32)

inline void iniciar() {
    static std::once_flag una;
    std::call_once(una, [] {
        // Píxeles de verdad (sin el escalado de Windows): así la captura y el ratón usan las mismas coordenadas.
        HMODULE u = GetModuleHandleW(L"user32.dll");
        using F = BOOL(WINAPI *)(HANDLE);
        if (auto f = u ? (F) (void *) GetProcAddress(u, "SetProcessDpiAwarenessContext") : nullptr) f((HANDLE) -4);  // PER_MONITOR_AWARE_V2
        else SetProcessDPIAware();
    });
}

inline bool disponible(std::string & por_que) {
    iniciar();
    por_que.clear();
    return true;
}

inline bool tamano(int & w, int & h) {
    iniciar();
    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    return w > 0 && h > 0;
}

inline bool capturar(Imagen & im, std::string & err) {
    iniciar();
    int w, h;
    if (!tamano(w, h)) { err = "I can't see the screen"; return false; }
    HDC pantalla = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(pantalla);
    HBITMAP bmp = CreateCompatibleBitmap(pantalla, w, h);
    HGDIOBJ antes = SelectObject(mem, bmp);
    const BOOL ok = BitBlt(mem, 0, 0, w, h, pantalla, 0, 0, SRCCOPY | CAPTUREBLT);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;  // de arriba abajo
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    std::vector<uint8_t> bgra((size_t) w * h * 4);
    const int filas = ok ? GetDIBits(mem, bmp, 0, (UINT) h, bgra.data(), &bi, DIB_RGB_COLORS) : 0;
    SelectObject(mem, antes);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, pantalla);
    if (filas != h) { err = "couldn't copy the screen"; return false; }
    im.ancho = w;
    im.alto = h;
    im.rgb.resize((size_t) w * h * 3);
    for (size_t i = 0, n = (size_t) w * h; i < n; ++i) {
        im.rgb[3 * i] = bgra[4 * i + 2];
        im.rgb[3 * i + 1] = bgra[4 * i + 1];
        im.rgb[3 * i + 2] = bgra[4 * i];
    }
    return true;
}

inline bool posicion(int & x, int & y) {
    iniciar();
    POINT p;
    if (!GetCursorPos(&p)) return false;
    x = p.x;
    y = p.y;
    return true;
}

inline bool mover(int x, int y) {
    iniciar();
    return SetCursorPos(x, y) != 0;
}

inline void boton_win(const std::string & boton, bool abajo) {
    INPUT in{};
    in.type = INPUT_MOUSE;
    if (boton == "derecho") in.mi.dwFlags = abajo ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
    else if (boton == "medio") in.mi.dwFlags = abajo ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
    else in.mi.dwFlags = abajo ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof in);
}

inline bool boton(const std::string & cual, bool abajo, int, int) {
    boton_win(cual, abajo);
    return true;
}

inline bool rueda(int dy, int dx) {
    iniciar();
    if (dy) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = (DWORD) (-dy * WHEEL_DELTA);  // positivo: hacia abajo
        SendInput(1, &in, sizeof in);
    }
    if (dx) {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_HWHEEL;
        in.mi.mouseData = (DWORD) (dx * WHEEL_DELTA);
        SendInput(1, &in, sizeof in);
    }
    return true;
}

inline bool escribir(const std::string & texto) {
    iniciar();
    std::vector<INPUT> v;
    for (uint32_t cp : utf32(texto)) {
        if (cp == '\r') continue;
        if (cp == '\n') {  // Intro de verdad (en muchas apps el carácter no basta)
            INPUT a{}, b{};
            a.type = b.type = INPUT_KEYBOARD;
            a.ki.wVk = b.ki.wVk = VK_RETURN;
            b.ki.dwFlags = KEYEVENTF_KEYUP;
            v.push_back(a);
            v.push_back(b);
            continue;
        }
        wchar_t u[2];
        int n = 1;
        if (cp >= 0x10000) { cp -= 0x10000; u[0] = (wchar_t) (0xD800 + (cp >> 10)); u[1] = (wchar_t) (0xDC00 + (cp & 0x3FF)); n = 2; }
        else u[0] = (wchar_t) cp;
        for (int k = 0; k < n; ++k) {
            INPUT a{}, b{};
            a.type = b.type = INPUT_KEYBOARD;
            a.ki.wScan = b.ki.wScan = (WORD) u[k];
            a.ki.dwFlags = KEYEVENTF_UNICODE;
            b.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
            v.push_back(a);
            v.push_back(b);
        }
    }
    for (size_t i = 0; i < v.size(); i += 64) {  // a trozos: algunas apps se pierden con miles de golpes de una vez
        SendInput((UINT) std::min<size_t>(64, v.size() - i), &v[i], sizeof(INPUT));
        dormir_ms(5);
    }
    return true;
}

inline int vk_de(const std::string & k, bool & extendida) {
    extendida = false;
    static const struct { const char * n; int vk; bool ext; } t[] = {
        {"enter", VK_RETURN, false}, {"return", VK_RETURN, false}, {"intro", VK_RETURN, false}, {"tab", VK_TAB, false},
        {"esc", VK_ESCAPE, false}, {"escape", VK_ESCAPE, false}, {"backspace", VK_BACK, false}, {"retroceso", VK_BACK, false},
        {"delete", VK_DELETE, true}, {"supr", VK_DELETE, true}, {"suprimir", VK_DELETE, true}, {"insert", VK_INSERT, true},
        {"space", VK_SPACE, false}, {"espacio", VK_SPACE, false}, {"up", VK_UP, true}, {"arriba", VK_UP, true},
        {"down", VK_DOWN, true}, {"abajo", VK_DOWN, true}, {"left", VK_LEFT, true}, {"izquierda", VK_LEFT, true},
        {"right", VK_RIGHT, true}, {"derecha", VK_RIGHT, true}, {"home", VK_HOME, true}, {"inicio", VK_HOME, true},
        {"end", VK_END, true}, {"fin", VK_END, true}, {"pageup", VK_PRIOR, true}, {"repag", VK_PRIOR, true},
        {"pagedown", VK_NEXT, true}, {"avpag", VK_NEXT, true}, {"ctrl", VK_CONTROL, false}, {"control", VK_CONTROL, false},
        {"alt", VK_MENU, false}, {"option", VK_MENU, false}, {"opcion", VK_MENU, false}, {"shift", VK_SHIFT, false},
        {"mayus", VK_SHIFT, false}, {"win", VK_LWIN, true}, {"windows", VK_LWIN, true}, {"super", VK_LWIN, true},
        {"cmd", VK_LWIN, true}, {"command", VK_LWIN, true}, {"meta", VK_LWIN, true}, {"capslock", VK_CAPITAL, false},
        {"printscreen", VK_SNAPSHOT, true}, {"menu", VK_APPS, true},
    };
    for (const auto & e : t) if (k == e.n) { extendida = e.ext; return e.vk; }
    if (k.size() >= 2 && k.size() <= 3 && k[0] == 'f') {
        const int n = std::atoi(k.c_str() + 1);
        if (n >= 1 && n <= 24) return VK_F1 + n - 1;
    }
    const auto u = utf32(k);
    if (u.size() == 1) {
        if (u[0] >= 'a' && u[0] <= 'z') return (int) (u[0] - 'a' + 'A');
        if (u[0] >= '0' && u[0] <= '9') return (int) u[0];
        const SHORT s = VkKeyScanW((WCHAR) u[0]);
        if (s != -1) return s & 0xFF;
    }
    return 0;
}

inline bool teclas(const std::string & combo, std::string & err) {
    iniciar();
    const auto ks = partir_teclas(combo);
    std::vector<INPUT> abajo, arriba;
    for (const auto & k : ks) {
        bool ext = false;
        const int vk = vk_de(k, ext);
        if (!vk) { err = "I don't know the key «" + k + "»"; return false; }
        INPUT a{};
        a.type = INPUT_KEYBOARD;
        a.ki.wVk = (WORD) vk;
        a.ki.dwFlags = ext ? KEYEVENTF_EXTENDEDKEY : 0;
        abajo.push_back(a);
        a.ki.dwFlags |= KEYEVENTF_KEYUP;
        arriba.insert(arriba.begin(), a);
    }
    abajo.insert(abajo.end(), arriba.begin(), arriba.end());
    if (!abajo.empty()) SendInput((UINT) abajo.size(), abajo.data(), sizeof(INPUT));
    return true;
}

inline std::string utf8_de(const wchar_t * w) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(n > 0 ? (size_t) n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

inline std::vector<Ventana> ventanas() {
    iniciar();
    std::vector<Ventana> v;
    struct Ctx { std::vector<Ventana> * v; HWND activa; };
    Ctx c{&v, GetForegroundWindow()};
    EnumWindows([](HWND h, LPARAM l) -> BOOL {
        auto & c = *(Ctx *) l;
        if (!IsWindowVisible(h) || GetWindow(h, GW_OWNER) != nullptr) return TRUE;
        wchar_t t[512];
        if (GetWindowTextW(h, t, 512) <= 0) return TRUE;
        RECT r;
        if (!GetWindowRect(h, &r) || r.right - r.left < 40 || r.bottom - r.top < 30) return TRUE;
        Ventana w;
        w.id = (uint64_t) (uintptr_t) h;
        w.titulo = utf8_de(t);
        w.x = r.left;
        w.y = r.top;
        w.ancho = r.right - r.left;
        w.alto = r.bottom - r.top;
        w.activa = h == c.activa;
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            wchar_t ruta[MAX_PATH];
            DWORD n = MAX_PATH;
            if (QueryFullProcessImageNameW(p, 0, ruta, &n)) w.app = utf8_de(std::filesystem::path(ruta).stem().wstring().c_str());
            CloseHandle(p);
        }
        if (IsIconic(h)) w.titulo += " (minimizada)";
        c.v->push_back(w);
        return TRUE;
    }, (LPARAM) &c);
    return v;
}

inline bool enfocar(const Ventana & w) {
    HWND h = (HWND) (uintptr_t) w.id;
    if (!IsWindow(h)) return false;
    if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
    // Windows solo deja traer al frente a quien recibió la última entrada: un toque de Alt lo arregla.
    INPUT a[2]{};
    a[0].type = a[1].type = INPUT_KEYBOARD;
    a[0].ki.wVk = a[1].ki.wVk = VK_MENU;
    a[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, a, sizeof(INPUT));
    SetForegroundWindow(h);
    BringWindowToTop(h);
    return GetForegroundWindow() == h;
}

inline bool abrir(const std::string & que, std::string & err) {
    const int n = MultiByteToWideChar(CP_UTF8, 0, que.c_str(), -1, nullptr, 0);
    std::wstring w((size_t) std::max(0, n - 1), L'\0');
    if (n > 1) MultiByteToWideChar(CP_UTF8, 0, que.c_str(), -1, w.data(), n);
    const auto r = (intptr_t) ShellExecuteW(nullptr, L"open", w.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (r > 32) return true;
    // Un nombre de app sin ruta («calc», «code»…): por la shell, que mira el PATH y las apps registradas.
    std::wstring orden = L"/c start \"\" " + w;
    const auto r2 = (intptr_t) ShellExecuteW(nullptr, L"open", L"cmd.exe", orden.c_str(), nullptr, SW_HIDE);
    if (r2 > 32) return true;
    err = "Windows can't open «" + que + "»";
    return false;
}

// ================================================================== macOS (CoreGraphics, abierto al usarse)
#elif defined(__APPLE__) || defined(CECE_EQUIPO_PROBAR_MAC)

namespace mac {
struct Punto { double x, y; };
struct Medida { double w, h; };
struct Rect { Punto o; Medida m; };
struct Api {
    bool ok = false;
    void * cg = nullptr, * cf = nullptr, * as = nullptr;
    uint32_t (*MainDisplayID)() = nullptr;
    Rect (*DisplayBounds)(uint32_t) = nullptr;
    void * (*CreateMouseEvent)(void *, uint32_t, Punto, uint32_t) = nullptr;
    void (*SetIntegerValueField)(void *, uint32_t, int64_t) = nullptr;
    void (*Post)(uint32_t, void *) = nullptr;
    void * (*CreateKeyboardEvent)(void *, uint16_t, bool) = nullptr;
    void (*KeyboardSetUnicodeString)(void *, unsigned long, const uint16_t *) = nullptr;
    void (*SetFlags)(void *, uint64_t) = nullptr;
    void * (*CreateScrollWheelEvent2)(void *, uint32_t, uint32_t, int32_t, int32_t, int32_t) = nullptr;
    void * (*Create)(void *) = nullptr;
    Punto (*GetLocation)(void *) = nullptr;
    void (*Release)(const void *) = nullptr;
    const void * (*WindowListCopyWindowInfo)(uint32_t, uint32_t) = nullptr;
    long (*ArrayGetCount)(const void *) = nullptr;
    const void * (*ArrayGetValueAtIndex)(const void *, long) = nullptr;
    const void * (*DictionaryGetValue)(const void *, const void *) = nullptr;
    bool (*StringGetCString)(const void *, char *, long, uint32_t) = nullptr;
    bool (*NumberGetValue)(const void *, long, void *) = nullptr;
    bool (*RectMakeWithDictionaryRepresentation)(const void *, Rect *) = nullptr;
    bool (*PreflightScreenCaptureAccess)() = nullptr;
    bool (*RequestScreenCaptureAccess)() = nullptr;
    bool (*AXIsProcessTrusted)() = nullptr;
    const void * kOwnerName = nullptr, * kName = nullptr, * kBounds = nullptr, * kNumber = nullptr, * kLayer = nullptr, * kOwnerPID = nullptr;
};
inline Api & api() {
    static Api a;
    static std::once_flag una;
    std::call_once(una, [] {
        a.cg = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_LAZY);
        a.cf = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_LAZY);
        a.as = dlopen("/System/Library/Frameworks/ApplicationServices.framework/ApplicationServices", RTLD_LAZY);
        if (!a.cg || !a.cf) return;
        auto s = [](void * h, const char * n) { return h ? dlsym(h, n) : nullptr; };
#define CECE_CG(campo, nombre) a.campo = reinterpret_cast<decltype(a.campo)>(s(a.cg, nombre))
#define CECE_CF(campo, nombre) a.campo = reinterpret_cast<decltype(a.campo)>(s(a.cf, nombre))
        CECE_CG(MainDisplayID, "CGMainDisplayID");
        CECE_CG(DisplayBounds, "CGDisplayBounds");
        CECE_CG(CreateMouseEvent, "CGEventCreateMouseEvent");
        CECE_CG(SetIntegerValueField, "CGEventSetIntegerValueField");
        CECE_CG(Post, "CGEventPost");
        CECE_CG(CreateKeyboardEvent, "CGEventCreateKeyboardEvent");
        CECE_CG(KeyboardSetUnicodeString, "CGEventKeyboardSetUnicodeString");
        CECE_CG(SetFlags, "CGEventSetFlags");
        CECE_CG(CreateScrollWheelEvent2, "CGEventCreateScrollWheelEvent2");
        CECE_CG(Create, "CGEventCreate");
        CECE_CG(GetLocation, "CGEventGetLocation");
        CECE_CG(WindowListCopyWindowInfo, "CGWindowListCopyWindowInfo");
        CECE_CG(RectMakeWithDictionaryRepresentation, "CGRectMakeWithDictionaryRepresentation");
        CECE_CG(PreflightScreenCaptureAccess, "CGPreflightScreenCaptureAccess");
        CECE_CG(RequestScreenCaptureAccess, "CGRequestScreenCaptureAccess");
        CECE_CF(Release, "CFRelease");
        CECE_CF(ArrayGetCount, "CFArrayGetCount");
        CECE_CF(ArrayGetValueAtIndex, "CFArrayGetValueAtIndex");
        CECE_CF(DictionaryGetValue, "CFDictionaryGetValue");
        CECE_CF(StringGetCString, "CFStringGetCString");
        CECE_CF(NumberGetValue, "CFNumberGetValue");
#undef CECE_CG
#undef CECE_CF
        a.AXIsProcessTrusted = reinterpret_cast<bool (*)()>(s(a.as, "AXIsProcessTrusted"));
        auto clave = [&](const char * n) { auto p = (const void * const *) s(a.cg, n); return p ? *p : nullptr; };
        a.kOwnerName = clave("kCGWindowOwnerName");
        a.kName = clave("kCGWindowName");
        a.kBounds = clave("kCGWindowBounds");
        a.kNumber = clave("kCGWindowNumber");
        a.kLayer = clave("kCGWindowLayer");
        a.kOwnerPID = clave("kCGWindowOwnerPID");
        a.ok = a.MainDisplayID && a.DisplayBounds && a.CreateMouseEvent && a.Post && a.CreateKeyboardEvent && a.Release && a.Create &&
               a.GetLocation;
    });
    return a;
}
enum : uint32_t { kIzqAbajo = 1, kIzqArriba = 2, kDerAbajo = 3, kDerArriba = 4, kMover = 5, kIzqArrastrar = 6, kOtroAbajo = 25, kOtroArriba = 26 };
inline void soltar(void * e) { if (e) api().Release(e); }
}  // namespace mac

inline bool disponible(std::string & por_que) {
    auto & a = mac::api();
    por_que.clear();
    if (!a.ok) { por_que = "CoreGraphics not found"; return false; }
    // Permisos de macOS (no se saltan: se piden como manda el sistema).
    if (a.AXIsProcessTrusted && !a.AXIsProcessTrusted())
        por_que = "macOS doesn't allow controlling the mouse and keyboard: System Settings → Privacy & Security → Accessibility → "
                  "turn on your Terminal (or the app you open cece from) and open it again";
    if (a.PreflightScreenCaptureAccess && !a.PreflightScreenCaptureAccess()) {
        static bool pedido = false;
        if (!pedido && a.RequestScreenCaptureAccess) { pedido = true; a.RequestScreenCaptureAccess(); }  // (el aviso del sistema)
        por_que += std::string(por_que.empty() ? "" : " · ") +
                   "macOS doesn't allow seeing the screen: System Settings → Privacy & Security → Screen Recording → turn on your Terminal";
    }
    return true;
}

inline bool tamano(int & w, int & h) {
    auto & a = mac::api();
    if (!a.ok) return false;
    const mac::Rect r = a.DisplayBounds(a.MainDisplayID());
    w = (int) r.m.w;
    h = (int) r.m.h;
    return w > 0 && h > 0;
}

inline bool capturar(Imagen & im, std::string & err) {
    // -x: sin sonido · -m: la pantalla principal
    if (capturar_con("screencapture -x -m -t png {}", ".png", im) || capturar_con("screencapture -x -m -t bmp {}", ".bmp", im)) return true;
    err = "couldn't capture the screen (Screen Recording permission for your Terminal?)";
    return false;
}

inline bool posicion(int & x, int & y) {
    auto & a = mac::api();
    if (!a.ok) return false;
    void * e = a.Create(nullptr);
    if (!e) return false;
    const mac::Punto p = a.GetLocation(e);
    mac::soltar(e);
    x = (int) p.x;
    y = (int) p.y;
    return true;
}

inline bool evento_raton(uint32_t tipo, int x, int y, uint32_t boton, int clics = 1) {
    auto & a = mac::api();
    if (!a.ok) return false;
    void * e = a.CreateMouseEvent(nullptr, tipo, mac::Punto{(double) x, (double) y}, boton);
    if (!e) return false;
    if (a.SetIntegerValueField && clics > 1) a.SetIntegerValueField(e, 1 /* kCGMouseEventClickState */, clics);
    a.Post(0 /* kCGHIDEventTap */, e);
    mac::soltar(e);
    return true;
}

inline bool mover(int x, int y) { return evento_raton(mac::kMover, x, y, 0); }

inline bool boton(const std::string & cual, bool abajo, int x, int y, int clics = 1) {
    if (cual == "derecho") return evento_raton(abajo ? mac::kDerAbajo : mac::kDerArriba, x, y, 1, clics);
    if (cual == "medio") return evento_raton(abajo ? mac::kOtroAbajo : mac::kOtroArriba, x, y, 2, clics);
    return evento_raton(abajo ? mac::kIzqAbajo : mac::kIzqArriba, x, y, 0, clics);
}

inline bool rueda(int dy, int dx) {
    auto & a = mac::api();
    if (!a.ok || !a.CreateScrollWheelEvent2) return false;
    void * e = a.CreateScrollWheelEvent2(nullptr, 1 /* líneas */, 2, -dy * 3, -dx * 3, 0);
    if (!e) return false;
    a.Post(0, e);
    mac::soltar(e);
    return true;
}

inline bool escribir(const std::string & texto) {
    auto & a = mac::api();
    if (!a.ok || !a.KeyboardSetUnicodeString) return false;
    for (uint32_t cp : utf32(texto)) {
        if (cp == '\r') continue;
        uint16_t u[2];
        unsigned long n = 1;
        if (cp >= 0x10000) { cp -= 0x10000; u[0] = (uint16_t) (0xD800 + (cp >> 10)); u[1] = (uint16_t) (0xDC00 + (cp & 0x3FF)); n = 2; }
        else u[0] = (uint16_t) cp;
        const uint16_t tecla = cp == '\n' ? 0x24 : 0;  // Intro de verdad
        for (int abajo = 1; abajo >= 0; --abajo) {
            void * e = a.CreateKeyboardEvent(nullptr, tecla, abajo != 0);
            if (!e) return false;
            if (cp != '\n') a.KeyboardSetUnicodeString(e, n, u);
            a.Post(0, e);
            mac::soltar(e);
        }
        dormir_ms(2);
    }
    return true;
}

inline int tecla_mac(const std::string & k, uint64_t & bandera) {
    bandera = 0;
    if (k == "cmd" || k == "command" || k == "meta" || k == "super" || k == "win" || k == "windows") { bandera = 0x100000; return 0x37; }
    if (k == "shift" || k == "mayus") { bandera = 0x20000; return 0x38; }
    if (k == "alt" || k == "option" || k == "opcion") { bandera = 0x80000; return 0x3A; }
    if (k == "ctrl" || k == "control") { bandera = 0x40000; return 0x3B; }
    static const struct { const char * n; int c; } t[] = {
        {"enter", 0x24}, {"return", 0x24}, {"intro", 0x24}, {"tab", 0x30}, {"space", 0x31}, {"espacio", 0x31}, {"backspace", 0x33},
        {"retroceso", 0x33}, {"esc", 0x35}, {"escape", 0x35}, {"delete", 0x75}, {"supr", 0x75}, {"suprimir", 0x75}, {"home", 0x73},
        {"inicio", 0x73}, {"end", 0x77}, {"fin", 0x77}, {"pageup", 0x74}, {"repag", 0x74}, {"pagedown", 0x79}, {"avpag", 0x79},
        {"left", 0x7B}, {"izquierda", 0x7B}, {"right", 0x7C}, {"derecha", 0x7C}, {"down", 0x7D}, {"abajo", 0x7D}, {"up", 0x7E},
        {"arriba", 0x7E}, {"f1", 0x7A}, {"f2", 0x78}, {"f3", 0x63}, {"f4", 0x76}, {"f5", 0x60}, {"f6", 0x61}, {"f7", 0x62},
        {"f8", 0x64}, {"f9", 0x65}, {"f10", 0x6D}, {"f11", 0x67}, {"f12", 0x6F}, {"capslock", 0x39},
        {"a", 0x00}, {"s", 0x01}, {"d", 0x02}, {"f", 0x03}, {"h", 0x04}, {"g", 0x05}, {"z", 0x06}, {"x", 0x07}, {"c", 0x08},
        {"v", 0x09}, {"b", 0x0B}, {"q", 0x0C}, {"w", 0x0D}, {"e", 0x0E}, {"r", 0x0F}, {"y", 0x10}, {"t", 0x11}, {"1", 0x12},
        {"2", 0x13}, {"3", 0x14}, {"4", 0x15}, {"6", 0x16}, {"5", 0x17}, {"=", 0x18}, {"9", 0x19}, {"7", 0x1A}, {"-", 0x1B},
        {"8", 0x1C}, {"0", 0x1D}, {"]", 0x1E}, {"o", 0x1F}, {"u", 0x20}, {"[", 0x21}, {"i", 0x22}, {"p", 0x23}, {"l", 0x25},
        {"j", 0x26}, {"'", 0x27}, {"k", 0x28}, {";", 0x29}, {"\\", 0x2A}, {",", 0x2B}, {"/", 0x2C}, {"n", 0x2D}, {"m", 0x2E},
        {".", 0x2F}, {"`", 0x32},
    };
    for (const auto & e : t) if (k == e.n) return e.c;
    return -1;
}

inline bool teclas(const std::string & combo, std::string & err) {
    auto & a = mac::api();
    if (!a.ok) { err = "CoreGraphics not found"; return false; }
    uint64_t banderas = 0;
    std::vector<int> cods;
    for (const auto & k : partir_teclas(combo)) {
        uint64_t b = 0;
        const int c = tecla_mac(k, b);
        if (c < 0) { err = "I don't know the key «" + k + "»"; return false; }
        banderas |= b;
        cods.push_back(c);
    }
    auto enviar = [&](int c, bool abajo) {
        void * e = a.CreateKeyboardEvent(nullptr, (uint16_t) c, abajo);
        if (!e) return;
        if (a.SetFlags) a.SetFlags(e, banderas);
        a.Post(0, e);
        mac::soltar(e);
    };
    for (int c : cods) enviar(c, true);
    for (size_t i = cods.size(); i-- > 0;) enviar(cods[i], false);
    return true;
}

inline std::vector<Ventana> ventanas() {
    std::vector<Ventana> v;
    auto & a = mac::api();
    if (!a.ok || !a.WindowListCopyWindowInfo || !a.ArrayGetCount) return v;
    const void * lista = a.WindowListCopyWindowInfo(1 /* solo en pantalla */ | 16 /* sin el escritorio */, 0);
    if (!lista) return v;
    auto texto = [&](const void * d, const void * k) {
        char b[512] = {0};
        const void * s = k ? a.DictionaryGetValue(d, k) : nullptr;
        if (s) a.StringGetCString(s, b, sizeof b, 0x08000100 /* UTF-8 */);
        return std::string(b);
    };
    auto numero = [&](const void * d, const void * k) {
        int64_t n = 0;
        const void * x = k ? a.DictionaryGetValue(d, k) : nullptr;
        if (x) a.NumberGetValue(x, 4 /* kCFNumberSInt64Type */, &n);
        return n;
    };
    const long n = a.ArrayGetCount(lista);
    for (long i = 0; i < n; ++i) {
        const void * d = a.ArrayGetValueAtIndex(lista, i);
        if (numero(d, a.kLayer) != 0) continue;  // solo las ventanas normales (no la barra de menús, el Dock…)
        Ventana w;
        w.id = (uint64_t) numero(d, a.kNumber);
        w.app = texto(d, a.kOwnerName);
        w.titulo = texto(d, a.kName);
        mac::Rect r{};
        const void * b = a.kBounds ? a.DictionaryGetValue(d, a.kBounds) : nullptr;
        if (b && a.RectMakeWithDictionaryRepresentation) a.RectMakeWithDictionaryRepresentation(b, &r);
        w.x = (int) r.o.x;
        w.y = (int) r.o.y;
        w.ancho = (int) r.m.w;
        w.alto = (int) r.m.h;
        if (w.ancho < 40 || w.alto < 30) continue;
        w.activa = v.empty();  // la primera de la lista es la de delante
        if (w.titulo.empty()) w.titulo = w.app;
        v.push_back(w);
    }
    a.Release(lista);
    return v;
}

inline bool enfocar(const Ventana & w) {
    return !w.app.empty() && orden("osascript -e " + comillas("tell application \"" + w.app + "\" to activate")) == 0;
}

inline bool abrir(const std::string & que, std::string & err) {
    const bool ruta_o_web = que.find("://") != std::string::npos || que.find('/') != std::string::npos || que.find('.') != std::string::npos;
    if ((ruta_o_web && orden("open " + comillas(que)) == 0) || orden("open -a " + comillas(que)) == 0) return true;
    err = "macOS can't open «" + que + "»";
    return false;
}

// ================================================================== Linux (X11 abierto al usarse; Wayland con grim/ydotool)
#else

namespace x11 {
using Display = void;
using XID = unsigned long;
struct XImage {  // (la de Xlib.h: siempre ha sido así)
    int width, height, xoffset, format;
    char * data;
    int byte_order, bitmap_unit, bitmap_bit_order, bitmap_pad, depth, bytes_per_line, bits_per_pixel;
    unsigned long red_mask, green_mask, blue_mask;
    char * obdata;
    struct {
        void * create_image;
        int (*destroy_image)(XImage *);
        void * otros[4];
    } f;
};
struct XClientMessageEvent {
    int type;
    unsigned long serial;
    int send_event;
    Display * display;
    XID window, message_type;
    int format;
    long data[5];
};
union XEvent {
    int type;
    XClientMessageEvent xclient;
    long pad[24];
};
struct Api {
    bool ok = false, xtest = false;
    std::string por_que;
    Display * d = nullptr;
    XID raiz = 0;
    Display * (*XOpenDisplay)(const char *) = nullptr;
    XID (*XDefaultRootWindow)(Display *) = nullptr;
    int (*XGetGeometry)(Display *, XID, XID *, int *, int *, unsigned *, unsigned *, unsigned *, unsigned *) = nullptr;
    XImage * (*XGetImage)(Display *, XID, int, int, unsigned, unsigned, unsigned long, int) = nullptr;
    int (*XFree)(void *) = nullptr;
    int (*XFlush)(Display *) = nullptr;
    int (*XSync)(Display *, int) = nullptr;
    unsigned char (*XKeysymToKeycode)(Display *, XID) = nullptr;
    XID (*XStringToKeysym)(const char *) = nullptr;
    XID * (*XGetKeyboardMapping)(Display *, unsigned char, int, int *) = nullptr;
    int (*XChangeKeyboardMapping)(Display *, int, int, XID *, int) = nullptr;
    int (*XDisplayKeycodes)(Display *, int *, int *) = nullptr;
    int (*XQueryPointer)(Display *, XID, XID *, XID *, int *, int *, int *, int *, unsigned *) = nullptr;
    XID (*XInternAtom)(Display *, const char *, int) = nullptr;
    int (*XGetWindowProperty)(Display *, XID, XID, long, long, int, XID, XID *, int *, unsigned long *, unsigned long *, unsigned char **) = nullptr;
    int (*XQueryTree)(Display *, XID, XID *, XID *, XID **, unsigned *) = nullptr;
    int (*XTranslateCoordinates)(Display *, XID, XID, int, int, int *, int *, XID *) = nullptr;
    int (*XFetchName)(Display *, XID, char **) = nullptr;
    int (*XSendEvent)(Display *, XID, int, long, XEvent *) = nullptr;
    int (*XRaiseWindow)(Display *, XID) = nullptr;
    int (*XSetInputFocus)(Display *, XID, int, unsigned long) = nullptr;
    int (*XMapRaised)(Display *, XID) = nullptr;
    int (*XTestFakeMotionEvent)(Display *, int, int, int, unsigned long) = nullptr;
    int (*XTestFakeButtonEvent)(Display *, unsigned, int, unsigned long) = nullptr;
    int (*XTestFakeKeyEvent)(Display *, unsigned, int, unsigned long) = nullptr;
};
inline Api & api() {
    static Api a;
    static std::once_flag una;
    std::call_once(una, [] {
        const char * disp = std::getenv("DISPLAY");
        if (!disp || !*disp) { a.por_que = "there's no X11 display (DISPLAY is empty)"; return; }
        void * x = dlopen("libX11.so.6", RTLD_LAZY | RTLD_LOCAL);
        if (!x) { a.por_que = "libX11 is missing (sudo apt install libx11-6)"; return; }
        void * t = dlopen("libXtst.so.6", RTLD_LAZY | RTLD_LOCAL);
#define CECE_X(n) a.n = reinterpret_cast<decltype(a.n)>(dlsym(x, #n))
        CECE_X(XOpenDisplay); CECE_X(XDefaultRootWindow); CECE_X(XGetGeometry); CECE_X(XGetImage); CECE_X(XFree); CECE_X(XFlush);
        CECE_X(XSync); CECE_X(XKeysymToKeycode); CECE_X(XStringToKeysym); CECE_X(XGetKeyboardMapping); CECE_X(XChangeKeyboardMapping);
        CECE_X(XDisplayKeycodes); CECE_X(XQueryPointer); CECE_X(XInternAtom); CECE_X(XGetWindowProperty); CECE_X(XQueryTree);
        CECE_X(XTranslateCoordinates); CECE_X(XFetchName); CECE_X(XSendEvent); CECE_X(XRaiseWindow); CECE_X(XSetInputFocus);
        CECE_X(XMapRaised);
#undef CECE_X
        if (t) {
            a.XTestFakeMotionEvent = reinterpret_cast<decltype(a.XTestFakeMotionEvent)>(dlsym(t, "XTestFakeMotionEvent"));
            a.XTestFakeButtonEvent = reinterpret_cast<decltype(a.XTestFakeButtonEvent)>(dlsym(t, "XTestFakeButtonEvent"));
            a.XTestFakeKeyEvent = reinterpret_cast<decltype(a.XTestFakeKeyEvent)>(dlsym(t, "XTestFakeKeyEvent"));
        }
        a.xtest = a.XTestFakeMotionEvent && a.XTestFakeButtonEvent && a.XTestFakeKeyEvent;
        if (!a.XOpenDisplay || !a.XGetImage || !a.XDefaultRootWindow) { a.por_que = "libX11 is incomplete"; return; }
        a.d = a.XOpenDisplay(nullptr);
        if (!a.d) { a.por_que = std::string("couldn't open the display ") + disp; return; }
        a.raiz = a.XDefaultRootWindow(a.d);
        a.ok = true;
        if (!a.xtest) a.por_que = "libXtst is missing for the mouse and keyboard (sudo apt install libxtst6)";
    });
    return a;
}
inline std::string propiedad_texto(XID w, const char * nombre) {
    auto & a = api();
    XID tipo = 0;
    int fmt = 0;
    unsigned long n = 0, resto = 0;
    unsigned char * p = nullptr;
    const XID atomo = a.XInternAtom(a.d, nombre, 0);
    std::string s;
    if (a.XGetWindowProperty(a.d, w, atomo, 0, 1024, 0, 0 /* AnyPropertyType */, &tipo, &fmt, &n, &resto, &p) == 0 && p) {
        if (fmt == 8) s.assign((const char *) p, n);
        a.XFree(p);
    }
    return s;
}
inline std::vector<XID> propiedad_ids(XID w, const char * nombre) {
    auto & a = api();
    XID tipo = 0;
    int fmt = 0;
    unsigned long n = 0, resto = 0;
    unsigned char * p = nullptr;
    std::vector<XID> v;
    if (a.XGetWindowProperty(a.d, w, a.XInternAtom(a.d, nombre, 0), 0, 4096, 0, 0 /* AnyPropertyType */, &tipo, &fmt, &n, &resto, &p) == 0 && p) {
        if (fmt == 32) for (unsigned long i = 0; i < n; ++i) v.push_back(((unsigned long *) p)[i]);
        a.XFree(p);
    }
    return v;
}
}  // namespace x11

// 🐧 Wayland (GNOME, KDE, Sway, Hyprland…): no deja a nadie leer la pantalla ni mover el ratón por X11 (con XWayland solo
// se ven y se tocan las apps de X11).  Se usan las herramientas de cada escritorio si están: grim (Sway/Hyprland),
// spectacle (KDE) o gnome-screenshot (GNOME) para ver, y ydotool (cualquiera; necesita su servicio ydotoold) para el
// ratón y el teclado.  Si no están, se dice cuáles instalar y se sigue por X11 con lo que se pueda.
inline bool sesion_wayland() {
    const char * w = std::getenv("WAYLAND_DISPLAY");
    const char * t = std::getenv("XDG_SESSION_TYPE");
    return (w && *w) || (t && std::string(t) == "wayland");
}
inline bool con_ydotool() {
    static const bool si = sesion_wayland() && hay_programa("ydotool");
    return si;
}
inline const char * captura_wayland() {  // la orden de captura de este escritorio ("" si no hay ninguna)
    static const char * c = [] {
        if (!sesion_wayland()) return "";
        if (hay_programa("grim")) return "grim -t ppm {}";
        if (hay_programa("spectacle")) return "spectacle -b -n -f -o {}";
        if (hay_programa("gnome-screenshot")) return "gnome-screenshot -f {}";
        return "";
    }();
    return c;
}

inline bool disponible(std::string & por_que) {
    por_que.clear();
    auto & a = x11::api();
    if (sesion_wayland()) {
        std::string falta;
        if (!*captura_wayland()) falta += " grim, spectacle or gnome-screenshot (to see the screen)";
        if (!con_ydotool()) falta += std::string(falta.empty() ? "" : " ·") + " ydotool with ydotoold running (for the mouse and keyboard)";
        if (!falta.empty()) por_que = "Wayland: install" + falta + (a.ok ? "; meanwhile, only with X11 apps" : "");
        return a.ok || (*captura_wayland() && con_ydotool());
    }
    por_que = a.por_que;
    return a.ok;
}

inline bool tamano(int & w, int & h) {
    auto & a = x11::api();
    if (a.ok && !*captura_wayland()) {
        x11::XID r;
        int x, y;
        unsigned ww, hh, b, d;
        if (!a.XGetGeometry(a.d, a.raiz, &r, &x, &y, &ww, &hh, &b, &d)) return false;
        w = (int) ww;
        h = (int) hh;
        return true;
    }
    static int cw = 0, ch = 0;  // (en Wayland, el de la primera captura)
    if (cw == 0) {
        Imagen im;
        if (*captura_wayland() && capturar_con(captura_wayland(), strstr(captura_wayland(), "ppm") ? ".ppm" : ".png", im)) {
            cw = im.ancho;
            ch = im.alto;
        }
    }
    w = cw;
    h = ch;
    return w > 0;
}

inline bool capturar(Imagen & im, std::string & err) {
    if (*captura_wayland() && capturar_con(captura_wayland(), strstr(captura_wayland(), "ppm") ? ".ppm" : ".png", im)) return true;
    auto & a = x11::api();
    if (!a.ok) {
        err = a.por_que.empty() ? "I can't see the screen" : a.por_que;
        if (sesion_wayland()) err = "Wayland: install grim, spectacle or gnome-screenshot so it can see the screen";
        return false;
    }
    int w, h;
    x11::XID r0;
    int x0, y0;
    unsigned uw, uh, b0, d0;
    if (!a.XGetGeometry(a.d, a.raiz, &r0, &x0, &y0, &uw, &uh, &b0, &d0)) { err = "I don't know the screen size"; return false; }
    w = (int) uw;
    h = (int) uh;
    x11::XImage * x = a.XGetImage(a.d, a.raiz, 0, 0, (unsigned) w, (unsigned) h, ~0ul, 2 /* ZPixmap */);
    if (!x) { err = "X11 didn't give the screen image"; return false; }
    auto desplazar = [](unsigned long m) { int s = 0; while (m && !(m & 1)) { m >>= 1; ++s; } return s; };
    const int sr = desplazar(x->red_mask), sg = desplazar(x->green_mask), sb = desplazar(x->blue_mask);
    const unsigned long mr = x->red_mask >> sr, mg = x->green_mask >> sg, mb = x->blue_mask >> sb;
    im.ancho = w;
    im.alto = h;
    im.rgb.resize((size_t) w * h * 3);
    const int bpp = x->bits_per_pixel / 8;
    for (int y = 0; y < h; ++y) {
        const uint8_t * fila = (const uint8_t *) x->data + (size_t) y * x->bytes_per_line;
        for (int c = 0; c < w; ++c) {
            uint32_t v = 0;
            std::memcpy(&v, fila + (size_t) c * bpp, (size_t) std::min(bpp, 4));
            uint8_t * q = &im.rgb[((size_t) y * w + c) * 3];
            q[0] = (uint8_t) (mr ? ((v >> sr) & mr) * 255 / mr : 0);
            q[1] = (uint8_t) (mg ? ((v >> sg) & mg) * 255 / mg : 0);
            q[2] = (uint8_t) (mb ? ((v >> sb) & mb) * 255 / mb : 0);
        }
    }
    x->f.destroy_image(x);
    return true;
}

inline bool posicion(int & x, int & y) {
    auto & a = x11::api();
    if (!a.ok) return false;  // (en Wayland puro no se puede saber dónde está el ratón: el freno es Ctrl+C)
    x11::XID r, h;
    int wx, wy;
    unsigned m;
    return a.XQueryPointer(a.d, a.raiz, &r, &h, &x, &y, &wx, &wy, &m) != 0;
}

inline bool mover(int x, int y) {
    auto & a = x11::api();
    if (con_ydotool()) return orden("ydotool mousemove --absolute -x " + std::to_string(x) + " -y " + std::to_string(y)) == 0;
    if (a.ok && a.xtest) { a.XTestFakeMotionEvent(a.d, -1, x, y, 0); a.XFlush(a.d); return true; }
    return false;
}

inline bool boton(const std::string & cual, bool abajo, int, int) {
    auto & a = x11::api();
    const unsigned b = cual == "derecho" ? 3 : cual == "medio" ? 2 : 1;
    if (con_ydotool()) {
        const char * cod = b == 3 ? (abajo ? "0x41" : "0x81") : b == 2 ? (abajo ? "0x42" : "0x82") : (abajo ? "0x40" : "0x80");
        return orden(std::string("ydotool click ") + cod) == 0;
    }
    if (a.ok && a.xtest) { a.XTestFakeButtonEvent(a.d, b, abajo ? 1 : 0, 0); a.XFlush(a.d); return true; }
    return false;
}

inline bool rueda(int dy, int dx) {
    auto & a = x11::api();
    if (con_ydotool()) return orden("ydotool mousemove --wheel -x " + std::to_string(dx) + " -y " + std::to_string(-dy)) == 0;
    if (a.ok && a.xtest) {
        auto pulsar = [&](unsigned b, int veces) {
            for (int i = 0; i < veces; ++i) { a.XTestFakeButtonEvent(a.d, b, 1, 0); a.XTestFakeButtonEvent(a.d, b, 0, 0); }
        };
        pulsar(dy > 0 ? 5 : 4, std::abs(dy));
        pulsar(dx > 0 ? 7 : 6, std::abs(dx));
        a.XFlush(a.d);
        return true;
    }
    return false;
}

// Códigos de tecla de Linux (los que usa ydotool para «key»).
inline int tecla_evdev(const std::string & k) {
    static const struct { const char * n; int c; } t[] = {
        {"esc", 1}, {"escape", 1}, {"1", 2}, {"2", 3}, {"3", 4}, {"4", 5}, {"5", 6}, {"6", 7}, {"7", 8}, {"8", 9}, {"9", 10}, {"0", 11},
        {"-", 12}, {"=", 13}, {"backspace", 14}, {"retroceso", 14}, {"tab", 15}, {"q", 16}, {"w", 17}, {"e", 18}, {"r", 19},
        {"t", 20}, {"y", 21}, {"u", 22}, {"i", 23}, {"o", 24}, {"p", 25}, {"[", 26}, {"]", 27}, {"enter", 28}, {"return", 28},
        {"intro", 28}, {"ctrl", 29}, {"control", 29}, {"a", 30}, {"s", 31}, {"d", 32}, {"f", 33}, {"g", 34}, {"h", 35}, {"j", 36},
        {"k", 37}, {"l", 38}, {";", 39}, {"'", 40}, {"`", 41}, {"shift", 42}, {"mayus", 42}, {"\\", 43}, {"z", 44}, {"x", 45},
        {"c", 46}, {"v", 47}, {"b", 48}, {"n", 49}, {"m", 50}, {",", 51}, {".", 52}, {"/", 53}, {"alt", 56}, {"option", 56},
        {"opcion", 56}, {"space", 57}, {"espacio", 57}, {"capslock", 58}, {"f1", 59}, {"f2", 60}, {"f3", 61}, {"f4", 62},
        {"f5", 63}, {"f6", 64}, {"f7", 65}, {"f8", 66}, {"f9", 67}, {"f10", 68}, {"f11", 87}, {"f12", 88}, {"home", 102},
        {"inicio", 102}, {"up", 103}, {"arriba", 103}, {"pageup", 104}, {"repag", 104}, {"left", 105}, {"izquierda", 105},
        {"right", 106}, {"derecha", 106}, {"end", 107}, {"fin", 107}, {"down", 108}, {"abajo", 108}, {"pagedown", 109},
        {"avpag", 109}, {"insert", 110}, {"delete", 111}, {"supr", 111}, {"suprimir", 111}, {"super", 125}, {"win", 125},
        {"windows", 125}, {"cmd", 125}, {"command", 125}, {"meta", 125}, {"printscreen", 99}, {"menu", 127},
    };
    for (const auto & e : t) if (k == e.n) return e.c;
    return -1;
}

inline x11::XID keysym_de(const std::string & k) {
    auto & a = x11::api();
    static const struct { const char * n, * x; } t[] = {
        {"enter", "Return"}, {"return", "Return"}, {"intro", "Return"}, {"tab", "Tab"}, {"esc", "Escape"}, {"escape", "Escape"},
        {"backspace", "BackSpace"}, {"retroceso", "BackSpace"}, {"delete", "Delete"}, {"supr", "Delete"}, {"suprimir", "Delete"},
        {"insert", "Insert"}, {"space", "space"}, {"espacio", "space"}, {"up", "Up"}, {"arriba", "Up"}, {"down", "Down"},
        {"abajo", "Down"}, {"left", "Left"}, {"izquierda", "Left"}, {"right", "Right"}, {"derecha", "Right"}, {"home", "Home"},
        {"inicio", "Home"}, {"end", "End"}, {"fin", "End"}, {"pageup", "Prior"}, {"repag", "Prior"}, {"pagedown", "Next"},
        {"avpag", "Next"}, {"ctrl", "Control_L"}, {"control", "Control_L"}, {"alt", "Alt_L"}, {"option", "Alt_L"},
        {"opcion", "Alt_L"}, {"shift", "Shift_L"}, {"mayus", "Shift_L"}, {"super", "Super_L"}, {"win", "Super_L"},
        {"windows", "Super_L"}, {"cmd", "Super_L"}, {"command", "Super_L"}, {"meta", "Super_L"}, {"capslock", "Caps_Lock"},
        {"printscreen", "Print"}, {"menu", "Menu"},
    };
    for (const auto & e : t) if (k == e.n) return a.XStringToKeysym(e.x);
    if (k.size() >= 2 && k.size() <= 3 && k[0] == 'f' && std::atoi(k.c_str() + 1) > 0) {
        std::string f = "F" + k.substr(1);
        return a.XStringToKeysym(f.c_str());
    }
    const auto u = utf32(k);
    if (u.size() == 1) return u[0] < 0x100 ? u[0] : 0x01000000u | u[0];
    return a.XStringToKeysym(k.c_str());
}

// Un carácter: con su tecla si la tiene (y Mayús si hace falta); si no, en una tecla libre que se le asigna un momento
// (lo mismo que hace xdotool).
inline void teclear_keysym(x11::XID ks) {
    auto & a = x11::api();
    unsigned char kc = a.XKeysymToKeycode(a.d, ks);
    bool shift = false, prestada = false;
    if (kc) {
        int por = 0;
        x11::XID * m = a.XGetKeyboardMapping(a.d, kc, 1, &por);
        if (m) {
            if (por > 1 && m[0] != ks && m[1] == ks) shift = true;
            else if (m[0] != ks) kc = 0;
            a.XFree(m);
        }
    }
    static int libre = -1;
    if (!kc) {
        if (libre < 0) {  // una tecla sin nada asignado
            int mn = 8, mx = 255;
            a.XDisplayKeycodes(a.d, &mn, &mx);
            int por = 0;
            x11::XID * m = a.XGetKeyboardMapping(a.d, (unsigned char) mn, mx - mn + 1, &por);
            for (int c = mx; m && c >= mn && libre < 0; --c) {
                bool vacia = true;
                for (int j = 0; j < por; ++j) vacia = vacia && m[(c - mn) * por + j] == 0;
                if (vacia) libre = c;
            }
            if (m) a.XFree(m);
            if (libre < 0) libre = mx - 1;
        }
        x11::XID s = ks;
        a.XChangeKeyboardMapping(a.d, libre, 1, &s, 1);
        a.XSync(a.d, 0);
        kc = (unsigned char) libre;
        prestada = true;
    }
    const unsigned char sh = a.XKeysymToKeycode(a.d, a.XStringToKeysym("Shift_L"));
    if (shift) a.XTestFakeKeyEvent(a.d, sh, 1, 0);
    a.XTestFakeKeyEvent(a.d, kc, 1, 0);
    a.XTestFakeKeyEvent(a.d, kc, 0, 0);
    if (shift) a.XTestFakeKeyEvent(a.d, sh, 0, 0);
    a.XSync(a.d, 0);
    if (prestada) {
        dormir_ms(8);  // (que la app lea el carácter antes de devolver la tecla)
        x11::XID nada = 0;
        a.XChangeKeyboardMapping(a.d, libre, 1, &nada, 1);
        a.XSync(a.d, 0);
    }
}

inline bool escribir(const std::string & texto) {
    auto & a = x11::api();
    if (con_ydotool() || !(a.ok && a.xtest)) return orden("ydotool type -- " + comillas(texto)) == 0;
    for (uint32_t cp : utf32(texto)) {
        if (cp == '\r') continue;
        teclear_keysym(cp == '\n' ? a.XStringToKeysym("Return") : cp == '\t' ? a.XStringToKeysym("Tab") : cp < 0x100 ? cp : 0x01000000u | cp);
        dormir_ms(1);
    }
    return true;
}

inline bool teclas(const std::string & combo, std::string & err) {
    auto & a = x11::api();
    const auto ks = partir_teclas(combo);
    if (con_ydotool() || !(a.ok && a.xtest)) {  // ydotool: «key 29:1 31:1 31:0 29:0» (Ctrl+S)
        std::string abajo, arriba;
        for (const auto & k : ks) {
            const int c = tecla_evdev(k);
            if (c < 0) { err = "I don't know the key «" + k + "»"; return false; }
            abajo += " " + std::to_string(c) + ":1";
            arriba = " " + std::to_string(c) + ":0" + arriba;
        }
        if (orden("ydotool key" + abajo + arriba) == 0) return true;
        err = "I can't press keys (install ydotool and start ydotoold)";
        return false;
    }
    std::vector<unsigned char> cods;
    for (const auto & k : ks) {
        const x11::XID s = keysym_de(k);
        const unsigned char c = s ? a.XKeysymToKeycode(a.d, s) : 0;
        if (!c) {
            if (ks.size() == 1 && s) { teclear_keysym(s); return true; }
            err = "I don't know the key «" + k + "»";
            return false;
        }
        cods.push_back(c);
    }
    for (unsigned char c : cods) a.XTestFakeKeyEvent(a.d, c, 1, 0);
    for (size_t i = cods.size(); i-- > 0;) a.XTestFakeKeyEvent(a.d, cods[i], 0, 0);
    a.XSync(a.d, 0);
    return true;
}

inline std::vector<Ventana> ventanas() {
    std::vector<Ventana> v;
    auto & a = x11::api();
    if (!a.ok) return v;
    std::vector<x11::XID> ids = x11::propiedad_ids(a.raiz, "_NET_CLIENT_LIST");
    const auto act = x11::propiedad_ids(a.raiz, "_NET_ACTIVE_WINDOW");
    if (ids.empty()) {  // sin gestor de ventanas: las hijas de la raíz que tienen nombre
        x11::XID r, p, * h = nullptr;
        unsigned n = 0;
        if (a.XQueryTree(a.d, a.raiz, &r, &p, &h, &n) && h) {
            ids.assign(h, h + n);
            a.XFree(h);
        }
    }
    for (x11::XID id : ids) {
        Ventana w;
        w.id = id;
        w.titulo = x11::propiedad_texto(id, "_NET_WM_NAME");
        if (w.titulo.empty()) {
            char * n = nullptr;
            if (a.XFetchName(a.d, id, &n) && n) { w.titulo = n; a.XFree(n); }
        }
        if (w.titulo.empty()) continue;
        x11::XID r, hijo;
        int x, y;
        unsigned ww, hh, b, d;
        if (!a.XGetGeometry(a.d, id, &r, &x, &y, &ww, &hh, &b, &d)) continue;
        int ax = 0, ay = 0;
        a.XTranslateCoordinates(a.d, id, a.raiz, 0, 0, &ax, &ay, &hijo);
        w.x = ax;
        w.y = ay;
        w.ancho = (int) ww;
        w.alto = (int) hh;
        if (w.ancho < 40 || w.alto < 30) continue;
        w.activa = !act.empty() && act[0] == id;
        const std::string clase = x11::propiedad_texto(id, "WM_CLASS");
        w.app = clase.c_str();  // (la primera de las dos, hasta el primer \0)
        v.push_back(w);
    }
    return v;
}

inline bool enfocar(const Ventana & w) {
    auto & a = x11::api();
    if (!a.ok) return false;
    x11::XEvent e{};
    e.xclient.type = 33;  // ClientMessage
    e.xclient.window = w.id;
    e.xclient.message_type = a.XInternAtom(a.d, "_NET_ACTIVE_WINDOW", 0);
    e.xclient.format = 32;
    e.xclient.data[0] = 2;  // de un programa que actúa por el usuario
    a.XSendEvent(a.d, a.raiz, 0, (1L << 20) | (1L << 19), &e);
    a.XMapRaised(a.d, w.id);
    a.XRaiseWindow(a.d, w.id);
    a.XSetInputFocus(a.d, w.id, 1 /* RevertToPointerRoot */, 0);
    a.XSync(a.d, 0);
    return true;
}

inline bool abrir(const std::string & que, std::string & err) {
    const bool ruta_o_web = que.find("://") != std::string::npos || que.find('/') != std::string::npos ||
                            std::filesystem::exists(std::filesystem::path(que));
    // Suelto del programa (setsid) y sin esperar: la app sigue abierta aunque se cierre cece.
    if (ruta_o_web) {
        if (orden("setsid xdg-open " + comillas(que) + " >/dev/null 2>&1 &") == 0) return true;
    } else {
        if (orden("command -v " + comillas(que)) == 0 && orden("setsid " + comillas(que) + " >/dev/null 2>&1 &") == 0) return true;
        if (hay_programa("gtk-launch") && orden("setsid gtk-launch " + comillas(que) + " >/dev/null 2>&1 &") == 0) return true;
    }
    err = "I don't know how to open «" + que + "» on this Linux";
    return false;
}
#endif

// ------------------------------------------------------------------ lo que usa el agente (en coordenadas de la captura)

// 🛑 Freno de emergencia: el ratón en la esquina de arriba a la izquierda para al agente (como en pyautogui).
inline std::atomic<bool> & frenado() {
    static std::atomic<bool> f{false};
    return f;
}
inline bool comprobar_freno() {
    int x = 99, y = 99;
    if (posicion(x, y) && x <= 1 && y <= 1) frenado() = true;
    return frenado().load();
}

// Captura entera, reducida a `lado` (el lado mayor).  Deja apuntado el cambio de escala para el ratón.
inline bool ver(Imagen & im, int lado, std::string & err) {
    Imagen grande;
    if (!capturar(grande, err)) return false;
    int pw = 0, ph = 0;
    if (!tamano(pw, ph)) { pw = grande.ancho; ph = grande.alto; }
    im = reducir(grande, lado);
    Estado & e = estado();
    std::lock_guard<std::mutex> l(e.mu);
    e.pant_w = pw;
    e.pant_h = ph;
    e.cap_w = im.ancho;
    e.cap_h = im.alto;
    return true;
}

// Si aún no hubo captura: el tamaño de la imagen que vería el modelo (para que las coordenadas tengan sentido igual).
inline void escala_por_defecto(int lado) {
    Estado & e = estado();
    std::lock_guard<std::mutex> l(e.mu);
    if (e.cap_w > 0) return;
    int w = 0, h = 0;
    if (!tamano(w, h)) return;
    const double f = std::max(w, h) > lado ? (double) lado / std::max(w, h) : 1.0;
    e.pant_w = w;
    e.pant_h = h;
    e.cap_w = std::max(1, (int) std::lround(w * f));
    e.cap_h = std::max(1, (int) std::lround(h * f));
}

inline bool clic(int x, int y, const std::string & boton_, int veces) {
    a_pantalla(x, y);
    if (!mover(x, y)) return false;
    dormir_ms(30);
    for (int i = 0; i < std::max(1, veces); ++i) {
#if defined(__APPLE__) || defined(CECE_EQUIPO_PROBAR_MAC)
        boton(boton_, true, x, y, i + 1);
        boton(boton_, false, x, y, i + 1);
#else
        boton(boton_, true, x, y);
        boton(boton_, false, x, y);
#endif
        dormir_ms(40);
    }
    return true;
}

inline bool arrastrar(int x1, int y1, int x2, int y2) {
    a_pantalla(x1, y1);
    a_pantalla(x2, y2);
    if (!mover(x1, y1)) return false;
    dormir_ms(40);
    boton("izquierdo", true, x1, y1);
    for (int i = 1; i <= 12; ++i) {  // en pasos: muchas apps no ven el arrastre si el ratón salta
        const int x = x1 + (x2 - x1) * i / 12, y = y1 + (y2 - y1) * i / 12;
#if defined(__APPLE__) || defined(CECE_EQUIPO_PROBAR_MAC)
        evento_raton(mac::kIzqArrastrar, x, y, 0);
#else
        mover(x, y);
#endif
        dormir_ms(15);
    }
    boton("izquierdo", false, x2, y2);
    return true;
}

inline bool mover_a(int x, int y) {
    a_pantalla(x, y);
    return mover(x, y);
}

inline bool rodar(int x, int y, int dy, int dx) {
    if (x >= 0 && y >= 0) {
        a_pantalla(x, y);
        mover(x, y);
        dormir_ms(20);
    }
    return rueda(dy, dx);
}

}  // namespace cece::equipo
