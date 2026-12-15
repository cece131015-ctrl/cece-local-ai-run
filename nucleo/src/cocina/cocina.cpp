// nucleo/src/cocina/cocina.cpp
#include "cocina.hpp"
#include "turnos.h"

#include <cmath>
#include "prefill/cpu_split.hpp"

#include "../kernels/vulkan/cocinero.hpp"
#include "adivino/page_cache_drop.hpp"

#include <fstream>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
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
#if defined(__APPLE__)
    // macOS no tiene /proc/meminfo ni _SC_AVPHYS_PAGES: páginas libres + inactivas + purgables (lo que el sistema da sin
    // apuros), como en hardware.hpp.
    vm_size_t pagina = 4096;
    host_page_size(mach_host_self(), &pagina);
    vm_statistics64_data_t vm {};
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, (host_info64_t) &vm, &n) == KERN_SUCCESS)
        return (uint64_t) (vm.free_count + vm.inactive_count + vm.purgeable_count) * (uint64_t) pagina;
    return 0;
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
    if (cancelados) r += " · " + std::to_string(cancelados) + " mal adivinados no se leyeron";
    if (gpu_pedidos) {
        std::snprintf(b, sizeof b,
                      " · gráfica: %.1f%% ya estaban en la VRAM, %llu subidos desde la RAM (%.1f MB, %.0f ms), %llu calculados en la "
                      "CPU a la vez",
                      100.0 * gpu_ya / gpu_pedidos, (unsigned long long) gpu_subidos, bytes_a_gpu / 1048576.0, ms_subiendo,
                      (unsigned long long) gpu_a_cpu);
        r += b;
        if (prompt_gpu + prompt_cpu) {
            std::snprintf(b, sizeof b, " · prompt (reparto del prompt): %llu a la gráfica, %llu a la CPU",
                          (unsigned long long) prompt_gpu, (unsigned long long) prompt_cpu);
            r += b;
        }
        if (adelantados) {
            std::snprintf(b, sizeof b, " · 🔮 el adivino subió %llu por adelantado (%llu copiados antes de tiempo, %llu se usaron)",
                          (unsigned long long) adelantados, (unsigned long long) adelantados_copiados, (unsigned long long) adelantados_usados);
            r += b;
        }
        std::snprintf(b, sizeof b, " · turnos en %s", cece_turnos_motor());
        r += b;
    }
    if (devuelto_al_sistema) {
        std::snprintf(b, sizeof b, " · %.0f MB de caché de archivos devueltos al sistema", devuelto_al_sistema / 1048576.0);
        r += b;
    }
    return r;
}

