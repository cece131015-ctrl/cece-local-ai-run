// charla-prueba: plantilla + tokens + 32 tokens voraces con el motor propio (para comparar con llama.cpp).
//   charla-prueba modelo.gguf --especulativa-igual   el texto sale idéntico con y sin escritura especulativa, voraz y
//                                                    al azar (temperatura 0,8, misma semilla); también proponiendo
//                                                    en cada token (muchos rechazos que deshacer)
#include "../src/charla/charla.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
using namespace cece::nucleo;

// ⚡ La escritura especulativa solo adelanta trabajo: cada token se elige con los mismos logits y el mismo número al
// azar que sin ella, así que el texto tiene que salir igual token a token.
static int especulativa_igual(const char * modelo) {
    bool todo = true;
    for (float temp : {0.0f, 0.8f}) {
        uint64_t huella[4] = {};
        int propuestos[4] = {}, aceptados[4] = {};
        for (int esp = 0; esp < 4; ++esp) {
            OpcionesCharla o;
            o.contexto = 1024;
            o.especulativa = esp >= 1;
            o.borrador_forzado = esp == 2;
            o.borrador_propio_forzado = esp == 3;  // ⚡ el borrador propio en cada token (si el modelo puede)
            Charla ch(modelo, o);
            ch.muestreo.temp = temp;
            ch.muestreo.semilla = 1234;
            ch.muestreo.ignorar_fin = true;
            std::vector<MensajeCharla> h = {{"user", "uno dos tres uno dos tres uno dos tres uno dos tres", ""}};
            int olv = 0;
            const auto r = ch.responder(h, "", PensarCharla{}, 200, olv, [](const std::string &, bool) { return true; });
            huella[esp] = r.huella;
            propuestos[esp] = r.propuestos;
            aceptados[esp] = r.aceptados;
        }
        const bool igual = huella[0] == huella[1] && huella[0] == huella[2] && huella[0] == huella[3];
        todo = todo && igual;
        std::printf("temperatura %.1f: %s (con especulativa: %d propuestos, %d aceptados; proponiendo siempre: %d, %d; borrador propio siempre: %d, %d)\n",
                    temp, igual ? "IGUAL" : "DISTINTO", propuestos[1], aceptados[1], propuestos[2], aceptados[2], propuestos[3], aceptados[3]);
    }
    return todo ? 0 : 2;
}

int main(int argc, char ** argv) {
    if (argc > 2 && !std::strcmp(argv[2], "--especulativa-igual")) return especulativa_igual(argv[1]);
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
