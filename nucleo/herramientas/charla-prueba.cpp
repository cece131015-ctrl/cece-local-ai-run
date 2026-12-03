// charla-prueba: plantilla + tokens + 32 tokens voraces con el motor propio (para comparar con llama.cpp).
#include "../src/charla/charla.hpp"
#include <cstdio>
#include <fstream>
using namespace cece::nucleo;
int main(int argc, char ** argv) {
    OpcionesCharla o;
    o.contexto = 512;
    Charla ch(argv[1], o);
    PensarCharla pz;
    pz.activo = argc > 2 && std::string(argv[2]) == "1";
    std::vector<MensajeCharla> h = {{"user", "Hola, ¿qué tal? Cuéntame algo de 2+2.", ""}, {"assistant", "Son 4.", "2+2=4"}, {"user", "¿Y 3+3?", ""}};
    const std::string p = ch.renderizar(h, "Eres útil.", pz);
    std::ofstream("/tmp/prompt_cece.txt") << p;
    auto t = ch.tokenizador().tokenizar(p, true);
    std::printf("tokens prompt %zu:", t.size());
    for (auto x : t) std::printf(" %d", x);
    ch.muestreo.temp = 0;
    ch.muestreo.ignorar_fin = true;
    int olv = 0;
    std::vector<int32_t> ids;
    std::printf("\n%s\n", ch.descripcion().c_str());
    auto r = ch.responder(h, "Eres útil.", pz, 32, olv, [&](const std::string &, bool) { return true; });
    std::printf("respuesta (%d tokens, %.1f tok/s, %d leídos, %d reutilizados): razón=%zu bytes texto=%zu bytes %s\n", r.tokens, r.tok_s, r.leidos, r.reutilizados, r.razonamiento.size(), r.texto.size(), r.error.c_str());
    std::printf("genera:");
    for (auto x : ch.generados()) std::printf(" %d", x);
    std::printf("\n");
    // segundo turno: debe reutilizar memoria
    h.push_back({"assistant", r.texto, r.razonamiento});
    h.push_back({"user", "Gracias", ""});
    auto r2 = ch.responder(h, "Eres útil.", pz, 8, olv, [&](const std::string &, bool) { return true; });
    std::printf("turno 2: %d leídos, %d reutilizados\n", r2.leidos, r2.reutilizados);
}