Cocina::Cocina(Modelo & m, uint64_t presupuesto, int hilos) : m_(m) {
    const Hparams & h = m.hp();
    Gguf & g = m.gguf();
    recetas_.resize((size_t) h.n_capas);
    adivinado_.resize((size_t) h.n_capas);
    calor_.resize((size_t) h.n_capas);
    calor_gpu_.resize((size_t) h.n_capas);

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
        calor_[il].assign((size_t) ne, 0.0f);
        calor_gpu_[il].assign((size_t) ne, 0.0f);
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
    // Si los expertos no caben en la RAM, la copia que guarda la caché de archivos del sistema sobra (ya están en
    // la del ayudante) y solo empuja a otros fuera: se devuelve según se lee (page_cache_drop externo).
    if ((double) bytes_total_ > 0.8 * (double) ram_libre_bytes()) cece::adivino::arena_cache_drop_flag().store(true);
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

int Cocina::usar_gpu(Cocinero * c, uint64_t bytes, int hilos_cpu) {
    cocinero_ = c;
    if (!c) return 0;
    // 🔁 Precios de los turnos, fijos en la sesión (el bus medido, redondeado a una potencia de 2 para que no cambie de
    // una vez a otra; la VRAM, 8 veces el bus; la CPU, lo que lee cada hilo, como en el reparto del prompt).
    {
        const double bus = c->bus_bytes_ms() > 0 ? std::exp2(std::round(std::log2(c->bus_bytes_ms()))) : 16.0e6;
        const int h = hilos_cpu > 0 ? hilos_cpu : (int) std::max(1u, std::thread::hardware_concurrency());
        precio_bus_ = (uint64_t) (bus * 0.85);
        precio_gpu_ = (uint64_t) (bus * 8.0);
        precio_cpu_ = (uint64_t) (2.67e6 * h);
        if (const char * v = std::getenv("CECE_ADELANTO")) adelanto_max_ = std::max(0, std::atoi(v));
    }
    const uint64_t n = std::min<uint64_t>(bytes / bytes_hueco_, bytes_total_ / bytes_hueco_ + 1);
    for (uint64_t i = 0; i < n; ++i) {
        BuferGpu * b = c->reservar(bytes_hueco_);
        if (!b) break;
        HuecoGpu h;
        h.b = b;
        gpu_.push_back(h);
    }
    // Pocas plazas para muchos expertos: pocas subidas por token, para no saturar el PCIe (low_vram_rules externo).
    const double fraccion = (double) gpu_.size() * (double) bytes_hueco_ / (double) std::max<uint64_t>(1, bytes_total_);
    presupuesto_subidas_ = fraccion >= 1.0 ? (1 << 30) : fraccion < 0.125 ? 2 : fraccion < 0.25 ? 4 : 8;
    if (const char * v = std::getenv("CECE_SUBIDAS_POR_TOKEN")) presupuesto_subidas_ = std::max(0, std::atoi(v));
    return (int) gpu_.size();
}

// 👨‍🍳 Qué expertos de la capa calcula la gráfica.  Se decide para todos a la vez y en orden de experto, antes de
// calcular: así no depende de cuál llegó antes a la RAM, y la misma conversación da el mismo texto cada vez (la
// gráfica y la CPU suman los decimales en distinto orden).  Devuelve el hueco y si hay que subirlo (o -1: la CPU).
Cocina::DecisionGpu Cocina::decidir_una(int capa, int e) {
    const Receta & r = recetas_[capa][e];
    for (int i = 0; i < r.n; ++i)
        if (!cocinero_->sabe(r.t[i].forma.tipo)) return {};
    ++est_.gpu_pedidos;
    const uint64_t k = clave(capa, e);
    auto it = donde_gpu_.find(k);
    if (it != donde_gpu_.end()) {
        gpu_[it->second].uso = ++reloj_gpu_;
        ++est_.gpu_ya;
        return {it->second, false};
    }
    // No está en la VRAM.  Reparto en tres: si hay un hueco libre se sube; si no, solo se cambia por el más frío si
    // este está más caliente y queda presupuesto de subidas en este token.  Si no, lo calcula la CPU a la vez que la
    // GPU calcula los demás (subirlo todo por PCIe en cada token es más lento que eso).  El calor es el de esta
    // sesión (calor_gpu_): el perfil de otras veces solo adelanta la RAM, no cambia quién calcula.
    int mejor = -1;
    for (int i = 0; i < (int) gpu_.size(); ++i) {
        if (gpu_[i].capa < 0) { mejor = i; break; }
        if (gpu_[i].capa == capa && gpu_[i].uso > ronda_gpu_) continue;  // se está usando en esta capa
        const float ci = calor_gpu_[gpu_[i].capa][gpu_[i].e], cm = mejor < 0 ? 0 : calor_gpu_[gpu_[mejor].capa][gpu_[mejor].e];
        if (mejor < 0 || ci < cm || (ci == cm && gpu_[i].uso < gpu_[mejor].uso)) mejor = i;
    }
    if (mejor < 0) { ++est_.gpu_a_cpu; return {}; }
    auto pl = plan_.find(k);
    const int8_t plan = pl == plan_.end() ? 0 : pl->second;
    if (plan < 0) { ++est_.gpu_a_cpu; ++est_.prompt_cpu; return {}; }
    if (plan > 0) ++est_.prompt_gpu;
    if (gpu_[mejor].capa >= 0 && plan == 0) {
        const float frio = calor_gpu_[gpu_[mejor].capa][gpu_[mejor].e];
        if (subidas_paso_ >= presupuesto_subidas_ || calor_gpu_[capa][e] <= frio) { ++est_.gpu_a_cpu; return {}; }
    }
    ++subidas_paso_;
    HuecoGpu & h = gpu_[mejor];
    if (h.capa >= 0) donde_gpu_.erase(clave(h.capa, h.e));
    h.capa = capa;
    h.e = e;
    h.uso = ++reloj_gpu_;
    donde_gpu_[k] = mejor;
    return {mejor, true};
}

bool Cocina::sabe_gpu(int capa, int e) const {
    const Receta & r = recetas_[capa][e];
    for (int i = 0; i < r.n; ++i)
        if (!cocinero_->sabe(r.t[i].forma.tipo)) return false;
    return true;
}

// 🔁 Turnos (turnos.h, en Rust si se compiló con cargo): todos los expertos de la capa a la vez, en orden de experto,
// antes de calcular.  Así no depende de cuál llegó antes a la RAM, y la misma conversación da el mismo texto cada vez.
void Cocina::decidir_gpu(int capa, const std::vector<int> & exps) {
    if (!cocinero_ || gpu_.empty()) return;
    std::vector<int> orden(exps);
    std::sort(orden.begin(), orden.end());
    std::lock_guard<std::mutex> l(mu_);
    const size_t n = orden.size();
    std::vector<CeceTurnoExperto> x(n);
    for (size_t i = 0; i < n; ++i) {
        const int e = orden[i];
        const uint64_t k = clave(capa, e);
        auto it = donde_gpu_.find(k);
        auto pl = plan_.find(k);
        x[i].e = e;
        x[i].hueco = it == donde_gpu_.end() ? -1 : it->second;
        x[i].calor = calor_gpu_[capa][e];
        x[i].bytes = recetas_[capa][e].bytes;
        x[i].forzado = pl == plan_.end() ? 0 : pl->second;
        x[i].sabe = sabe_gpu(capa, e) ? 1 : 0;
    }
    std::vector<CeceTurnoHueco> h(gpu_.size());
    for (size_t j = 0; j < gpu_.size(); ++j) {
        const HuecoGpu & g = gpu_[j];
        h[j].capa = g.capa;
        h[j].e = g.e;
        h[j].calor = g.capa >= 0 ? calor_gpu_[g.capa][g.e] : 0.0f;
        h[j].uso = g.uso;
        h[j].bloqueado = g.capa == capa && g.uso > ronda_gpu_ ? 1 : 0;  // se está usando en esta capa
    }
    CeceTurnoPrecios p;
    p.bus_bytes_ms = precio_bus_;
    p.gpu_bytes_ms = precio_gpu_;
    p.cpu_bytes_ms = precio_cpu_;
    p.max_subidas = std::max(0, presupuesto_subidas_ - subidas_paso_);
    std::vector<CeceTurnoAsignacion> a(n);
    const int32_t subidas = cece_turnos_repartir(x.data(), n, h.data(), h.size(), capa, &p, a.data());
    if (subidas < 0) {  // (más de 4096 expertos en una capa: el reparto de antes)
        for (int e : orden) decision_gpu_[clave(capa, e)] = decidir_una(capa, e);
        return;
    }
    subidas_paso_ += subidas;
    for (size_t i = 0; i < n; ++i) {
        const int e = orden[i];
        const uint64_t k = clave(capa, e);
        if (x[i].sabe) ++est_.gpu_pedidos;
        if (a[i].hueco < 0) {
            if (x[i].sabe) ++est_.gpu_a_cpu;
            if (x[i].forzado < 0) ++est_.prompt_cpu;
            decision_gpu_[k] = {};
            continue;
        }
        HuecoGpu & g = gpu_[(size_t) a[i].hueco];
        if (!a[i].subir) {
            g.uso = ++reloj_gpu_;
            ++est_.gpu_ya;
            if (g.adelantado) { ++est_.adelantados_usados; g.adelantado = false; }
            decision_gpu_[k] = {a[i].hueco, g.pendiente};
            continue;
        }
        if (x[i].forzado > 0) ++est_.prompt_gpu;
        if (g.capa >= 0) donde_gpu_.erase(clave(g.capa, g.e));
        g.capa = capa;
        g.e = e;
        g.uso = ++reloj_gpu_;
        g.pendiente = true;
        g.adelantado = false;
        donde_gpu_[k] = a[i].hueco;
        decision_gpu_[k] = {a[i].hueco, true};
    }
}

// Las copias que suben un experto (sus 2 o 3 matrices, cada una alineada a 64 bytes) al búfer `b` de la VRAM.
void Cocina::copias_a_gpu(int capa, int e, const VistaExperto & v, BuferGpu * b, std::vector<SubidaGpu> & s) const {
    const Receta & r = recetas_[capa][e];
    const Peso * partes[3];
    if (r.fusionado) { partes[0] = &v.gate_up; partes[1] = &v.down; }
    else { partes[0] = &v.gate; partes[1] = &v.up; partes[2] = &v.down; }
    uint64_t off = 0;
    for (int i = 0; i < r.n; ++i) {
        s.push_back({b, off, partes[i]->datos, r.t[i].bytes});
        off += (r.t[i].bytes + 63) / 64 * 64;
    }
}

// 🔮 El adivino entra un poco: de los que da por seguros para la capa `capa`, sube ya unos pocos (adelanto_max_) a la
// VRAM, si echan a uno más frío.  Es una decisión del reparto (igual cada vez, como las demás); la copia se hace ya si
// el experto está en la RAM (la gráfica la hace mientras la CPU calcula la atención) y, si no, al usarlo.
void Cocina::adelantar_gpu(int capa, const std::vector<int> & pred) {
    if (!cocinero_ || gpu_.empty() || adelanto_max_ <= 0 || pred.empty()) return;
    std::vector<SubidaGpu> copias;
    std::vector<int> fijados, adelantados;
    {
        std::lock_guard<std::mutex> l(mu_);
        const size_t n = pred.size();
        std::vector<CeceTurnoExperto> x(n);
        for (size_t i = 0; i < n; ++i) {
            const int e = pred[i];
            auto it = donde_gpu_.find(clave(capa, e));
            x[i].e = e;
            x[i].hueco = it == donde_gpu_.end() ? -1 : it->second;
            x[i].calor = calor_gpu_[capa][e];
            x[i].bytes = recetas_[capa][e].bytes;
            x[i].forzado = 0;
            x[i].sabe = sabe_gpu(capa, e) ? 1 : 0;
        }
        std::vector<CeceTurnoHueco> h(gpu_.size());
        for (size_t j = 0; j < gpu_.size(); ++j) {
            h[j].capa = gpu_[j].capa;
            h[j].e = gpu_[j].e;
            h[j].calor = gpu_[j].capa >= 0 ? calor_gpu_[gpu_[j].capa][gpu_[j].e] : 0.0f;
            h[j].uso = gpu_[j].uso;
            h[j].bloqueado = 0;
        }
        std::vector<int32_t> sal(n, -1);
        if (cece_turnos_adelantar(x.data(), n, h.data(), h.size(), capa, adelanto_max_, sal.data()) <= 0) return;
        for (size_t i = 0; i < n; ++i) {
            if (sal[i] < 0) continue;
            const int e = pred[i];
            HuecoGpu & g = gpu_[(size_t) sal[i]];
            if (g.capa >= 0) donde_gpu_.erase(clave(g.capa, g.e));
            g.capa = capa;
            g.e = e;
            g.uso = ++reloj_gpu_;
            g.pendiente = true;
            g.adelantado = true;
            donde_gpu_[clave(capa, e)] = sal[i];
            ++est_.adelantados;
            // Si ya está en la RAM, se copia ahora (fijado para que no se mueva mientras).
            auto r = donde_.find(clave(capa, e));
            if (r != donde_.end() && huecos_[r->second].estado == Estado::Listo) {
                ++huecos_[r->second].fijado;
                fijados.push_back(r->second);
                copias_a_gpu(capa, e, vista(capa, e, huecos_[r->second].datos), g.b, copias);
                adelantados.push_back(sal[i]);
            }
        }
    }
    if (copias.empty()) return;
    const bool ok = cocinero_->adelantar(copias);
    std::lock_guard<std::mutex> l(mu_);
    for (int ih : fijados) --huecos_[ih].fijado;
    if (ok)
        for (int ig : adelantados) {
            gpu_[ig].pendiente = false;
            ++est_.adelantados_copiados;
        }
    for (const SubidaGpu & c : copias) if (ok) est_.bytes_a_gpu += c.bytes;
    cv_trabajo_.notify_all();
}

bool Cocina::en_gpu(int capa, int e, VistaExperto & v) {
    if (!cocinero_ || gpu_.empty()) return false;
    const Receta & r = recetas_[capa][e];
    std::unique_lock<std::mutex> l(mu_);
    const uint64_t k = clave(capa, e);
    DecisionGpu d;
    auto itd = decision_gpu_.find(k);
    if (itd != decision_gpu_.end()) {
        d = itd->second;
        decision_gpu_.erase(itd);
    } else {
        d = decidir_una(capa, e);  // sin decidir antes (no debería pasar): ahora
    }
    if (d.hueco < 0) return false;
    HuecoGpu & h = gpu_[d.hueco];
    if (h.pendiente) d.subir = true;  // es suyo, pero aún no se copió (subido por el adivino antes de que llegara a la RAM)
    h.pendiente = false;
    Peso * partes[3];
    int np = 0;
    if (r.fusionado) { partes[np++] = &v.gate_up; partes[np++] = &v.down; }
    else { partes[np++] = &v.gate; partes[np++] = &v.up; partes[np++] = &v.down; }
    if (d.subir) {
        // Se sube desde donde lo dejó pedir() (su hueco de la RAM o un plato aparte).  La copia la hace el hilo de la
        // gráfica en el mismo envío que el cálculo (tomar_subidas); el experto está pedido, así que no se mueve hasta soltarlo.
        const size_t antes = subidas_.size();
        uint64_t off = 0;
        for (int i = 0; i < r.n; ++i) {
            if (i >= np || partes[i]->vacio()) {  // no debería pasar: entonces lo hace la CPU
                donde_gpu_.erase(k);
                h.capa = -1;
                subidas_.resize(antes);
                return false;
            }
            subidas_.push_back({h.b, off, partes[i]->datos, r.t[i].bytes});
            off += (r.t[i].bytes + 63) / 64 * 64;
        }
        est_.bytes_a_gpu += r.bytes;
        ++est_.gpu_subidos;
    }
    uint64_t off = 0;
    for (int i = 0; i < r.n; ++i) {
        partes[i]->gpu = h.b;
        partes[i]->gpu_base = off;
        off += (r.t[i].bytes + 63) / 64 * 64;
    }
    return true;
}

std::vector<SubidaGpu> Cocina::tomar_subidas() {
    std::lock_guard<std::mutex> l(mu_);
    std::vector<SubidaGpu> s;
    s.swap(subidas_);
    return s;
}

// 🪨 Leer el prompt con el reparto (prefill::cpu_take): de los expertos de la capa que están en la RAM pero no
// en la VRAM, la CPU se queda los de menos filas (como mucho 8 filas cada uno y 1024 en total) mientras la gráfica sube
// y calcula el resto; cuántos se queda la CPU sale de que los dos terminen a la vez con unos precios fijos.
void Cocina::plan_prompt(int capa, const std::vector<int> & exps, const std::vector<int> & filas, int hilos) {
    if (!cocinero_ || gpu_.empty()) return;
    // Los precios suponen una gráfica dedicada, que calcula mucho más rápido de lo que le llega por el bus (como
    // las del reparto).  Con una integrada o por software se queda el reparto normal.  CECE_REPARTO_PROMPT=1/0 lo fuerza.
    static const int forzado = [] {
        const char * v = std::getenv("CECE_REPARTO_PROMPT");
        return v && *v ? (*v != '0' ? 1 : 0) : -1;
    }();
    if (forzado == 0 || (forzado < 0 && !cocinero_->gpu().discreta)) return;
    constexpr int kCpuFilas = 8, kCpuMaxFilas = 1024;  // los mismos topes
    // Precios del reparto (hy4flash/session.cpp): lectura de expertos por hilo de CPU, trabajo por fila y la parte del
    // bus que se aprovecha.  El bus se midió al crear el cocinero.
    constexpr double kCpuBytesMsHilo = 2.67e6, kCpuMsFila = 0.006, kParteBus = 0.85;
    std::lock_guard<std::mutex> l(mu_);
    int bus = 0;
    std::vector<std::pair<int, int>> cand;  // (filas, experto)
    for (size_t i = 0; i < exps.size(); ++i) {
        const uint64_t k = clave(capa, exps[i]);
        plan_.erase(k);
        if (donde_gpu_.count(k)) continue;  // ya está en la gráfica
        ++bus;
        if (filas[i] <= kCpuFilas) cand.push_back({filas[i], exps[i]});
    }
    if (bus == 0) return;
    std::stable_sort(cand.begin(), cand.end(), [](const auto & a, const auto & b) { return a.first < b.first; });
    std::vector<int> cand_filas;
    int total = 0;
    for (const auto & c : cand) {
        if (total + c.first > kCpuMaxFilas) break;
        cand_filas.push_back(c.first);
        total += c.first;
    }
    cece::prefill::CpuBusRates r;
    r.cpu_bytes_per_ms = kCpuBytesMsHilo * std::max(1, hilos);
    r.cpu_ms_per_row = kCpuMsFila;
    // El bus medido se redondea a la potencia de 2 más cercana: así el reparto no cambia de una vez a otra por lo que
    // varíe la medida (cada lado suma con sus núcleos, y el texto saldría distinto).
    const double bus_ms = cocinero_->bus_bytes_ms();
    r.card_bytes_per_ms = (bus_ms > 0 ? std::exp2(std::round(std::log2(bus_ms))) : 0.0) * kParteBus;
    const int toma = cece::prefill::cpu_take(r, (double) bytes_hueco_, bus, cand_filas);
    for (size_t i = 0; i < exps.size(); ++i) {
        const uint64_t k = clave(capa, exps[i]);
        if (!donde_gpu_.count(k)) plan_[k] = 1;
    }
    for (int i = 0; i < toma; ++i) plan_[clave(capa, cand[(size_t) i].second)] = -1;
}

bool Cocina::guardar_perfil(const fs::path & ruta) {
    std::lock_guard<std::mutex> l(mu_);
    std::error_code ec;
    fs::create_directories(ruta.parent_path(), ec);
    const fs::path tmp = ruta.string() + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        if (!f) return false;
        const uint32_t cab[3] = {0x46525043u /* "CPRF" */, 1u, (uint32_t) calor_.size()};
        f.write((const char *) cab, sizeof cab);
        for (const auto & v : calor_) {
            const uint32_t n = (uint32_t) v.size();
            f.write((const char *) &n, 4);
            if (n) f.write((const char *) v.data(), (std::streamsize) n * 4);
        }
        if (!f) return false;
    }
    fs::rename(tmp, ruta, ec);  // de golpe: quien lo lea nunca ve medio archivo
    return !ec;
}

