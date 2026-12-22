// lector.hpp - 🔀 motor mixto: quien lee el prompt para el motor propio (ik_llama.cpp) y el motor propio escribe.
//
// ik_llama.cpp tiene núcleos muy afinados para leer muchos tokens a la vez; el motor propio, la cocina de expertos, el
// adivino y la escritura especulativa para escribir token a token.  Aquí se juntan: ik_llama.cpp lee lo nuevo del
// prompt y su caché K/V (y el estado de las capas recurrentes) se copia en la del motor propio, que calcula el último
// token del prompt y escribe la respuesta.  Si algo no cuadra (tamaños, tipos, formato), lee el motor propio.
#pragma once

#include "motor.hpp"

#include "../nucleo/src/modelos/modelo.hpp"

#include <chrono>
#include <cstring>

namespace cece {

// Arquitecturas de atención normal (su caché K/V pasa tal cual entre motores).
inline bool lector_atencion_normal(const std::string & arch) {
    return arch == "qwen2" || arch == "qwen3" || arch == "qwen3moe" || arch == "llama" || arch == "mistral3";
}

// Quien lee el prompt para el motor propio (ik_llama.cpp).
class Lector {
  public:
    virtual ~Lector() = default;
    virtual bool abierto() const = 0;
    virtual const char * nombre() const = 0;
    // Lee prompt[0, hasta) (lo que ya tenía no se relee) y deja en `st` la caché de las posiciones [desde, hasta).
    virtual bool leer(const std::vector<int32_t> & prompt, int desde, int hasta, nucleo::Estado & st) = 0;
    virtual void reiniciar() = 0;
    double tok_s() const { return tok_s_; }
    const std::string & motivo() const { return motivo_; }
    int leidos() const { return leidos_; }

  protected:
    double tok_s_ = 0;
    int leidos_ = 0;
    std::string motivo_;  // por qué no pudo leer la última vez (para --verbose)
    bool fallo(const char * m) { motivo_ = m; return false; }
};

}  // namespace cece
