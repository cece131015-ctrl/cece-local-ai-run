// perfiles.hpp - equipos "de referencia" para los que cece-local-ai-run viene programado: cuánta VRAM y RAM tienen,
// qué modelo corren y cuántos tok/s se esperan.  Sirven para tres cosas:
//   · `perfil`            lista los perfiles y dice si el objetivo de velocidad es posible con ese equipo
//   · `perfil ID`         tabla por cuantización (qué cabe dónde y a qué velocidad) y cuál recomienda
//   · `--equipo ID`       limita VRAM/RAM a las del perfil (para probar como si fuera ese equipo), elige su modelo y
//                         su cuantización si no pides otros, y reparte la memoria como el perfil
// Las velocidades son una ESTIMACIÓN (la misma de la calculadora): tok/s ≈ ancho de banda ÷ GB activos por token.
#pragma once

#include "util.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace cece {

struct ModeloPerfil {
    std::string id, nombre;
    double total = 0, activos = 0, fijos = 0, kv_kb = 0;  // miles de millones de parámetros · KB de caché por token
    bool moe = false;
};

struct PerfilEquipo {
    std::string id, nombre, resumen;
    double vram = 0, gpu_gbs = 0, gpu_tflops = 0;          // GB · GB/s · TFLOPS FP16
    double ram = 0, ram_gbs = 0, cpu_gbs = 0, cpu_gflops = 0;
    double pcie_gbs = 25;                                    // GB/s reales del puerto de la gráfica (PCIe 4.0 x16 ≈ 25)
    double ssd_gbs = 6.5, ssd_gb = 1000;
    std::string modelo;                                      // id del catálogo
    double obj_leer = 0, obj_escribir = 0;                   // tok/s (0 = sin objetivo)
    int contexto = 8192;
    std::string nota;
};

struct CuantPerfil { const char * nombre; double bits; };
inline const std::vector<CuantPerfil> & cuants_perfil() {
    static const std::vector<CuantPerfil> v = {{"Q4_K_M", 4.85}, {"MXFP4", 4.25}, {"Q3_K_M", 3.9}, {"Q3_K_S", 3.5},
                                                {"IQ3_XXS", 3.1}, {"Q2_K", 3.0}, {"IQ2_M", 2.7}, {"IQ2_XXS", 2.1},
                                                {"IQ1_M", 1.75}, {"IQ1_S", 1.56}};
    return v;
}

inline std::vector<ModeloPerfil> modelos_perfil() {
    return {{"gpt-oss-120b", "gpt-oss 120B", 117, 5.1, 3.0, 72, true},
            {"kimi-k2.7-code", "Kimi K2.7 Code", 1000, 32, 15, 69, true}};
}
inline const ModeloPerfil * modelo_perfil(const std::string & id) {
    static const std::vector<ModeloPerfil> v = modelos_perfil();
    for (const auto & m : v) if (m.id == id) return &m;
    return nullptr;
}

