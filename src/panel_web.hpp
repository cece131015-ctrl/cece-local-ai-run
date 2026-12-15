// panel_web.hpp - 🖥️ el panel web (panel/index.html) va dentro del programa.  Con CECE_PANEL_DIR se lee de esa carpeta
// (para cambiarlo sin recompilar).
#pragma once

#include "panel.hpp"
#include "util.hpp"

namespace cece {

inline std::string panel_html() {
    const std::string dir = entorno("CECE_PANEL_DIR");
    if (!dir.empty()) {
        std::string t;
        if (leer_archivo(ruta(dir) / "index.html", t)) return t;
    }
    for (const ArchivoIncrustado * a = kPanel; a->ruta; ++a)
        if (std::string(a->ruta) == "index.html") return std::string((const char *) a->datos, a->bytes);
    return "<!doctype html><title>cece</title><p>Falta el panel.";
}

}  // namespace cece
