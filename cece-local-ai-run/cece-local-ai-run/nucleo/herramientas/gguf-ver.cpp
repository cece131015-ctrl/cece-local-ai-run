// gguf-ver: muestra claves y tensores de un GGUF con el lector propio del núcleo.
#include "../src/core/gguf.hpp"
#include <cstdio>
using namespace cece::nucleo;
int main(int argc, char ** argv) {
    if (argc < 2) { std::fprintf(stderr, "uso: gguf-ver modelo.gguf [-t]\n"); return 1; }
    Gguf g(argv[1]);
    for (auto & [k, v] : g.claves()) {
        if (k.rfind("tokenizer.ggml.", 0) == 0 && v.clase == Valor::Clase::Lista) { std::printf("%s = [%zu]\n", k.c_str(), v.lista.size()); continue; }
        if (v.clase == Valor::Clase::Texto) std::printf("%s = \"%.60s\"\n", k.c_str(), v.s.c_str());
        else if (v.clase == Valor::Clase::Lista) { std::printf("%s = [", k.c_str()); for (size_t i = 0; i < v.lista.size() && i < 8; ++i) std::printf("%g ", v.lista[i].real()); std::printf("%s]\n", v.lista.size() > 8 ? "..." : ""); }
        else std::printf("%s = %g\n", k.c_str(), v.real());
    }
    if (argc > 2) for (auto & t : g.tensores()) std::printf("  %-36s %-6s [%lld %lld %lld]\n", t.nombre.c_str(), info_tipo(t.tipo).nombre, (long long) t.ne[0], (long long) t.ne[1], (long long) t.ne[2]);
}
