// controladores.hpp - 🔎 al arrancar busca las gráficas del equipo, comprueba que su controlador sirve para IA
// (Vulkan funcionando y una versión reciente) y, si no, ofrece instalar el recomendado.  Nunca instala nada sin
// que el usuario diga que sí; los instaladores (winget, el gestor de paquetes, sudo...) piden lo suyo.
#pragma once

#include "util.hpp"

#include "../nucleo/src/kernels/vulkan/cocinero.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif
#include <vector>

namespace cece {

struct GraficaSistema {
    std::string nombre, fabricante, version_driver;  // lo que dice el sistema operativo
    uint32_t id_fabricante = 0;
};

struct EstadoGrafica {
    GraficaSistema sis;
    bool vulkan = false;          // Vulkan la ve
    std::string driver_vulkan;    // nombre y versión según Vulkan
    std::string problema;         // vacío: todo bien
    std::string consejo;          // qué instalar
    std::vector<std::string> orden;  // orden para instalarlo (vacío: se abre la página oficial)
    std::string pagina;           // página oficial de descarga
};

// Ejecuta una orden y devuelve lo que escribe (vacío si falla).
inline std::string salida_de(const std::string & orden) {
    std::string r;
#if defined(_WIN32)
    FILE * f = _popen(orden.c_str(), "r");
#else
    FILE * f = popen(orden.c_str(), "r");
#endif
    if (!f) return r;
    char b[4096];
    size_t n;
    while ((n = std::fread(b, 1, sizeof b, f)) > 0) r.append(b, n);
#if defined(_WIN32)
    _pclose(f);
#else
    pclose(f);
#endif
    return r;
}

inline std::string fabricante_por_id(uint32_t id) {
    switch (id) {
        case 0x10DE: return "NVIDIA";
        case 0x1002: case 0x1022: return "AMD";
        case 0x8086: return "Intel";
        case 0x106B: return "Apple";
        default: return "";
    }
}

// Gráficas según el sistema (aunque no tengan controlador).
inline std::vector<GraficaSistema> graficas_del_sistema() {
    std::vector<GraficaSistema> v;
#if defined(_WIN32)
    const std::string t = salida_de(
        "powershell -NoProfile -Command \"Get-CimInstance Win32_VideoController | ForEach-Object { "
        "$_.Name + '|' + $_.DriverVersion + '|' + $_.PNPDeviceID }\" 2>nul");
    for (const std::string & l : partir(t, '\n')) {
        const auto p = partir(recortar(l), '|');
        if (p.size() < 3 || recortar(p[0]).empty()) continue;
        GraficaSistema g;
        g.nombre = recortar(p[0]);
        g.version_driver = recortar(p[1]);
        const std::string pnp = minus(p[2]);
        const size_t ven = pnp.find("ven_");
        if (ven != std::string::npos) g.id_fabricante = (uint32_t) std::strtoul(pnp.substr(ven + 4, 4).c_str(), nullptr, 16);
        g.fabricante = fabricante_por_id(g.id_fabricante);
        if (contiene(minus(g.nombre), "microsoft basic") || contiene(minus(g.nombre), "remote")) g.fabricante = "";
        v.push_back(g);
    }
#elif defined(__linux__)
    const std::string t = salida_de("lspci -nn 2>/dev/null");
    for (const std::string & l : partir(t, '\n')) {
        if (!contiene(l, "VGA") && !contiene(l, "3D controller") && !contiene(l, "Display controller")) continue;
        GraficaSistema g;
        const size_t dos = l.find(": ");
        g.nombre = recortar(dos == std::string::npos ? l : l.substr(dos + 2));
        // [10de:2684] -> fabricante 10de
        for (size_t i = l.find('['); i != std::string::npos; i = l.find('[', i + 1)) {
            if (i + 10 < l.size() && l[i + 5] == ':' && l[i + 10] == ']') {
                g.id_fabricante = (uint32_t) std::strtoul(l.substr(i + 1, 4).c_str(), nullptr, 16);
                break;
            }
        }
        g.fabricante = fabricante_por_id(g.id_fabricante);
        if (g.id_fabricante == 0x10DE) g.version_driver = recortar(salida_de("nvidia-smi --query-gpu=driver_version --format=csv,noheader 2>/dev/null"));
        v.push_back(g);
    }
#elif defined(__APPLE__)
    const std::string t = salida_de("system_profiler SPDisplaysDataType 2>/dev/null | grep 'Chipset Model'");
    for (const std::string & l : partir(t, '\n')) {
        const size_t p = l.find(':');
        if (p == std::string::npos) continue;
        GraficaSistema g;
        g.nombre = recortar(l.substr(p + 1));
        g.fabricante = contiene(g.nombre, "Apple") ? "Apple" : contiene(g.nombre, "AMD") || contiene(g.nombre, "Radeon") ? "AMD" : contiene(g.nombre, "Intel") ? "Intel" : "";
        v.push_back(g);
    }
#endif
    return v;
}

// ¿Qué distribución?  (para elegir el gestor de paquetes)
inline std::string familia_linux() {
    std::string t;
    if (!leer_archivo("/etc/os-release", t)) return "";
    t = minus(t);
    if (contiene(t, "ubuntu") || contiene(t, "debian") || contiene(t, "mint") || contiene(t, "pop")) return "debian";
    if (contiene(t, "fedora") || contiene(t, "rhel") || contiene(t, "centos") || contiene(t, "rocky")) return "fedora";
    if (contiene(t, "arch") || contiene(t, "manjaro") || contiene(t, "endeavour") || contiene(t, "cachyos")) return "arch";
    if (contiene(t, "opensuse") || contiene(t, "suse")) return "suse";
    return "";
}

inline void recomendar(EstadoGrafica & e) {
    const std::string & f = e.sis.fabricante;
#if defined(_WIN32)
    if (f == "NVIDIA") {
        e.consejo = "el controlador más reciente de NVIDIA (Game Ready o Studio, con Vulkan y CUDA) desde la NVIDIA App";
        e.pagina = "https://www.nvidia.com/en-us/software/nvidia-app/";
    } else if (f == "AMD") {
        e.consejo = "AMD Software: Adrenalin Edition (controlador con Vulkan) con su herramienta de detección automática";
        e.pagina = "https://www.amd.com/en/support/download/drivers.html";
    } else if (f == "Intel") {
        e.consejo = "el Intel Driver & Support Assistant, que instala el controlador gráfico más reciente (con Vulkan)";
        e.orden = {"winget", "install", "-e", "--id", "Intel.IntelDriverAndSupportAssistant"};
        e.pagina = "https://www.intel.com/content/www/us/en/support/detect.html";
    }
#elif defined(__linux__)
    const std::string fam = familia_linux();
    if (f == "NVIDIA") {
        e.consejo = "el controlador propietario de NVIDIA recomendado para tu sistema (trae Vulkan y CUDA)";
        if (fam == "debian") e.orden = {"sudo", "ubuntu-drivers", "install"};
        else if (fam == "fedora") e.orden = {"sudo", "dnf", "install", "-y", "akmod-nvidia", "xorg-x11-drv-nvidia-cuda"};
        else if (fam == "arch") e.orden = {"sudo", "pacman", "-S", "--needed", "nvidia", "nvidia-utils", "vulkan-icd-loader"};
        e.pagina = "https://www.nvidia.com/en-us/drivers/";
    } else if (f == "AMD" || f == "Intel") {
        e.consejo = std::string("los controladores Vulkan de Mesa (") + (f == "AMD" ? "RADV" : "ANV") + ") y el cargador de Vulkan";
        if (fam == "debian") e.orden = {"sudo", "apt", "install", "-y", "mesa-vulkan-drivers", "libvulkan1"};
        else if (fam == "fedora") e.orden = {"sudo", "dnf", "install", "-y", "mesa-vulkan-drivers", "vulkan-loader"};
        else if (fam == "arch") e.orden = {"sudo", "pacman", "-S", "--needed", f == "AMD" ? "vulkan-radeon" : "vulkan-intel", "vulkan-icd-loader"};
        else if (fam == "suse") e.orden = {"sudo", "zypper", "install", "-y", "Mesa-vulkan-device-select", "libvulkan1"};
        e.pagina = "https://docs.mesa3d.org/download.html";
    }
#endif
}

// Revisa cada gráfica: ¿la ve Vulkan?, ¿controlador reciente?
inline std::vector<EstadoGrafica> revisar_graficas() {
    std::vector<EstadoGrafica> r;
    std::string err;
    const std::vector<nucleo::InfoGpu> vk = nucleo::listar_gpus_vulkan(&err);
    for (const GraficaSistema & g : graficas_del_sistema()) {
        if (g.fabricante.empty() || g.fabricante == "Apple") continue;  // virtuales / Apple (va por Metal)
        EstadoGrafica e;
        e.sis = g;
        for (const nucleo::InfoGpu & v : vk) {
            if (v.software || v.id_fabricante != g.id_fabricante) continue;
            e.vulkan = true;
            e.driver_vulkan = v.driver.empty() ? v.nombre : v.driver + " " + v.info_driver;
            // Versiones mínimas razonables para IA con Vulkan.
            if (v.id_fabricante == 0x10DE) {
                const uint32_t mayor = (v.version_driver >> 22) & 0x3ff;
                if (mayor > 0 && mayor < 535) e.problema = fmt("controlador NVIDIA %u: antiguo para IA (mejor 550 o más nuevo)", mayor);
            } else if (contiene(minus(v.driver), "mesa") || contiene(minus(v.info_driver), "mesa")) {
                const size_t p = v.info_driver.find("Mesa ");
                const int mesa = p == std::string::npos ? 0 : std::atoi(v.info_driver.c_str() + p + 5);
                if (mesa > 0 && mesa < 23) e.problema = fmt("Mesa %d: antiguo para IA (mejor 23 o más nuevo)", mesa);
            }
            if (((v.version_api >> 22) & 0x7F) == 1 && ((v.version_api >> 12) & 0x3FF) < 2)
                e.problema = "el controlador solo tiene Vulkan 1.0/1.1: actualízalo";
            break;
        }
        if (!e.vulkan) e.problema = err.empty() || !vk.empty() ? "Vulkan no la ve: falta el controlador o es muy antiguo" : err;
        if (!e.problema.empty()) recomendar(e);
        r.push_back(e);
    }
    return r;
}

inline bool consola_interactiva() {
#if defined(_WIN32)
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

// Muestra el estado y, si algo falla, ofrece instalar lo recomendado (pregunta antes, por defecto no).
inline void ofrecer_controladores(const std::vector<EstadoGrafica> & est, bool preguntar_siempre) {
    for (const EstadoGrafica & e : est) {
        if (e.problema.empty()) {
            if (preguntar_siempre)
                std::printf("  ✓ %s · %s\n", e.sis.nombre.c_str(), e.driver_vulkan.c_str());
            continue;
        }
        std::printf("%s  ⚠ %s: %s%s\n", AMARILLO, e.sis.nombre.c_str(), e.problema.c_str(), RESET);
        if (e.consejo.empty()) continue;
        std::printf("    Recomendado para IA: %s.\n", e.consejo.c_str());
        std::string linea;
        for (const auto & p : e.orden) linea += (linea.empty() ? "" : " ") + p;
        const bool hay_orden = !e.orden.empty();
        if (!consola_interactiva()) {
            std::printf("    %s %s\n", hay_orden ? "Para instalarlo:" : "Descárgalo de:", hay_orden ? linea.c_str() : e.pagina.c_str());
            continue;
        }
        std::printf("    ¿%s ahora? [s/N] ", hay_orden ? ("Instalarlo (" + linea + ")").c_str() : ("Abrir la página oficial (" + e.pagina + ")").c_str());
        std::fflush(stdout);
        std::string r;
        if (!leer_linea(r)) { std::printf("\n"); continue; }
        r = minus(recortar(r));
        if (r != "s" && r != "si" && r != "sí" && r != "y" && r != "yes") {
            std::printf("    Puedes hacerlo cuando quieras con: cece-local-ai-run graficas\n");
            continue;
        }
        int rc;
        if (hay_orden) rc = ejecutar(e.orden);
        else {
#if defined(_WIN32)
            rc = ejecutar({"cmd", "/c", "start", "", e.pagina});
#elif defined(__APPLE__)
            rc = ejecutar({"open", e.pagina});
#else
            rc = ejecutar({"xdg-open", e.pagina});
#endif
        }
        if (rc == 0) std::printf("%s    ✓ Hecho. Reinicia el equipo si el instalador lo pide y vuelve a abrir cece-local-ai-run.%s\n", VERDE, RESET);
        else std::printf("%s    ✗ No se pudo (código %d). Página oficial: %s%s\n", ROJO, rc, e.pagina.c_str(), RESET);
    }
}

}  // namespace cece