inline std::vector<PerfilEquipo> perfiles_de_serie() {
    std::vector<PerfilEquipo> v;
    {   // 16 GB de VRAM (clase RTX 5070 Ti / 5080) + 32 GB de DDR5 + Ryzen 7: gpt-oss 120B a 100 / 50 tok/s
        PerfilEquipo p;
        p.id = "16-32";
        p.nombre = "16 GB VRAM + 32 GB RAM";
        p.resumen = "gráfica de 16 GB (~900 GB/s, clase RTX 5070 Ti), 32 GB DDR5-6000, Ryzen 9 de 16 núcleos, NVMe PCIe 4";
        p.vram = 16; p.gpu_gbs = 896; p.gpu_tflops = 44;
        p.ram = 32; p.ram_gbs = 96; p.cpu_gbs = 72; p.cpu_gflops = 2400;
        p.modelo = "gpt-oss-120b";
        p.obj_leer = 300; p.obj_escribir = 50;   // leer más rápido que llama.cpp (210-231 tok/s), escribir a 50
        p.nota = "El formato original (MXFP4, 62 GB) no cabe en 16+32 GB: sale a ~12 tok/s. Con ~3 bits (44 GB) sí llega.";
        v.push_back(p);
    }
    {   // RTX 5090 + 128 GB: Kimi K2.7 Code
        PerfilEquipo p;
        p.id = "5090-128";
        p.nombre = "RTX 5090 (32 GB) + 128 GB RAM";
        p.resumen = "RTX 5090 de 32 GB (1 792 GB/s), 128 GB DDR5-6000, Ryzen 9 de 16 núcleos, NVMe PCIe 4 de 4 TB";
        p.vram = 32; p.gpu_gbs = 1792; p.gpu_tflops = 105;
        p.ram = 128; p.ram_gbs = 96; p.cpu_gbs = 160; p.cpu_gflops = 2400;
        p.ssd_gb = 4000; p.pcie_gbs = 50;
        p.modelo = "kimi-k2.7-code";
        p.obj_leer = 0; p.obj_escribir = 0;
        p.nota = "Un billón de parámetros no cabe en 160 GB: lo que sobra se lee del SSD, y eso manda en la velocidad.";
        v.push_back(p);
    }
    return v;
}
inline const PerfilEquipo * buscar_perfil(const std::string & id) {
    static const std::vector<PerfilEquipo> v = perfiles_de_serie();
    const std::string q = minus(id);
    for (const auto & p : v) if (p.id == q) return &p;
    return nullptr;
}

// ------------------------------------------------------------------ estimador (el mismo que la calculadora)
struct Estimacion {
    double escribir = 0, leer = 0, bytes_total = 0, en_gpu = 0, en_ram = 0, en_ssd = 0, kv = 0;
    bool no_cabe = false;
    char cuello = 'g';   // g = gráfica, r = RAM/CPU, s = SSD
};