int Cocina::cargar_perfil(const fs::path & ruta) {
    std::ifstream f(ruta, std::ios::binary);
    if (!f) return -1;
    uint32_t cab[3];
    if (!f.read((char *) cab, sizeof cab) || cab[0] != 0x46525043u || cab[1] != 1u || cab[2] != calor_.size()) return -1;
    std::vector<std::vector<float>> c(calor_.size());
    for (auto & v : c) {
        uint32_t n = 0;
        if (!f.read((char *) &n, 4) || n > 1u << 20) return -1;
        v.resize(n);
        if (n && !f.read((char *) v.data(), (std::streamsize) n * 4)) return -1;
    }
    std::lock_guard<std::mutex> l(mu_);
    for (size_t i = 0; i < c.size(); ++i)
        if (c[i].size() != calor_[i].size()) return -1;
    calor_ = c;
    // Los más calientes a la RAM ya (con la prioridad más baja), sin pasar de 3/4 de la caché.
    std::vector<std::pair<float, uint64_t>> todos;
    for (size_t il = 0; il < calor_.size(); ++il)
        for (size_t e = 0; e < calor_[il].size(); ++e)
            if (calor_[il][e] > 0) todos.push_back({calor_[il][e], clave((int) il, (int) e)});
    std::sort(todos.begin(), todos.end(), [](auto & a, auto & b) { return a.first > b.first; });
    const size_t max = huecos_.size() * 3 / 4;
    int pedidos = 0;
    for (size_t i = 0; i < todos.size() && (size_t) pedidos < max; ++i, ++pedidos)
        encolar((int) (todos[i].second >> 32), (int) (todos[i].second & 0xffffffffu), 2);
    return pedidos;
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
        Archivo & ar = m_.gguf().archivo(t.archivo);
        if (!ar.leer(t.desplazamiento, p, t.bytes)) throw std::runtime_error("no se pudo leer un experto del disco");
        if (cece::adivino::page_cache_drop::enabled()) cece::adivino::page_cache_drop::drop_range(ar.fd(), t.desplazamiento, t.bytes);
        p += (t.bytes + 63) / 64 * 64;
    }
    const double ms = ms_desde(t0);
    std::lock_guard<std::mutex> l(mu_);
    est_.ms_leyendo += ms;
    est_.bytes_traidos += r.bytes;
    est_.devuelto_al_sistema = cece::adivino::page_cache_drop::advised_bytes().load();
    ++est_.traidos;
}

