// vista_kv.hpp - cómo está guardada en la RAM la memoria K/V de una capa (la que usa LadoKV, modelos/memoria_kv.hpp) y cómo
// la leen los núcleos de la atención.
//
// Va en bloques de 256 posiciones.  Dentro de un bloque, cabeza a cabeza: todas las filas de una cabeza seguidas, que es como
// las recorre la atención (con contextos largos lo que más tarda es traerlas de la RAM).  Tres tamaños:
//   Q8 (de serie)  8 bits por número y una escala cada 32, como el Q8_0 de ggml: 4 veces menos RAM que en float y, con
//                  muchos tokens, más del doble de rápido.
//   F16            16 bits (--precision strict o --kv f16)
//   F32            sin comprimir (para comparar en las pruebas)
#pragma once

#include <cstddef>
#include <cstdint>

namespace cece::nucleo {

enum class TipoKV : uint8_t { F32 = 0, F16 = 1, Q8 = 2 };

constexpr int64_t kFilasKV = 256;  // posiciones por bloque
constexpr int64_t kGrupoKV = 32;   // números por escala (Q8)

struct FormaKV {
    TipoKV tipo = TipoKV::F32;
    int64_t d = 0;  // números por fila de una cabeza
    int64_t grupos() const { return (d + kGrupoKV - 1) / kGrupoKV; }
    size_t bytes_numeros() const { return (size_t) (tipo == TipoKV::F32 ? 4 : tipo == TipoKV::F16 ? 2 : 1); }
    // Las escalas van detrás de las filas de la cabeza.
    size_t ini_escalas() const { return ((size_t) (kFilasKV * d) * bytes_numeros() + 63) & ~(size_t) 63; }
    size_t bytes_cabeza() const { return (ini_escalas() + (tipo == TipoKV::Q8 ? (size_t) (kFilasKV * grupos()) * 4 : 0) + 63) & ~(size_t) 63; }
};

// Una cabeza (o la fila entera, si la capa no la reparte): la fila j es la j % 256 de las que empiezan en bloques[j / 256] + ini.
// (Solo datos, sin funciones: lo usan los archivos que se compilan aparte para AVX2 y AVX-512.)
struct VistaKV {
    TipoKV tipo = TipoKV::F32;
    int64_t d = 0, grupos = 0;             // números por fila y escalas por fila
    size_t ini = 0, escalas = 0;           // dónde empiezan sus filas dentro del bloque y, desde ahí, sus escalas
    const uint8_t * const * bloques = nullptr;
};

}  // namespace cece::nucleo
