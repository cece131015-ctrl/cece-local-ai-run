// adjuntos.hpp - 📎 Lo que el usuario le enseña al modelo: imágenes, archivos (texto, código, PDF), carpetas y la pantalla.
//
// Las imágenes se copian a UserAndChats/adjuntos (así el chat sigue viéndolas aunque el original se mueva o se borre) y
// van al modelo como imagen si la ve (un modelo local con su mmproj o uno por API con visión).  Los archivos de texto y
// los PDF van como texto dentro del mensaje.
#pragma once

#include "agentes.hpp"
#include "equipo.hpp"
#include "imagenes.hpp"
#include "util.hpp"

#include <string>
#include <vector>

namespace cece::adjuntos {

// Una captura de la pantalla entera (lado mayor `lado`), guardada como PNG.  "" y `err` si no se pudo.
inline std::string captura(int lado, std::string & err) {
    std::string por_que;
    if (!equipo::disponible(por_que)) { err = por_que.empty() ? "no puedo ver la pantalla en este equipo" : por_que; return ""; }
    equipo::Imagen im;
    if (!equipo::ver(im, lado, err)) return "";
    const auto p = equipo::png(im);
    std::error_code ec;
    fs::create_directories(carpeta(), ec);
    // Las capturas en vivo se renuevan sin parar: solo se guardan las 40 últimas.
    std::vector<fs::path> viejas;
    for (const auto & e : fs::directory_iterator(carpeta(), ec))
        if (empieza(ruta_txt(e.path().filename()), "pantalla-")) viejas.push_back(e.path());
    std::sort(viejas.begin(), viejas.end());
    for (size_t i = 0; i + 40 <= viejas.size(); ++i) fs::remove(viejas[i], ec);
    const fs::path f = carpeta() / ruta("pantalla-" + ahora("%Y%m%d-%H%M%S") + "-" + id_aleatorio("", 4) + ".png");
    if (!escribir_archivo(f, std::string(p.begin(), p.end()))) { err = "no se pudo guardar la captura"; return ""; }
    return ruta_txt(f);
}

// ¿Parece texto?  (sin bytes nulos en el principio y casi todo imprimible)
inline bool parece_texto(const std::string & d) {
    const size_t n = std::min<size_t>(d.size(), 8192);
    size_t raros = 0;
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = (unsigned char) d[i];
        if (c == 0) return false;
        if (c < 9 || (c > 13 && c < 32)) ++raros;
    }
    return raros * 50 <= n;
}

struct Adjunto {
    bool ok = false;
    std::string texto;                   // lo que va dentro del mensaje (archivo de texto, PDF, carpeta)
    std::vector<std::string> imagenes;   // rutas de imágenes (copias en la carpeta de adjuntos)
    std::string error, resumen;          // resumen: una línea para enseñar al usuario
};

// Lee lo que hay en `p` para enseñárselo al modelo.  `max_texto`: lo más largo que entra (se quita el centro).
inline Adjunto leer(const fs::path & p, size_t max_texto = 60000) {
    Adjunto a;
    std::error_code ec;
    const std::string nombre = ruta_txt(p.filename().empty() ? p.parent_path().filename() : p.filename());
    if (!fs::exists(p, ec)) { a.error = "no existe: " + ruta_txt(p); return a; }
    if (fs::is_directory(p, ec)) {
        std::string t;
        size_t n = 0, total = 0;
        for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
             it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (ec) break;
            const std::string rel = ruta_txt(fs::relative(it->path(), p, ec));
            const std::string base = ruta_txt(it->path().filename());
            if (it->is_directory(ec) && (base == ".git" || base == "node_modules" || base == "build" || base == "__pycache__" || base == ".venv")) {
                it.disable_recursion_pending();
                t += rel + "/ (…)\n";
                continue;
            }
            ++total;
            if (n < 400) { t += rel + (it->is_directory(ec) ? "/" : fmt("  (%s)", gb(it->is_regular_file(ec) ? it->file_size(ec) : 0).c_str())) + "\n"; ++n; }
        }
        if (total > n) t += fmt("[… y %zu más]\n", total - n);
        a.texto = "📁 Carpeta " + ruta_txt(p) + ":\n" + t;
        a.resumen = fmt("📁 %s (%zu entradas)", nombre.c_str(), total);
        a.ok = true;
        return a;
    }
    std::string d;
    if (!leer_archivo(p, d)) { a.error = "no se puede leer: " + ruta_txt(p); return a; }
    const std::string tipo = mime(d);
    if (!tipo.empty()) {
        const std::string g = guardar_imagen(d);
        if (g.empty()) { a.error = "no se pudo copiar la imagen"; return a; }
        a.imagenes.push_back(g);
        a.resumen = "🖼 " + nombre + " (" + tipo.substr(6) + ", " + gb(d.size()) + ")";
        a.ok = true;
        return a;
    }
    std::string texto;
    if (d.size() >= 5 && d.compare(0, 5, "%PDF-") == 0) {
        std::string salida;
        const int rc = correr_con_tiempo({"pdftotext", "-layout", "-enc", "UTF-8", ruta_txt(p), "-"}, p.parent_path(), 60, salida, 4 * max_texto);
        if (rc != 0 || recortar(salida).empty()) {
            a.error = "para leer PDF hace falta «pdftotext» (poppler: apt install poppler-utils · brew install poppler · "
                      "winget install oschwartz10612.Poppler)";
            return a;
        }
        texto = salida;
    } else if (parece_texto(d)) {
        texto = d;
    } else {
        a.error = nombre + " es un archivo binario: solo se pueden enseñar imágenes, texto, código y PDF";
        return a;
    }
    const size_t bytes = texto.size();
    texto = sin_centro(texto, max_texto);
    a.texto = "📎 Archivo " + ruta_txt(p) + (texto.size() < bytes ? fmt(" (%s; recortado por el centro)", gb(bytes).c_str()) : std::string()) +
              ":\n```\n" + texto + (texto.empty() || texto.back() == '\n' ? "" : "\n") + "```";
    a.resumen = "📎 " + nombre + " (" + gb(bytes) + ")";
    a.ok = true;
    return a;
}

}  // namespace cece::adjuntos