void Cocina::encolar(int capa, int e, int prioridad) {
    const bool urgente = prioridad == 0;
    const uint64_t k = clave(capa, e);
    auto it = donde_.find(k);
    if (it != donde_.end()) {
        huecos_[it->second].uso = ++reloj_;
        if (prioridad < 2 && huecos_[it->second].estado == Estado::Cargando) {
            // Si estaba en una cola de menos prioridad, pasa delante.
            for (auto * q : {&anticipados_, &lejanos_}) {
                if (q == &anticipados_ && prioridad == 1) continue;
                auto a = std::find(q->begin(), q->end(), k);
                if (a != q->end()) {
                    q->erase(a);
                    (urgente ? urgentes_ : anticipados_).push_back(k);
                    break;
                }
            }
        }
        return;
    }
    // Lo adivinado no puede llenar más de la mitad de la caché (quedaría sin sitio para lo que se pide de verdad).
    if (prioridad > 0 && cargando_ * 2 >= (int) huecos_.size()) return;
    const int ih = buscar_hueco_libre();
    if (ih < 0) return;  // todo fijado: se leerá al pedirlo
    Hueco & h = huecos_[ih];
    h.capa = capa;
    h.e = e;
    h.estado = Estado::Cargando;
    ++cargando_;
    h.uso = ++reloj_;
    donde_[k] = ih;
    (prioridad == 0 ? urgentes_ : prioridad == 1 ? anticipados_ : lejanos_).push_back(k);
    cv_trabajo_.notify_one();
}

