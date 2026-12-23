// cgrupo.hpp - 📦 El límite de memoria del contenedor (Docker, Kubernetes, systemd…) en Linux.
//
// /proc/meminfo enseña la RAM de todo el equipo, también dentro de un contenedor con un límite más bajo: sin mirarlo, el
// reparto del modelo contaría con memoria que no hay y el sistema mataría el programa a mitad de la carga.
#pragma once

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <string>

namespace cece::nucleo {

// Lo que queda libre (y el límite) del grupo de memoria de este programa y de los que lo contienen.  false: no hay límite.
inline bool memoria_cgrupo(uint64_t & limite, uint64_t & libre) {
#if defined(__linux__)
    limite = libre = UINT64_MAX;
    auto numero = [](const std::string & f, uint64_t & v) {
        std::ifstream i(f);
        return (bool) (i >> v);  // («max»: sin límite)
    };
    // Una carpeta del grupo y sus padres, hasta la raíz.
    auto subir = [&](const std::string & base, std::string camino, const char * f_limite, const char * f_uso, const char * inactivo,
                     const char * activo) {
        for (;;) {
            const std::string d = base + (camino == "/" ? "" : camino) + "/";
            uint64_t lim = 0, uso = 0;
            if (numero(d + f_limite, lim) && lim < (UINT64_MAX >> 4) && numero(d + f_uso, uso)) {
                // (la caché de archivos cuenta como usada, pero el sistema la suelta sin apuros)
                std::ifstream est(d + "memory.stat");
                std::string k;
                uint64_t v = 0, cache = 0;
                while (est >> k >> v) cache += k == inactivo ? v : k == activo ? v / 2 : 0;
                uso -= std::min(uso, cache);
                limite = std::min(limite, lim);
                libre = std::min(libre, lim - std::min(lim, uso));
            }
            if (camino.empty() || camino == "/") break;
            const size_t p = camino.rfind('/');
            camino = p == std::string::npos ? std::string() : camino.substr(0, p);
        }
    };
    std::ifstream f("/proc/self/cgroup");
    std::string l;
    while (std::getline(f, l)) {  // «0::/camino» (v2) · «4:memory:/camino» (v1)
        const size_t a = l.find(':'), b = a == std::string::npos ? a : l.find(':', a + 1);
        if (b == std::string::npos) continue;
        const std::string que = "," + l.substr(a + 1, b - a - 1) + ",", camino = l.substr(b + 1);
        if (que == ",,") subir("/sys/fs/cgroup", camino, "memory.max", "memory.current", "inactive_file", "active_file");
        else if (que.find(",memory,") != std::string::npos)
            subir("/sys/fs/cgroup/memory", camino, "memory.limit_in_bytes", "memory.usage_in_bytes", "total_inactive_file", "total_active_file");
    }
    return limite != UINT64_MAX;
#else
    (void) limite; (void) libre;
    return false;
#endif
}

}  // namespace cece::nucleo
