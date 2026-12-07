// nucleo/src/core/gguf.hpp - lector propio de GGUF (formato v2/v3, también partido en varios archivos).
//
// Cabecera: "GGUF", versión, nº de tensores, nº de claves; después las claves (nombre, tipo, valor), la tabla de
// tensores (nombre, dimensiones, tipo, desplazamiento) y, alineados, los datos.
#pragma once

#include "../platform/archivo.hpp"
#include "../quant/tipos.hpp"

#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace cece::nucleo {

// Un valor de los metadatos: número, texto o lista.
struct Valor {
    enum class Clase { Nada, Entero, Real, Bool, Texto, Lista } clase = Clase::Nada;
    int64_t i = 0;
    double f = 0;
    bool b = false;
    std::string s;
    std::vector<Valor> lista;

    int64_t entero(int64_t def = 0) const {
        if (clase == Clase::Entero) return i;
        if (clase == Clase::Real) return (int64_t) f;
        if (clase == Clase::Bool) return b;
        return def;
    }
    double real(double def = 0) const {
        if (clase == Clase::Real) return f;
        if (clase == Clase::Entero) return (double) i;
        if (clase == Clase::Bool) return b;
        return def;
    }
};

struct InfoTensor {
    std::string nombre;
    Tipo tipo = Tipo::F32;
    int64_t ne[4] = {1, 1, 1, 1};
    int n_dims = 0;
    int archivo = 0;        // parte (split) en la que está
    uint64_t desplazamiento = 0;  // dentro del archivo (ya incluye el inicio de la zona de datos)
    uint64_t bytes = 0;

    int64_t elementos() const { return ne[0] * ne[1] * ne[2] * ne[3]; }
    size_t bytes_fila() const { return nucleo::bytes_fila(tipo, ne[0]); }
};

class Gguf {
  public:
    // Abre el primer archivo; si es "-00001-of-0000N.gguf" abre también las demás partes.
    explicit Gguf(const fs::path & primero);

    const Valor * clave(const std::string & k) const {
        auto it = claves_.find(k);
        return it == claves_.end() ? nullptr : &it->second;
    }
    int64_t entero(const std::string & k, int64_t def = 0) const {
        const Valor * v = clave(k);
        return v ? v->entero(def) : def;
    }
    double real(const std::string & k, double def = 0) const {
        const Valor * v = clave(k);
        return v ? v->real(def) : def;
    }
    std::string texto(const std::string & k, const std::string & def = "") const {
        const Valor * v = clave(k);
        return v && v->clase == Valor::Clase::Texto ? v->s : def;
    }
    // Lista de enteros (o un solo entero repetido n veces).
    std::vector<int64_t> enteros(const std::string & k, size_t n = 0, int64_t def = 0) const;
    std::vector<float> reales(const std::string & k, size_t n = 0, float def = 0) const;

    const InfoTensor * tensor(const std::string & nombre) const {
        auto it = indice_.find(nombre);
        return it == indice_.end() ? nullptr : &tensores_[it->second];
    }
    const std::vector<InfoTensor> & tensores() const { return tensores_; }
    const std::map<std::string, Valor> & claves() const { return claves_; }

    // Puntero a los datos de un tensor (mapeado) y archivos para lectura directa.
    const uint8_t * datos(const InfoTensor & t) { return archivos_[t.archivo]->mapear() + t.desplazamiento; }
    Archivo & archivo(int i) { return *archivos_[i]; }
    int n_archivos() const { return (int) archivos_.size(); }
    std::string arquitectura() const { return texto("general.architecture"); }

  private:
    std::map<std::string, Valor> claves_;
    std::vector<InfoTensor> tensores_;
    std::map<std::string, size_t> indice_;
    std::vector<std::unique_ptr<Archivo>> archivos_;

    void leer_parte(const fs::path & ruta, int idx);
};

}  // namespace cece::nucleo