void Cocina::bucle_pasaplatos() {
    for (;;) {
        int ih = -1;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_trabajo_.wait(l, [&] { return salir_ || !urgentes_.empty() || !anticipados_.empty() || !lejanos_.empty(); });
            if (salir_) return;
            auto & q = !urgentes_.empty() ? urgentes_ : !anticipados_.empty() ? anticipados_ : lejanos_;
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
            --cargando_;
        }
        cv_listo_.notify_all();
    }
}

void Cocina::anticipar(int capa, const std::vector<int> & expertos, int lejania) {
    std::lock_guard<std::mutex> l(mu_);
    // Lo adivinado para una capa se junta (L+2 ahora y L+1 después pueden apuntar a la misma).
    auto & a = adivinado_[capa];
    const size_t antes = a.size();
    a.insert(a.end(), expertos.begin(), expertos.end());
    std::sort(a.begin(), a.end());
    a.erase(std::unique(a.begin(), a.end()), a.end());
    est_.adivinados += a.size() - antes;
    if (lejania > 1) est_.adivinados_lejos += expertos.size();
    // Los más calientes primero.
    std::vector<int> orden(expertos);
    std::stable_sort(orden.begin(), orden.end(), [&](int x, int y) { return calor_[capa][x] > calor_[capa][y]; });
    for (int e : orden) encolar(capa, e, lejania <= 1 ? 1 : 2);
}

