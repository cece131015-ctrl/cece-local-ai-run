// nucleo/src/cocina/turnos.cpp - la versión de C++ de los turnos (ver turnos.h).  Hace exactamente lo mismo que la de
// Rust (nucleo/rust/turnos/src/lib.rs): si cambias una, cambia la otra (nucleo-prueba --turnos las compara).
#include "turnos.h"

#include <algorithm>
#include <cstring>

namespace {

constexpr size_t kMaxExpertos = 4096;

inline uint64_t coste(uint64_t bytes, uint64_t bytes_ms) { return bytes_ms ? bytes * 1000000ull / bytes_ms : 0; }  // ns

// El hueco que se puede usar: el primero libre; si no hay, el más frío (y, a igual calor, el usado hace más tiempo)
// de los que no están bloqueados.  -1 si no hay ninguno.
long elegir_hueco(const CeceTurnoHueco * h, size_t nh, bool & libre) {
    long mejor = -1;
    libre = false;
    for (size_t i = 0; i < nh; ++i) {
        if (h[i].bloqueado) continue;
        if (h[i].capa < 0) { libre = true; return (long) i; }
        if (mejor < 0 || h[i].calor < h[mejor].calor || (h[i].calor == h[mejor].calor && h[i].uso < h[mejor].uso)) mejor = (long) i;
    }
    return mejor;
}

void ocupar(CeceTurnoHueco & h, int32_t capa, const CeceTurnoExperto & x) {
    h.capa = capa;
    h.e = x.e;
    h.calor = x.calor;
    h.bloqueado = 1;
}

}  // namespace

extern "C" int32_t cece_turnos_repartir_cpp(const CeceTurnoExperto * x, size_t n, CeceTurnoHueco * h, size_t nh, int32_t capa,
                                            const CeceTurnoPrecios * p, CeceTurnoAsignacion * s) {
    if (n > kMaxExpertos) return -1;
    uint64_t t_gpu = 0, t_cpu = 0;
    int32_t subidas = 0;
    bool hecho[kMaxExpertos];
    // 1) Los que no pueden ir a la gráfica y los que ya están en ella.
    for (size_t i = 0; i < n; ++i) {
        hecho[i] = true;
        s[i].hueco = -1;
        s[i].subir = 0;
        if (!x[i].sabe || x[i].forzado < 0) {
            t_cpu += coste(x[i].bytes, p->cpu_bytes_ms);
        } else if (x[i].hueco >= 0 && (size_t) x[i].hueco < nh) {
            s[i].hueco = x[i].hueco;
            h[x[i].hueco].bloqueado = 1;
            t_gpu += coste(x[i].bytes, p->gpu_bytes_ms);
        } else {
            hecho[i] = false;
        }
    }
    // 2) Los que faltan, del más caliente al más frío (a igual calor, por número de experto).
    for (;;) {
        long k = -1;
        for (size_t i = 0; i < n; ++i)
            if (!hecho[i] && (k < 0 || x[i].calor > x[k].calor || (x[i].calor == x[k].calor && x[i].e < x[k].e))) k = (long) i;
        if (k < 0) break;
        hecho[k] = true;
        const CeceTurnoExperto & e = x[k];
        const uint64_t c_cpu = coste(e.bytes, p->cpu_bytes_ms), c_sub = coste(e.bytes, p->bus_bytes_ms) + coste(e.bytes, p->gpu_bytes_ms);
        bool libre = false;
        const long v = elegir_hueco(h, nh, libre);
        bool subir = false;
        if (v >= 0) {
            if (libre || e.forzado > 0) subir = true;
            else if (subidas < p->max_subidas && e.calor > h[v].calor)
                subir = std::max(t_gpu + c_sub, t_cpu) <= std::max(t_gpu, t_cpu + c_cpu);
        }
        if (subir) {
            if (!libre) ++subidas;
            ocupar(h[v], capa, e);
            s[k].hueco = (int32_t) v;
            s[k].subir = 1;
            t_gpu += c_sub;
        } else {
            t_cpu += c_cpu;
        }
    }
    return subidas;
}

extern "C" int32_t cece_turnos_adelantar_cpp(const CeceTurnoExperto * x, size_t n, CeceTurnoHueco * h, size_t nh, int32_t capa,
                                             int32_t max, int32_t * s) {
    // Primero se protegen los adivinados que ya están en la VRAM (no se echan unos a otros).
    for (size_t i = 0; i < n; ++i) {
        s[i] = -1;
        if (x[i].hueco >= 0 && (size_t) x[i].hueco < nh) h[x[i].hueco].bloqueado = 1;
    }
    int32_t hechos = 0;
    for (size_t i = 0; i < n && hechos < max; ++i) {
        if (x[i].hueco >= 0 || !x[i].sabe || x[i].forzado < 0) continue;
        bool libre = false;
        const long v = elegir_hueco(h, nh, libre);
        if (v < 0 || (!libre && !(x[i].calor > h[v].calor))) continue;
        ocupar(h[v], capa, x[i]);
        s[i] = (int32_t) v;
        ++hechos;
    }
    return hechos;
}

#if !defined(CECE_CON_RUST)
extern "C" int32_t cece_turnos_repartir(const CeceTurnoExperto * x, size_t n, CeceTurnoHueco * h, size_t nh, int32_t capa,
                                        const CeceTurnoPrecios * p, CeceTurnoAsignacion * s) {
    return cece_turnos_repartir_cpp(x, n, h, nh, capa, p, s);
}
extern "C" int32_t cece_turnos_adelantar(const CeceTurnoExperto * x, size_t n, CeceTurnoHueco * h, size_t nh, int32_t capa,
                                         int32_t max, int32_t * s) {
    return cece_turnos_adelantar_cpp(x, n, h, nh, capa, max, s);
}
extern "C" const char * cece_turnos_motor(void) { return "C++"; }
#else
extern "C" const char * cece_turnos_motor(void) { return "Rust"; }
#endif
