// panel_web.hpp - 🖥️ el panel web (panel/index.html) va dentro del programa.  Con CECE_PANEL_DIR se lee de esa carpeta
// (para cambiarlo sin recompilar).
#pragma once

#include "panel.hpp"
#include "util.hpp"

namespace cece {

// Un archivo del panel (index.html, movil.html…); "" si no está.
inline std::string archivo_panel(const std::string & nombre) {
    const std::string dir = entorno("CECE_PANEL_DIR");
    if (!dir.empty()) {
        std::string t;
        if (leer_archivo(ruta(dir) / nombre, t)) return t;
    }
    for (const ArchivoIncrustado * a = kPanel; a->ruta; ++a)
        if (std::string(a->ruta) == nombre) return std::string((const char *) a->datos, a->bytes);
    return "";
}

// Lo que comparten las páginas (la del ordenador y la del móvil) va en su archivo: «/*CECE:medios.js*/» se cambia por él.
inline std::string con_comun(std::string h) {
    for (size_t i = 0; (i = h.find("/*CECE:", i)) != std::string::npos;) {
        const size_t f = h.find("*/", i);
        if (f == std::string::npos) break;
        const std::string t = archivo_panel(h.substr(i + 7, f - i - 7));
        h.replace(i, f + 2 - i, t);
        i += t.size();
    }
    return h;
}

inline std::string panel_html() {
    const std::string h = con_comun(archivo_panel("index.html"));
    return h.empty() ? "<!doctype html><title>cece</title><p>The panel is missing." : h;
}

}  // namespace cece