void Cocina::nuevo_paso() {
    std::lock_guard<std::mutex> l(mu_);
    plan_.clear();
    decision_gpu_.clear();
    subidas_paso_ = 0;
    if (++pasos_ % 128 == 0)
    {
        for (auto & v : calor_) for (float & x : v) x *= 0.5f;
        if (!agente_ || pasos_ % 1024 == 0)
            for (auto & v : calor_gpu_) for (float & x : v) x *= 0.5f;
    }
}

int Cocina::modo_agente() {
    std::lock_guard<std::mutex> l(mu_);
    agente_ = true;
    if (!cocinero_ || gpu_.empty()) return 0;
    // Los más usados según el perfil, de más a menos, a los huecos libres de la VRAM.  Quedan como suyos y sus datos se
    // copian la primera vez que se usan (como los que sube el adivino).  Su calor de esta sesión empieza con el del
    // perfil, así los turnos los mantienen.
    std::vector<std::pair<float, uint64_t>> todos;
    for (size_t il = 0; il < calor_.size(); ++il)
        for (size_t e = 0; e < calor_[il].size(); ++e)
            if (calor_[il][e] > 0 && sabe_gpu((int) il, (int) e)) todos.push_back({calor_[il][e], clave((int) il, (int) e)});
    std::stable_sort(todos.begin(), todos.end(), [](auto & a, auto & b) { return a.first > b.first; });
    // El calor del perfil, a escala de 0 a 2: si en esta tarea se usan otros, dos usos bastan para cambiarlos (el perfil
    // es de otras veces y puede no parecerse a lo de ahora).
    const float max_calor = todos.empty() ? 1.0f : todos.front().first;
    int puestos = 0;
    size_t j = 0;
    for (const auto & [c, k] : todos) {
        while (j < gpu_.size() && gpu_[j].capa >= 0) ++j;
        if (j >= gpu_.size()) break;
        if (donde_gpu_.count(k)) continue;
        HuecoGpu & g = gpu_[j];
        g.capa = (int) (k >> 32);
        g.e = (int) (k & 0xffffffffu);
        g.uso = ++reloj_gpu_;
        g.pendiente = true;
        g.adelantado = false;
        donde_gpu_[k] = (int) j;
        calor_gpu_[(size_t) g.capa][(size_t) g.e] = 2.0f * c / max_calor;
        ++puestos;
    }
    return puestos;
}

