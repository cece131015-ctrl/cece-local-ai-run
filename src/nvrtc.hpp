// nvrtc.hpp - 🟩 la biblioteca de NVIDIA con la que Cece Gigant Model Motor prepara sus programas para tu gráfica.
//
// Sin ella no puede usar CUDA y una NVIDIA va por Vulkan, que es más lento.  No viene con el controlador: es del CUDA Toolkit, y
// NVIDIA la publica suelta en PyPI (nvidia-cuda-nvrtc-cu12).  Se baja de ahí una vez (unos 80 MB), con su suma comprobada, y se queda en
// la carpeta «runtime» de Cece con su licencia.  Vale para las RTX 30 o más nuevas; las demás van con Vulkan de todas formas.
#pragma once

#include "catalogo.hpp"
#include "claves_api.hpp"
#include "equipo.hpp"

#include <string>
#include <vector>

namespace cece::nvrtc {

struct Paquete {
    const char * url, * suma;
    uint64_t bytes;
    std::vector<std::pair<const char *, const char *>> archivos;  // (dentro del paquete, cómo se llama aquí)
};

inline const Paquete * paquete() {
#if defined(_WIN32) && (defined(_M_X64) || defined(__x86_64__))
    static const Paquete p{"https://files.pythonhosted.org/packages/52/de/823919be3b9d0ccbf1f784035423c5f18f4267fb0123558d58b813c6ec86/nvidia_cuda_nvrtc_cu12-12.9.86-py3-none-win_amd64.whl",
                           "72972ebdcf504d69462d3bcd67e7b81edd25d0fb85a2c46d3ea3517666636349", 76408187,
                           {{"nvidia/cuda_nvrtc/bin/nvrtc-builtins64_129.dll", "nvrtc-builtins64_129.dll"},
                            {"nvidia_cuda_nvrtc_cu12-12.9.86.dist-info/licenses/License.txt", "NVRTC-LICENSE.txt"},
                            {"nvidia/cuda_nvrtc/bin/nvrtc64_120_0.dll", "nvrtc64_120_0.dll"}}};
    return &p;
#elif defined(__linux__) && !defined(__ANDROID__) && defined(__x86_64__)
    static const Paquete p{"https://files.pythonhosted.org/packages/b8/85/e4af82cc9202023862090bfca4ea827d533329e925c758f0cde964cb54b7/nvidia_cuda_nvrtc_cu12-12.9.86-py3-none-manylinux2010_x86_64.manylinux_2_12_x86_64.whl",
                           "210cf05005a447e29214e9ce50851e83fc5f4358df8b453155d5e1918094dcb4", 89568129,
                           {{"nvidia/cuda_nvrtc/lib/libnvrtc-builtins.so.12.9", "libnvrtc-builtins.so.12.9"},
                            {"nvidia_cuda_nvrtc_cu12-12.9.86.dist-info/licenses/License.txt", "NVRTC-LICENSE.txt"},
                            {"nvidia/cuda_nvrtc/lib/libnvrtc.so.12", "libnvrtc.so.12"}}};
    return &p;
#else
    return nullptr;  // (macOS usa Metal; en los ARM, Vulkan)
#endif
}

inline fs::path carpeta() { return carpeta_datos() / "runtime"; }
inline bool lista(const fs::path & dir) {
    const Paquete * p = paquete();
    std::error_code ec;
    return p && fs::exists(dir / p->archivos.back().second, ec) && fs::exists(dir / p->archivos.front().second, ec);
}

// Un archivo de un .zip (un .whl lo es), ya en la memoria.  false: no está, o no se entiende.
inline bool sacar_de_zip(const std::string & z, const std::string & nombre, std::string & datos) {
    const auto n2 = [&](size_t i) { return i + 2 <= z.size() ? (uint32_t) (uint8_t) z[i] | (uint32_t) (uint8_t) z[i + 1] << 8 : 0u; };
    const auto n4 = [&](size_t i) { return n2(i) | n2(i + 2) << 16; };
    if (z.size() < 22) return false;
    size_t fin = z.size() - 22;  // el índice está al final
    while (fin > 0 && z.compare(fin, 4, "PK\5\6") != 0) --fin;
    if (z.compare(fin, 4, "PK\5\6") != 0) return false;
    size_t i = n4(fin + 16);
    for (uint32_t k = n2(fin + 10); k > 0 && i + 46 <= z.size() && z.compare(i, 4, "PK\1\2") == 0; --k) {
        const uint32_t metodo = n2(i + 10), dentro = n4(i + 20), fuera = n4(i + 24), ln = n2(i + 28), le = n2(i + 30), lc = n2(i + 32), sitio = n4(i + 42);
        if (z.compare(i + 46, ln, nombre) == 0) {
            const size_t a = (size_t) sitio + 30 + n2(sitio + 26) + n2(sitio + 28);
            if (a + dentro > z.size() || fuera > (300u << 20)) return false;
            if (metodo == 0) { datos.assign(z, a, dentro); return datos.size() == fuera; }
            if (metodo != 8) return false;
#if !defined(CECE_EQUIPO_SIN_STB)
            datos.resize(fuera);
            return stbi_zlib_decode_noheader_buffer(datos.data(), (int) fuera, z.data() + a, (int) dentro) == (int) fuera;
#else
            return false;
#endif
        }
        i += 46 + ln + le + lc;
    }
    return false;
}

// La baja y la deja puesta.  Vacío: ya está; si no, por qué no.
inline std::string conseguir(const fs::path & dir = carpeta()) {
    const Paquete * p = paquete();
    if (!p) return "there's no NVIDIA library for this kind of computer";
    if (lista(dir)) return "";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path bajada = dir / "nvrtc.part";
    const std::string prueba = entorno("CECE_PRUEBA_NVRTC");  // (las pruebas la bajan de otro sitio, con otra suma: «URL|suma»)
    const size_t b = prueba.find('|');
    const std::string url = b == std::string::npos ? p->url : prueba.substr(0, b), suma = b == std::string::npos ? p->suma : prueba.substr(b + 1);
    std::string err, z, d;
    if (!bajar_a_parte({"curl", "-fL"}, url, bajada, b == std::string::npos ? p->bytes : 0, err)) return err;
    if (!leer_archivo(bajada, z)) return "couldn't read what was downloaded";
    fs::remove(bajada, ec);
    if (sha256_hex(z) != suma) return "the download is damaged";
    for (const auto & [de, a] : p->archivos) {  // (la principal, la última: si está, están todas)
        if (!sacar_de_zip(z, de, d)) return std::string("the package doesn't have ") + a;
        const fs::path nuevo = dir / (std::string(a) + ".nuevo");
        if (!escribir_archivo(nuevo, d)) return "couldn't write it (is the disk full?)";
        fs::rename(nuevo, dir / a, ec);
        if (ec) return "couldn't write it: " + ec.message();
    }
    return "";
}

}  // namespace cece::nvrtc
