// nucleo/src/core/gguf.cpp - lector GGUF.
#include "gguf.hpp"

#include <cstdio>
#include <regex>
#include <stdexcept>

namespace cece::nucleo {

namespace {

enum TipoGguf : uint32_t {
    U8 = 0, I8 = 1, U16 = 2, I16 = 3, U32 = 4, I32 = 5, F32 = 6, BOOL = 7, STRING = 8, ARRAY = 9, U64 = 10, I64 = 11, F64 = 12,
};

// Lee la cabecera con lecturas directas (no hace falta mapear para esto).
class Lector {
  public:
    explicit Lector(Archivo & a) : a_(a) {}
    template <typename T> T leer() {
        T v {};
        traer(&v, sizeof(T));
        return v;
    }
    std::string texto() {
        const uint64_t n = leer<uint64_t>();
        if (n > (1ull << 30)) throw std::runtime_error("GGUF dañado (texto demasiado largo)");
        std::string s(n, '\0');
        traer(s.data(), n);
        return s;
    }
    uint64_t pos() const { return pos_; }

  private:
    Archivo & a_;
    uint64_t pos_ = 0;
    std::vector<uint8_t> buf_;
    uint64_t buf_ini_ = 0;

    void traer(void * dst, uint64_t n) {
        uint8_t * d = (uint8_t *) dst;
        while (n > 0) {
            if (pos_ < buf_ini_ || pos_ >= buf_ini_ + buf_.size()) {
                const uint64_t quedan = a_.tam() > pos_ ? a_.tam() - pos_ : 0;
                if (quedan == 0) throw std::runtime_error("GGUF cortado");
                buf_.resize((size_t) std::min<uint64_t>(quedan, 1 << 20));
                if (!a_.leer(pos_, buf_.data(), buf_.size())) throw std::runtime_error("no se pudo leer el GGUF");
                buf_ini_ = pos_;
            }
            const uint64_t off = pos_ - buf_ini_;
            const uint64_t k = std::min<uint64_t>(n, buf_.size() - off);
            std::memcpy(d, buf_.data() + off, k);
            d += k;
            pos_ += k;
            n -= k;
        }
    }
};

Valor leer_valor(Lector & l, uint32_t tipo) {
    Valor v;
    switch (tipo) {
        case U8: v.clase = Valor::Clase::Entero; v.i = l.leer<uint8_t>(); break;
        case I8: v.clase = Valor::Clase::Entero; v.i = l.leer<int8_t>(); break;
        case U16: v.clase = Valor::Clase::Entero; v.i = l.leer<uint16_t>(); break;
        case I16: v.clase = Valor::Clase::Entero; v.i = l.leer<int16_t>(); break;
        case U32: v.clase = Valor::Clase::Entero; v.i = l.leer<uint32_t>(); break;
        case I32: v.clase = Valor::Clase::Entero; v.i = l.leer<int32_t>(); break;
        case U64: v.clase = Valor::Clase::Entero; v.i = (int64_t) l.leer<uint64_t>(); break;
        case I64: v.clase = Valor::Clase::Entero; v.i = l.leer<int64_t>(); break;
        case F32: v.clase = Valor::Clase::Real; v.f = l.leer<float>(); break;
        case F64: v.clase = Valor::Clase::Real; v.f = l.leer<double>(); break;
        case BOOL: v.clase = Valor::Clase::Bool; v.b = l.leer<uint8_t>() != 0; break;
        case STRING: v.clase = Valor::Clase::Texto; v.s = l.texto(); break;
        case ARRAY: {
            v.clase = Valor::Clase::Lista;
            const uint32_t sub = l.leer<uint32_t>();
            const uint64_t n = l.leer<uint64_t>();
            if (n > (1ull << 28)) throw std::runtime_error("GGUF dañado (lista demasiado larga)");
            v.lista.reserve((size_t) n);
            for (uint64_t k = 0; k < n; ++k) v.lista.push_back(leer_valor(l, sub));
            break;
        }
        default: throw std::runtime_error("GGUF: tipo de valor desconocido " + std::to_string(tipo));
    }
    return v;
}

}  // namespace

Gguf::Gguf(const fs::path & primero) {
    leer_parte(primero, 0);
    // ¿Partido?  nombre-00001-of-00003.gguf
    static const std::regex re(R"(^(.*)-(\d{5})-of-(\d{5})\.gguf$)");
    std::smatch m;
    const std::string nombre = primero.filename().string();
    if (std::regex_match(nombre, m, re)) {
        const int total = std::stoi(m[3].str());
        for (int i = 2; i <= total; ++i) {
            char sufijo[64];
            std::snprintf(sufijo, sizeof sufijo, "-%05d-of-%05d.gguf", i, total);
            leer_parte(primero.parent_path() / (m[1].str() + sufijo), i - 1);
        }
    }
}

void Gguf::leer_parte(const fs::path & ruta, int idx) {
    auto a = std::make_unique<Archivo>(ruta);
    Lector l(*a);
    const uint32_t magia = l.leer<uint32_t>();
    if (magia != 0x46554747u) throw std::runtime_error(ruta.string() + " no es un GGUF");
    const uint32_t version = l.leer<uint32_t>();
    if (version < 2 || version > 3) throw std::runtime_error("versión de GGUF no soportada: " + std::to_string(version));
    const uint64_t n_tensores = l.leer<uint64_t>();
    const uint64_t n_claves = l.leer<uint64_t>();
    for (uint64_t k = 0; k < n_claves; ++k) {
        std::string nombre = l.texto();
        const uint32_t tipo = l.leer<uint32_t>();
        Valor v = leer_valor(l, tipo);
        if (idx == 0 || !claves_.count(nombre)) claves_[std::move(nombre)] = std::move(v);
    }
    uint32_t alineacion = 32;
    if (const Valor * v = clave("general.alignment")) alineacion = (uint32_t) v->entero(32);
    std::vector<InfoTensor> nuevos;
    for (uint64_t k = 0; k < n_tensores; ++k) {
        InfoTensor t;
        t.nombre = l.texto();
        t.n_dims = (int) l.leer<uint32_t>();
        if (t.n_dims < 1 || t.n_dims > 4) throw std::runtime_error("tensor con dimensiones raras: " + t.nombre);
        for (int d = 0; d < t.n_dims; ++d) t.ne[d] = (int64_t) l.leer<uint64_t>();
        t.tipo = (Tipo) l.leer<uint32_t>();
        t.desplazamiento = l.leer<uint64_t>();
        t.archivo = idx;
        const InfoTipo & it = info_tipo(t.tipo);
        if (it.bloque == 0) throw std::runtime_error("formato de tensor desconocido en " + t.nombre);
        t.bytes = (uint64_t) bytes_fila(t.tipo, t.ne[0]) * (uint64_t) (t.ne[1] * t.ne[2] * t.ne[3]);
        nuevos.push_back(std::move(t));
    }
    const uint64_t inicio_datos = (l.pos() + alineacion - 1) / alineacion * alineacion;
    for (auto & t : nuevos) {
        t.desplazamiento += inicio_datos;
        if (t.desplazamiento + t.bytes > a->tam()) throw std::runtime_error("el archivo está incompleto: falta " + t.nombre);
        indice_[t.nombre] = tensores_.size();
        tensores_.push_back(std::move(t));
    }
    if ((int) archivos_.size() <= idx) archivos_.resize(idx + 1);
    archivos_[idx] = std::move(a);
}

std::vector<int64_t> Gguf::enteros(const std::string & k, size_t n, int64_t def) const {
    std::vector<int64_t> r;
    const Valor * v = clave(k);
    if (v && v->clase == Valor::Clase::Lista) {
        for (const auto & x : v->lista) r.push_back(x.entero(def));
    } else if (v) {
        r.assign(n ? n : 1, v->entero(def));
    }
    if (n && r.size() < n) r.resize(n, r.empty() ? def : r.back());
    return r;
}

std::vector<float> Gguf::reales(const std::string & k, size_t n, float def) const {
    std::vector<float> r;
    const Valor * v = clave(k);
    if (v && v->clase == Valor::Clase::Lista) {
        for (const auto & x : v->lista) r.push_back((float) x.real(def));
    } else if (v) {
        r.assign(n ? n : 1, (float) v->real(def));
    }
    if (n && r.size() < n) r.resize(n, r.empty() ? def : r.back());
    return r;
}

}  // namespace cece::nucleo
