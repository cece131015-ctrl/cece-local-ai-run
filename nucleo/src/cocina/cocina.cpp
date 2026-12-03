// nucleo/src/cocina/cocina.cpp
#include "cocina.hpp"

#include "../kernels/vulkan/cocinero.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#if defined(_WIN32)
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace cece::nucleo {

namespace {
using Reloj = std::chrono::steady_clock;
double ms_desde(Reloj::time_point t) { return std::chrono::duration<double, std::milli>(Reloj::now() - t).count(); }

uint8_t * reservar(uint64_t n) {
#if defined(_WIN32)
    return (uint8_t *) VirtualAlloc(nullptr, (SIZE_T) n, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#else
    void * p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return p == MAP_FAILED ? nullptr : (uint8_t *) p;
#endif
}
void liberar(uint8_t * p, uint64_t n) {
    if (!p) return;
#if defined(_WIN32)
    (void) n;
    VirtualFree(p, 0, MEM_RELEASE);
#else
    munmap(p, n);
#endif
}
}  // namespace

uint64_t ram_libre_bytes() {
#if defined(_WIN32)
    MEMORYSTATUSEX m {};
    m.dwLength = sizeof m;
    GlobalMemoryStatusEx(&m);
    return m.ullAvailPhys;
#else
    FILE * f = std::fopen("/proc/meminfo", "r");
    if (f) {
        char linea[256];
        unsigned long long kb = 0;
        while (std::fgets(linea, sizeof linea, f))
            if (std::sscanf(linea, "MemAvailable: %llu kB", &kb) == 1) break;
        std::fclose(f);
        if (kb) return kb * 1024ull;
    }
    return (uint64_t) sysconf(_SC_AVPHYS_PAGES) * (uint64_t) sysconf(_SC_PAGESIZE);
#endif
}

std::string EstadisticasCocina::resumen() const {
    char b[512];
    std::snprintf(b, sizeof b,
                  "expertos pedidos %llu: ya en RAM %.1f%% (esperando a un pasaplatos %llu, leídos al momento %llu) · "
                  "traídos del SSD %llu (%.1f MB, %.0f ms leyendo) · esperas %.0f ms · adivino: acierta %.1f%% de lo que "
                  "adivina y adivina el %.1f%% de lo elegido",
                  (unsigned long long) pedidos, acierto_ram(), (unsigned long long) esperados,
                  (unsigned long long) leidos_al_momento, (unsigned long long) traidos, bytes_traidos / 1048576.0, ms_leyendo,
                  ms_esperando, precision_adivino(), cobertura_adivino());
    std::string r = b;
    if (gpu_pedidos) {
        std::snprintf(b, sizeof b, " · gráfica: %.1f%% ya estaban en la VRAM, %llu subidos desde la RAM (%.1f MB, %.0f ms)",
                      100.0 * gpu_ya / gpu_pedidos, (unsigned long long) gpu_subidos, bytes_a_gpu / 1048576.0, ms_subiendo);
        r += b;
    }
    return r;
}

Cocina::Cocina(Modelo & m, uint64_t presupuesto, int hilos) : m_(m) {
    const Hparams & h = m.hp();
    Gguf & g = m.gguf();
    recetas_.resize((size_t) h.n_capas);
    adivinado_.resize((size_t) h.n_capas);
    // Recetas: dónde está cada experto en el archivo.
    for (int il = 0; il < h.n_capas; ++il) {
        const Capa & c = m.capa(il);
        if (!c.moe) continue;
        auto info = [&](const char * s) { return g.tensor("blk." + std::to_string(il) + "." + s); };
        const InfoTensor * ts[3];
        int nt = 0;
        bool fus = false;
        if (const InfoTensor * gu = info("ffn_gate_up_exps.weight")) {
            ts[nt++] = gu;
            fus = true;
        } else {
            ts[nt++] = info("ffn_gate_exps.weight");
            ts[nt++] = info("ffn_up_exps.weight");
        }
        ts[nt++] = info("ffn_down_exps.weight");
        const int ne = (int) ts[0]->ne[2];
        recetas_[il].resize((size_t) ne);
        for (int e = 0; e < ne; ++e) {
            Receta & r = recetas_[il][e];
            r.n = nt;
            r.fusionado = fus;
            for (int i = 0; i < nt; ++i) {
                const InfoTensor * t = ts[i];
                const uint64_t por = (uint64_t) t->bytes_fila() * (uint64_t) t->ne[1];
                Trozo & tr = r.t[i];
                tr.archivo = t->archivo;
                tr.bytes = por;
                tr.desplazamiento = t->desplazamiento + (uint64_t) e * por;
                tr.forma.tipo = t->tipo;
                tr.forma.ne[0] = t->ne[0];
                tr.forma.ne[1] = t->ne[1];
                tr.forma.nb1 = t->bytes_fila();
                tr.forma.nb2 = por;
                r.bytes += (por + 63) / 64 * 64;
            }
            bytes_hueco_ = std::max(bytes_hueco_, r.bytes);
            bytes_total_ += r.bytes;
        }
    }
    if (bytes_hueco_ == 0) throw std::runtime_error("este modelo no tiene expertos");
    // Presupuesto del ayudante: lo pedido, o la mitad de la RAM libre (sin pasar del total de expertos).
    if (presupuesto == 0) presupuesto = ram_libre_bytes() / 2;
    uint64_t n = std::min<uint64_t>(presupuesto / bytes_hueco_, bytes_total_ / bytes_hueco_ + 1);
    int max_k = 0;
    for (int il = 0; il < h.n_capas; ++il) max_k = std::max(max_k, m.capa(il).n_usados);
    // Mínimo: los expertos de dos capas por un lote pequeño (los de ahora + los adivinados) y un margen.
    n = std::max<uint64_t>(n, (uint64_t) std::max(8, 4 * max_k));
    huecos_.resize((size_t) n);
    memoria_ = reservar(n * bytes_hueco_);
    if (!memoria_) throw std::runtime_error("no hay RAM para la caché de expertos");
    for (size_t i = 0; i < n; ++i) huecos_[i].datos = memoria_ + i * bytes_hueco_;
    if (hilos <= 0) hilos = 4;
    for (int i = 0; i < hilos; ++i) pasaplatos_.emplace_back([this] { bucle_pasaplatos(); });
}

int Cocina::usar_gpu(Cocinero * c, uint64_t bytes) {
    cocinero_ = c;
    if (!c) return 0;
    const uint64_t n = std::min<uint64_t>(bytes / bytes_hueco_, bytes_total_ / bytes_hueco_ + 1);
    for (uint64_t i = 0; i < n; ++i) {
        BuferGpu * b = c->reservar(bytes_hueco_);
        if (!b) break;
        HuecoGpu h;
        h.b = b;
        gpu_.push_back(h);
    }
    return (int) gpu_.size();
}

bool Cocina::en_gpu(int capa, int e, VistaExperto & v) {
    if (!cocinero_ || gpu_.empty()) return false;
    const Receta & r = recetas_[capa][e];
    for (int i = 0; i < r.n; ++i)
        if (!cocinero_->sabe(r.t[i].forma.tipo)) return false;
    std::unique_lock<std::mutex> l(mu_);
    ++est_.gpu_pedidos;
    const uint64_t k = clave(capa, e);
    auto apuntar = [&](const HuecoGpu & h) {
        Peso * partes[3];
        int np = 0;
        if (r.fusionado) { partes[np++] = &v.gate_up; partes[np++] = &v.down; }
        else { partes[np++] = &v.gate; partes[np++] = &v.up; partes[np++] = &v.down; }
        uint64_t off = 0;
        for (int i = 0; i < r.n; ++i) {
            partes[i]->gpu = h.b;
            partes[i]->gpu_base = off;
            off += (r.t[i].bytes + 63) / 64 * 64;
        }
    };
    auto it = donde_gpu_.find(k);
    if (it != donde_gpu_.end()) {
        HuecoGpu & h = gpu_[it->second];
        h.uso = ++reloj_gpu_;
        ++est_.gpu_ya;
        apuntar(h);
        return true;
    }
    // Hueco: el que lleva más tiempo sin usarse (pero no uno de los que se están usando en esta misma capa).
    int mejor = -1;
    for (int i = 0; i < (int) gpu_.size(); ++i) {
        if (gpu_[i].capa == capa && gpu_[i].uso > ronda_gpu_) continue;
        if (mejor < 0 || gpu_[i].uso < gpu_[mejor].uso) mejor = i;
    }
    if (mejor < 0) return false;
    HuecoGpu & h = gpu_[mejor];
    if (h.capa >= 0) donde_gpu_.erase(clave(h.capa, h.e));
    h.capa = capa;
    h.e = e;
    h.uso = ++reloj_gpu_;
    donde_gpu_[k] = mejor;
    // El experto ya está en la RAM (lo trajo el pasaplatos): el procesador lo pasa a la gráfica.
    auto it2 = donde_.find(k);
    if (it2 == donde_.end() || huecos_[it2->second].estado != Estado::Listo) {
        donde_gpu_.erase(k);
        h.capa = -1;
        return false;
    }
    const uint8_t * datos = huecos_[it2->second].datos;
    l.unlock();
    auto t0 = Reloj::now();
    uint64_t off = 0;
    for (int i = 0; i < r.n; ++i) {
        cocinero_->subir(h.b, off, datos + off, r.t[i].bytes);
        off += (r.t[i].bytes + 63) / 64 * 64;
    }
    l.lock();
    est_.ms_subiendo += ms_desde(t0);
    est_.bytes_a_gpu += r.bytes;
    ++est_.gpu_subidos;
    apuntar(h);
    return true;
}

Cocina::~Cocina() {
    {
        std::lock_guard<std::mutex> l(mu_);
        salir_ = true;
    }
    cv_trabajo_.notify_all();
    for (auto & t : pasaplatos_) t.join();
    if (cocinero_) for (auto & h : gpu_) cocinero_->liberar(h.b);
    liberar(memoria_, (uint64_t) huecos_.size() * bytes_hueco_);
}

VistaExperto Cocina::vista(int capa, int e, const uint8_t * datos) const {
    const Receta & r = recetas_[capa][e];
    VistaExperto v;
    const uint8_t * p = datos;
    Peso * destino[3];
    if (r.fusionado) {
        destino[0] = &v.gate_up;
        destino[1] = &v.down;
    } else {
        destino[0] = &v.gate;
        destino[1] = &v.up;
        destino[2] = &v.down;
    }
    for (int i = 0; i < r.n; ++i) {
        *destino[i] = r.t[i].forma;
        destino[i]->datos = p;
        p += (r.t[i].bytes + 63) / 64 * 64;
    }
    return v;
}

int Cocina::buscar_hueco_libre() {
    int mejor = -1;
    for (int i = 0; i < (int) huecos_.size(); ++i) {
        const Hueco & h = huecos_[i];
        if (h.estado == Estado::Vacio) return i;
        if (h.estado == Estado::Listo && h.fijado == 0 && (mejor < 0 || h.uso < huecos_[mejor].uso)) mejor = i;
    }
    if (mejor >= 0) {
        donde_.erase(clave(huecos_[mejor].capa, huecos_[mejor].e));
        huecos_[mejor].estado = Estado::Vacio;
        ++est_.desalojados;
    }
    return mejor;
}

void Cocina::traer(int ih) {
    Hueco & h = huecos_[ih];
    const Receta & r = recetas_[h.capa][h.e];
    auto t0 = Reloj::now();
    uint8_t * p = h.datos;
    for (int i = 0; i < r.n; ++i) {
        const Trozo & t = r.t[i];
        if (!m_.gguf().archivo(t.archivo).leer(t.desplazamiento, p, t.bytes))
            throw std::runtime_error("no se pudo leer un experto del disco");
        p += (t.bytes + 63) / 64 * 64;
    }
    const double ms = ms_desde(t0);
    std::lock_guard<std::mutex> l(mu_);
    est_.ms_leyendo += ms;
    est_.bytes_traidos += r.bytes;
    ++est_.traidos;
}

void Cocina::encolar(int capa, int e, bool urgente) {
    const uint64_t k = clave(capa, e);
    auto it = donde_.find(k);
    if (it != donde_.end()) {
        huecos_[it->second].uso = ++reloj_;
        if (urgente && huecos_[it->second].estado == Estado::Cargando) {
            // Si estaba en la cola de adivinados, pasa delante.
            auto a = std::find(anticipados_.begin(), anticipados_.end(), k);
            if (a != anticipados_.end()) {
                anticipados_.erase(a);
                urgentes_.push_back(k);
            }
        }
        return;
    }
    const int ih = buscar_hueco_libre();
    if (ih < 0) return;  // todo fijado: se leerá al pedirlo
    Hueco & h = huecos_[ih];
    h.capa = capa;
    h.e = e;
    h.estado = Estado::Cargando;
    h.uso = ++reloj_;
    donde_[k] = ih;
    (urgente ? urgentes_ : anticipados_).push_back(k);
    cv_trabajo_.notify_one();
}

void Cocina::bucle_pasaplatos() {
    for (;;) {
        int ih = -1;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_trabajo_.wait(l, [&] { return salir_ || !urgentes_.empty() || !anticipados_.empty(); });
            if (salir_) return;
            auto & q = !urgentes_.empty() ? urgentes_ : anticipados_;
            const uint64_t k = q.front();
            q.pop_front();
            auto it = donde_.find(k);
            if (it == donde_.end()) continue;
            ih = it->second;
            ++huecos_[ih].fijado;  // nadie lo desaloja mientras se lee
        }
        traer(ih);
        {
            std::lock_guard<std::mutex> l(mu_);
            --huecos_[ih].fijado;
            huecos_[ih].estado = Estado::Listo;
        }
        cv_listo_.notify_all();
    }
}

void Cocina::anticipar(int capa, const std::vector<int> & expertos) {
    std::lock_guard<std::mutex> l(mu_);
    adivinado_[capa] = expertos;
    est_.adivinados += expertos.size();
    for (int e : expertos) encolar(capa, e, false);
}

void Cocina::elegidos(int capa, const std::vector<int> & expertos) {
    std::lock_guard<std::mutex> l(mu_);
    ronda_gpu_ = reloj_gpu_;  // los que se suban a partir de aquí son de esta capa: no se desalojan entre ellos
    // Contabilidad del adivino.
    auto & a = adivinado_[capa];
    if (!a.empty()) {
        for (int e : expertos) if (std::binary_search(a.begin(), a.end(), e)) ++est_.elegidos_adivinados;
        for (int e : a) if (std::find(expertos.begin(), expertos.end(), e) != expertos.end()) ++est_.adivinados_bien;
        est_.elegidos += expertos.size();
        a.clear();
    }
    // Los que faltan se piden ya, delante de los adivinados.
    for (int e : expertos) encolar(capa, e, true);
}

bool Cocina::listo(int capa, int e) {
    std::lock_guard<std::mutex> l(mu_);
    auto it = donde_.find(clave(capa, e));
    return it != donde_.end() && huecos_[it->second].estado == Estado::Listo;
}

VistaExperto Cocina::pedir(int capa, int e) {
    std::unique_lock<std::mutex> l(mu_);
    ++est_.pedidos;
    const uint64_t k = clave(capa, e);
    auto it = donde_.find(k);
    if (it != donde_.end()) {
        const int ih = it->second;
        Hueco & h = huecos_[ih];
        h.uso = ++reloj_;
        ++h.fijado;
        if (h.estado == Estado::Listo) {
            ++est_.en_ram;
        } else {
            ++est_.esperados;
            auto t0 = Reloj::now();
            cv_listo_.wait(l, [&] { return h.estado == Estado::Listo; });
            est_.ms_esperando += ms_desde(t0);
        }
        return vista(capa, e, h.datos);
    }
    // No está ni viene: se lee aquí mismo.
    ++est_.leidos_al_momento;
    int ih = buscar_hueco_libre();
    if (ih < 0) throw std::runtime_error("caché de expertos llena (todo fijado)");
    Hueco & h = huecos_[ih];
    h.capa = capa;
    h.e = e;
    h.estado = Estado::Cargando;
    h.uso = ++reloj_;
    h.fijado = 1;
    donde_[k] = ih;
    l.unlock();
    auto t0 = Reloj::now();
    traer(ih);
    l.lock();
    est_.ms_esperando += ms_desde(t0);
    h.estado = Estado::Listo;
    cv_listo_.notify_all();
    return vista(capa, e, h.datos);
}

void Cocina::soltar(int capa, int e) {
    std::lock_guard<std::mutex> l(mu_);
    auto it = donde_.find(clave(capa, e));
    if (it != donde_.end() && huecos_[it->second].fijado > 0) --huecos_[it->second].fijado;
}

EstadisticasCocina Cocina::estadisticas() {
    std::lock_guard<std::mutex> l(mu_);
    return est_;
}

}  // namespace cece::nucleo
