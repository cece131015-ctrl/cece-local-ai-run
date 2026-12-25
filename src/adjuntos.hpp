// adjuntos.hpp - 📎 Lo que el usuario le enseña al modelo: imágenes, archivos (texto, código, PDF), carpetas y la pantalla.
// Los vídeos van como fotogramas (video.hpp).
//
// Las imágenes se copian a UserAndChats/adjuntos (así el chat sigue viéndolas aunque el original se mueva o se borre) y
// van al modelo como imagen si la ve (un modelo local con su mmproj o uno por API con visión).  Los archivos de texto y
// los PDF van como texto dentro del mensaje.
#pragma once

#include "agentes.hpp"
#include "equipo.hpp"
#include "imagenes.hpp"
#include "util.hpp"
#include "video.hpp"

#include <string>
#include <vector>

namespace cece::adjuntos {

// Una captura de la pantalla entera (lado mayor `lado`), guardada como PNG.  "" y `err` si no se pudo.
inline std::string captura(int lado, std::string & err) {
    std::string por_que;
    if (!equipo::disponible(por_que)) { err = por_que.empty() ? "I can't see the screen on this computer" : por_que; return ""; }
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
    if (!escribir_archivo(f, std::string(p.begin(), p.end()))) { err = "couldn't save the screenshot"; return ""; }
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
inline Adjunto leer(const fs::path & p, size_t max_texto = 60000, const std::string & su_nombre = "") {
    Adjunto a;
    std::error_code ec;
    const std::string nombre = !su_nombre.empty() ? su_nombre : ruta_txt(p.filename().empty() ? p.parent_path().filename() : p.filename());
    if (!fs::exists(p, ec)) { a.error = "doesn't exist: " + ruta_txt(p); return a; }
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
        if (total > n) t += fmt("[… and %zu more]\n", total - n);
        a.texto = "📁 Folder " + ruta_txt(p) + ":\n" + t;
        a.resumen = fmt("📁 %s (%zu entries)", nombre.c_str(), total);
        a.ok = true;
        return a;
    }
    auto como_video = [&]() {
        const Video v = ver_video(p, nombre);
        a.ok = v.ok;
        a.error = v.error;
        a.texto = v.texto;
        a.imagenes = v.laminas;
        a.resumen = v.resumen;
        return a;
    };
    const std::string cab = cabecera(p);  // (un vídeo no se lee entero: puede ser enorme)
    if (parece_video(cab)) return como_video();
    if (const auto t = fs::file_size(p, ec); !ec && t > (300u << 20)) { a.error = nombre + " is too big (" + gb(t) + ")"; return a; }
    std::string d;
    if (!leer_archivo(p, d)) { a.error = "can't be read: " + ruta_txt(p); return a; }
    const std::string tipo = mime(d);
    if (gif_animado(d) && hay_ffmpeg()) { if (como_video().ok) return a; a = Adjunto{}; }
    if (!tipo.empty()) {
        std::string g = legible_en_local(tipo) ? std::string() : a_jpg(p);  // (WebP: los motores locales no la leen)
        if (g.empty()) g = guardar_imagen(d);
        if (g.empty()) { a.error = "couldn't copy the image"; return a; }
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
            a.error = "reading PDF needs «pdftotext» (poppler: apt install poppler-utils · brew install poppler · "
                      "winget install oschwartz10612.Poppler)";
            return a;
        }
        texto = salida;
    } else if (parece_texto(d)) {
        texto = d;
    } else {
        if (const std::string g = contiene(cab.substr(0, 40), "avif") || empieza(cab, std::string("II*\0", 4)) || empieza(cab, std::string("MM\0*", 4)) ? a_jpg(p) : ""; !g.empty()) {
            a.imagenes.push_back(g);
            a.resumen = "🖼 " + nombre + " (" + gb(d.size()) + ")";
            a.ok = true;
            return a;
        }
        const bool heic = contiene(cab.substr(0, 40), "heic") || contiene(cab.substr(0, 40), "mif1");
        a.error = heic ? nombre + " is a HEIC photo (iPhone): save it as JPG first" : nombre + " is a binary file: only images, videos, text, code and PDF can be shown";
        return a;
    }
    const size_t bytes = texto.size();
    texto = sin_centro(texto, max_texto);
    a.texto = "📎 File " + ruta_txt(p) + (texto.size() < bytes ? fmt(" (%s; trimmed in the middle)", gb(bytes).c_str()) : std::string()) +
              ":\n```\n" + texto + (texto.empty() || texto.back() == '\n' ? "" : "\n") + "```";
    a.resumen = "📎 " + nombre + " (" + gb(bytes) + ")";
    a.ok = true;
    return a;
}

}  // namespace cece::adjuntos
