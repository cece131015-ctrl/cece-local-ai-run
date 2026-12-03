// gpu-prueba: lista las GPUs (Vulkan) y comprueba el producto matriz-vector de cada formato contra la CPU.
#include "../src/kernels/vulkan/cocinero.hpp"
#include "../src/core/gguf.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
using namespace cece::nucleo;
int main(int argc, char ** argv) {
    std::string err;
    auto gpus = listar_gpus_vulkan(&err);
    if (gpus.empty()) { std::printf("sin GPU: %s\n", err.c_str()); return 1; }
    for (auto & g : gpus) std::printf("GPU %d: %s (%s, %s) VRAM %.1f GB, driver %s %s\n", g.indice, g.nombre.c_str(), g.fabricante.c_str(),
                                      g.discreta ? "dedicada" : g.integrada ? "integrada" : g.software ? "software" : "otra",
                                      g.vram / 1073741824.0, g.driver.c_str(), g.info_driver.c_str());
    auto c = Cocinero::crear(-1, 0, err);
    if (!c) { std::printf("cocinero: %s\n", err.c_str()); return 1; }
    std::printf("usando %s, límite %.1f GB\n", c->gpu().nombre.c_str(), c->limite() / 1073741824.0);
    if (argc < 2) return 0;
    // Prueba con los pesos de un GGUF: cada tensor 2D de formato conocido, con 3 tokens (matvec) y 40 (matmul por bloques).
    const int nt = argc > 2 ? std::atoi(argv[2]) : 3;
    Gguf g(argv[1]);
    Hilos h(2);
    std::mt19937 rng(1);
    std::normal_distribution<float> nd(0, 1);
    int ok = 0, n = 0;
    for (auto & t : g.tensores()) {
        if (t.n_dims < 2 || !c->sabe(t.tipo) || t.ne[0] % 32) continue;
        Peso w;
        w.tipo = t.tipo; w.ne[0] = t.ne[0]; w.ne[1] = t.ne[1]; w.ne[2] = t.ne[2];
        w.nb1 = t.bytes_fila(); w.nb2 = w.nb1 * t.ne[1]; w.datos = g.datos(t);
        std::vector<float> x(nt * w.ne[0]), y1(nt * w.ne[1]), y2(nt * w.ne[1]);
        for (auto & v : x) v = nd(rng);
#if defined(_WIN32)
        _putenv_s("CECE_NUCLEO_FLOAT", "1");
#else
        setenv("CECE_NUCLEO_FLOAT", "1", 1);
#endif
        matmul(h, w, x.data(), w.ne[0], y1.data(), w.ne[1], nt, w.ne[2] - 1);
        if (!c->subir_peso(w)) continue;
        usar_cocinero(c.get());
        matmul(h, w, x.data(), w.ne[0], y2.data(), w.ne[1], nt, w.ne[2] - 1);
        usar_cocinero(nullptr);
        double md = 0, mx = 0;
        for (size_t i = 0; i < y1.size(); ++i) { md = std::max(md, (double) std::fabs(y1[i] - y2[i])); mx = std::max(mx, (double) std::fabs(y1[i])); }
        const bool bien = md <= 1e-4 * std::max(1.0, mx);
        ok += bien; ++n;
        if (!bien || n <= 12) std::printf("  %-32s %-5s [%lld x %lld x %lld] dif %.2e (máx %.2f) %s\n", t.nombre.c_str(), info_tipo(t.tipo).nombre, (long long) w.ne[0], (long long) w.ne[1], (long long) w.ne[2], md, mx, bien ? "ok" : "MAL");
        c->liberar(w.gpu);
    }
    std::printf("%d/%d tensores iguales en GPU y CPU con %d tokens (subidos %.1f MB, %llu envíos, %llu por bloques)\n", ok, n, nt, c->est.bytes_subidos / 1048576.0, (unsigned long long) c->est.envios, (unsigned long long) c->est.gemm);
    return ok == n ? 0 : 2;
}
