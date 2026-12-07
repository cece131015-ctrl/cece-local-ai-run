// tok-prueba: compara el tokenizador propio con los casos de prueba de llama.cpp (models/ggml-vocab-*.gguf.inp/.out)
#include "../src/tokenizador/tokenizador.hpp"
#include <cstdio>
#include <fstream>
#include <sstream>
using namespace cece::nucleo;
int main(int argc, char ** argv) {
    if (argc < 2) return 1;
    Gguf g(argv[1]);
    Tokenizador t(g);
    std::ifstream fi(std::string(argv[1]) + ".inp", std::ios::binary), fo(std::string(argv[1]) + ".out");
    std::stringstream ss;
    ss << fi.rdbuf();
    std::string todo = ss.str(), sep = "\n__ggml_vocab_test__\n";
    std::vector<std::string> casos;
    size_t p = 0;
    for (;;) {
        size_t q = todo.find(sep, p);
        if (q == std::string::npos) break;
        casos.push_back(todo.substr(p, q - p));
        p = q + sep.size();
    }
    int ok = 0, n = 0, ida = 0;
    std::string linea;
    for (auto & c : casos) {
        if (!std::getline(fo, linea)) break;
        std::vector<int32_t> esperado;
        std::stringstream ls(linea);
        int x;
        while (ls >> x) esperado.push_back(x);
        auto r = t.tokenizar(c, false, false);
        ++n;
        if (r == esperado) ++ok;
        else if (n - ok <= 3) {
            std::printf("  distinto en caso %d: '%.40s'\n    propio:", n, c.c_str());
            for (int v : r) std::printf(" %d", v);
            std::printf("\n    llama: %s\n", linea.c_str());
        }
        if (t.texto(r) == c) ++ida;
    }
    std::printf("%s (pre=%s): %d/%d iguales, texto de vuelta idéntico %d/%d\n", argv[1], t.pre().c_str(), ok, n, ida, n);
    return ok == n ? 0 : 1;
}