inline Estimacion estimar_perfil(const PerfilEquipo & p, const ModeloPerfil & m, double bits, int ctx, bool cache_expertos = true) {
    Estimacion r;
    const double Wt = m.total * bits / 8, Wf = m.moe ? m.fijos * bits / 8 : Wt, We = std::max(0.0, Wt - Wf);
    const double Aa = m.activos * bits / 8, Ae = m.moe ? std::max(0.0, Aa - Wf) : 0.0;
    const double kv = m.kv_kb * ctx / 1e6;
    double fast = p.vram > 0 ? std::max(0.0, p.vram * 0.92 - 0.8) : 0.0, ram = std::max(0.0, p.ram - 3);
    const double fast_bw = p.gpu_gbs * 0.72, ram_rate = std::max(0.1, std::min(p.ram_gbs * 0.7, p.cpu_gbs)), ssd_rate = p.ssd_gbs * 0.6;
    double kvF = 0, kvR = 0;
    if (fast > kv + 1) { kvF = kv; fast -= kv; } else { kvR = kv; ram -= kv; }
    ram = std::max(0.0, ram);
    const double fF = std::min(Wf, fast); fast -= fF;
    const double fR = std::min(Wf - fF, ram); ram -= fR;
    const double fS = Wf - fF - fR;
    const double eF = std::min(We, fast); fast -= eF;
    const double eR = std::min(We - eF, ram);
    const double eS = We - eF - eR;
    double pF = 0, pR = 0, pS = 0;
    if (We > 0) {
        const double sk = cache_expertos ? 0.75 : 1.0;
        pF = std::pow(eF / We, sk);
        const double pFR = std::pow((eF + eR) / We, sk);
        pR = pFR - pF;
        pS = 1 - pFR;
    }
    auto t = [](double b, double rate) { return b > 1e-9 ? b / std::max(rate, 1e-6) : 0.0; };
    const double kr = 0.5;
    const double tF = t(fF + pF * Ae + kvF * kr, fast_bw), tR = t(fR + pR * Ae + kvR * kr, ram_rate), tS = t(fS + pS * Ae, ssd_rate);
    const double tot = tF + tR + tS + (p.vram > 0 ? 0.0012 : 0.0006);
    r.bytes_total = Wt; r.en_gpu = fF + eF + kvF; r.en_ram = fR + eR + kvR; r.en_ssd = fS + eS; r.kv = kv;
    r.no_cabe = r.en_ssd > p.ssd_gb * 0.9;
    const double fl = 2 * m.activos * 1e9, eff = 0.33;
    const double gfF = p.gpu_tflops * 1000 * eff * 1e9, gfR = std::max(1.0, p.cpu_gflops) * eff * 1e9;
    auto cuota = [&](double x) { return Wt > 0 ? x / Wt : 0.0; };
    const double tp = cuota(fF + eF) * fl / std::max(gfF, 1.0) + cuota(fR + eR) * fl / gfR + (r.en_ssd > 0 ? (r.en_ssd / 512) / std::max(ssd_rate, 1e-6) : 0.0);
    // Leer con el puente de la CPU a la gráfica (lo que hacen llama.cpp y Basalt con lotes grandes): en cada lote de `u` tokens casi
    // todos los expertos se usan, así que lo que no cabe en la gráfica viaja por PCIe y se calcula en la GPU, tapando el viaje con el
    // cálculo.  Lo que está en el SSD se lee antes.  Eficiencia del viaje 0,7.
    double leer_puente = 0;
    if (p.vram > 0 && p.pcie_gbs > 0) {
        const double u = 2048, viaje = (r.en_ram) / std::max(1e-6, p.pcie_gbs * 0.7), ssd = r.en_ssd / std::max(1e-6, ssd_rate);
        const double calc = u * fl / std::max(gfF, 1.0);
        leer_puente = u / (std::max(viaje, calc) + ssd + 0.02);
    }
    r.escribir = r.no_cabe ? 0 : 1 / tot;
    r.leer = r.no_cabe ? 0 : std::max(1 / tp, leer_puente);
    const double mx = std::max({tF, tR, tS});
    r.cuello = (mx == tS && tS > 0) ? 's' : (mx == tF ? 'g' : 'r');
    return r;
}

inline bool cumple_objetivo(const PerfilEquipo & p, const Estimacion & e) {
    return !e.no_cabe && e.escribir >= p.obj_escribir && e.leer >= p.obj_leer;
}

// La cuantización más alta (más calidad) que cumple el objetivo; sin objetivo, la más alta que da al menos 3 tok/s;
// si ninguna sirve, la más baja.
inline std::string cuant_recomendada(const PerfilEquipo & p, const ModeloPerfil & m, Estimacion * salida = nullptr) {
    std::vector<CuantPerfil> orden = cuants_perfil();
    std::sort(orden.begin(), orden.end(), [](const CuantPerfil & a, const CuantPerfil & b) { return a.bits > b.bits; });
    const bool con_objetivo = p.obj_escribir > 0 || p.obj_leer > 0;
    for (const auto & c : orden) {
        const Estimacion e = estimar_perfil(p, m, c.bits, p.contexto);
        if (con_objetivo ? cumple_objetivo(p, e) : (!e.no_cabe && e.escribir >= 3.0)) { if (salida) *salida = e; return c.nombre; }
    }
    if (con_objetivo) {   // nadie cumple todo: la de más calidad que al menos cumple escribir
        for (const auto & c : orden) {
            const Estimacion e = estimar_perfil(p, m, c.bits, p.contexto);
            if (!e.no_cabe && e.escribir >= p.obj_escribir) { if (salida) *salida = e; return c.nombre; }
        }
    }
    if (salida) *salida = estimar_perfil(p, m, orden.back().bits, p.contexto);
    return orden.back().nombre;
}

inline std::string cuello_txt(char c) { return c == 's' ? "el SSD" : (c == 'r' ? "la RAM y la CPU" : "la gráfica"); }

}  // namespace cece