void Cocina::elegidos(int capa, const std::vector<int> & expertos) {
    std::lock_guard<std::mutex> l(mu_);
    ronda_gpu_ = reloj_gpu_;  // los que se suban a partir de aquí son de esta capa: no se desalojan entre ellos
    // Contabilidad del adivino.
    auto & a = adivinado_[capa];
    bool cancelo = false;
    if (!a.empty()) {
        for (int e : expertos) if (std::binary_search(a.begin(), a.end(), e)) ++est_.elegidos_adivinados;
        for (int e : a) {
            if (std::find(expertos.begin(), expertos.end(), e) != expertos.end()) {
                ++est_.adivinados_bien;
                continue;
            }
            // 🔮 Mal adivinado y aún en la cola (nadie ha empezado a leerlo): ya no hace falta, no se lee.  Con el SSD
            // como cuello de botella, cada lectura que se ahorra es tiempo para las que sí sirven.
            const uint64_t k = clave(capa, e);
            for (auto * q : {&anticipados_, &lejanos_}) {
                auto it = std::find(q->begin(), q->end(), k);
                if (it == q->end()) continue;
                q->erase(it);
                auto d = donde_.find(k);
                if (d != donde_.end() && huecos_[d->second].estado == Estado::Cargando && huecos_[d->second].fijado == 0) {
                    Hueco & h = huecos_[d->second];
                    h.estado = Estado::Vacio;
                    h.capa = h.e = -1;
                    donde_.erase(d);
                    --cargando_;
                    ++est_.cancelados;
                    cancelo = true;
                }
                break;
            }
        }
        est_.elegidos += expertos.size();
        a.clear();
    }
    if (cancelo) cv_listo_.notify_all();  // queda sitio libre (por si alguien esperaba un hueco)
    for (int e : expertos) {
        calor_[capa][e] += 1.0f;
        calor_gpu_[capa][e] += 1.0f;
    }
    // Los que faltan se piden ya, delante de los adivinados.
    for (int e : expertos) encolar(capa, e, 0);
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
    if (ih < 0 && cargando_ > 0) {  // esperar a que algún pasaplatos termine (lo traído se puede desalojar)
        auto t0 = Reloj::now();
        cv_listo_.wait_for(l, std::chrono::seconds(5), [&] { return (ih = buscar_hueco_libre()) >= 0 || cargando_ == 0; });
        est_.ms_esperando += ms_desde(t0);
        if (ih < 0) ih = buscar_hueco_libre();
    }
    if (ih < 0) {
        // Todo fijado: un plato aparte, solo para esta vez.
        std::vector<uint8_t> & buf = aparte_[k];
        buf.resize(bytes_hueco_);
        const Receta & r = recetas_[capa][e];
        l.unlock();
        uint8_t * p = buf.data();
        for (int i = 0; i < r.n; ++i) {
            const Trozo & t = r.t[i];
            if (!m_.gguf().archivo(t.archivo).leer(t.desplazamiento, p, t.bytes))
                throw std::runtime_error("no se pudo leer un experto del disco");
            p += (t.bytes + 63) / 64 * 64;
        }
        return vista(capa, e, buf.data());
    }
    Hueco & h = huecos_[ih];
    h.capa = capa;
    h.e = e;
    h.estado = Estado::Cargando;
    h.uso = ++reloj_;
    h.fijado = 1;
    donde_[k] = ih;
    ++cargando_;
    l.unlock();
    auto t0 = Reloj::now();
    traer(ih);
    l.lock();
    --cargando_;
    est_.ms_esperando += ms_desde(t0);
    h.estado = Estado::Listo;
    cv_listo_.notify_all();
    return vista(capa, e, h.datos);
}

void Cocina::soltar(int capa, int e) {
    std::lock_guard<std::mutex> l(mu_);
    if (aparte_.erase(clave(capa, e))) return;
    auto it = donde_.find(clave(capa, e));
    if (it != donde_.end() && huecos_[it->second].fijado > 0) --huecos_[it->second].fijado;
}

EstadisticasCocina Cocina::estadisticas() {
    std::lock_guard<std::mutex> l(mu_);
    return est_;
}

}  // namespace cece::nucleo
