// lector_ik.hpp - 🔀 lector ik_llama.cpp: ik_llama.cpp lee el prompt y el motor propio escribe la respuesta.
//
// Igual que lector_llama.hpp, pero con ik_llama.cpp (núcleos de CPU más rápidos leyendo muchos tokens a la vez).  Está
// en una biblioteca aparte (cece_ik, ver lector-ik/) que se abre al arrancar si está junto al programa: tiene sus propios
// ggml y llama, escondidos, así que no choca con el llama.cpp del programa.  Si no está, o la CPU no tiene lo que se usó
// al compilarla, o no sabe leer el modelo, lee llama.cpp como antes.
#pragma once

#include "lector_llama.hpp"

#include "../lector-ik/cece_ik.h"

#if defined(_WIN32)
#include <intrin.h>
#else
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
#if defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>
#endif
#endif

namespace cece {

// Carpeta del programa (donde están sus bibliotecas).
inline fs::path carpeta_del_programa() {
#if defined(_WIN32)
    std::wstring b(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, b.data(), (DWORD) b.size());
    b.resize(n);
    return fs::path(b).parent_path();
#elif defined(__APPLE__)
    char b[4096];
    uint32_t n = sizeof b;
    if (_NSGetExecutablePath(b, &n) != 0) return fs::path();
    std::error_code ec;
    return fs::canonical(fs::path(b), ec).parent_path();
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

// ¿Tiene esta CPU lo que pide la biblioteca? (cece_ik.cpu: una marca por línea, de cuando se compiló)
inline bool cpu_tiene(const std::string & marca) {
#if defined(_M_X64) || defined(__x86_64__)
    auto cpuid = [](int hoja, int sub, unsigned r[4]) {
#if defined(_WIN32)
        int x[4];
        __cpuidex(x, hoja, sub);
        for (int i = 0; i < 4; ++i) r[i] = (unsigned) x[i];
#else
        __cpuid_count(hoja, sub, r[0], r[1], r[2], r[3]);
#endif
    };
    unsigned a[4] = {0}, b0[4] = {0}, b1[4] = {0};
    cpuid(0, 0, a);
    const unsigned max = a[0];
    unsigned c1[4] = {0};
    cpuid(1, 0, c1);
    if (max >= 7) { cpuid(7, 0, b0); cpuid(7, 1, b1); }
    uint64_t xcr0 = 0;
    if (c1[2] & (1u << 27)) {  // OSXSAVE: el sistema guarda los registros anchos
#if defined(_WIN32)
        xcr0 = _xgetbv(0);
#else
        unsigned lo = 0, hi = 0;
        __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
        xcr0 = ((uint64_t) hi << 32) | lo;
#endif
    }
    const bool avx_so = (xcr0 & 0x6) == 0x6, avx512_so = (xcr0 & 0xE6) == 0xE6;
    if (marca == "FMA") return avx_so && (c1[2] & (1u << 12));
    if (marca == "F16C") return avx_so && (c1[2] & (1u << 29));
    if (marca == "AVX2") return avx_so && (b0[1] & (1u << 5));
    if (marca == "AVXVNNI") return avx_so && (b1[0] & (1u << 4));
    if (marca == "AVX512F") return avx512_so && (b0[1] & (1u << 16));
    if (marca == "AVX512DQ") return avx512_so && (b0[1] & (1u << 17));
    if (marca == "AVX512BW") return avx512_so && (b0[1] & (1u << 30));
    if (marca == "AVX512VL") return avx512_so && (b0[1] & (1u << 31));
    if (marca == "AVX512VNNI") return avx512_so && (b0[2] & (1u << 11));
    if (marca == "AVX512BF16") return avx512_so && (b1[0] & (1u << 5));
    return false;
#else
    (void) marca;
    return true;
#endif
}

// La biblioteca, abierta una vez para todo el programa.
struct BibliotecaIk {
    bool ok = false;
    std::string motivo, commit;
    int (*version_api)() = nullptr;
    const char * (*commit_f)() = nullptr;
    cece_ik * (*abrir)(const char *, int, int, int, char *, int) = nullptr;
    void (*cerrar)(cece_ik *) = nullptr;
    int (*leer)(cece_ik *, const int32_t *, int, int, const volatile int *, int *) = nullptr;
    int (*copiar)(cece_ik *, int, int, int, float * const *, const int64_t *, float * const *, const int64_t *) = nullptr;
    int (*poner)(cece_ik *, const int32_t *, int, int, const float * const *, const int64_t *, const float * const *, const int64_t *) = nullptr;
    void (*olvidar)(cece_ik *) = nullptr;
    const char * (*motivo_f)(const cece_ik *) = nullptr;

    static BibliotecaIk & una() {
        static BibliotecaIk b = cargar();
        return b;
    }

  private:
    static BibliotecaIk cargar() {
        BibliotecaIk b;
        if (const char * v = std::getenv("CECE_SIN_IK"); v && *v && *v != '0') { b.motivo = "CECE_SIN_IK"; return b; }
        const fs::path dir = carpeta_del_programa();
#if defined(_WIN32)
        const fs::path f = dir / "cece_ik.dll";
#elif defined(__APPLE__)
        const fs::path f = dir / "libcece_ik.dylib";
#else
        const fs::path f = dir / "libcece_ik.so";
#endif
        std::error_code ec;
        if (!fs::exists(f, ec)) { b.motivo = "no está compilado (" + ruta_txt(f.filename()) + ")"; return b; }
        std::string marcas;
        if (leer_archivo(dir / "cece_ik.cpu", marcas))
            for (const std::string & m : partir(marcas, '\n'))
                if (!recortar(m).empty() && !cpu_tiene(recortar(m))) {
                    b.motivo = "se compiló para otra CPU (esta no tiene " + recortar(m) + "): recompila con el instalador";
                    return b;
                }
#if defined(_WIN32)
        HMODULE h = LoadLibraryW(f.wstring().c_str());
        if (!h) { b.motivo = "no se pudo abrir " + ruta_txt(f.filename()); return b; }
        auto sim = [h](const char * n) { return (void *) GetProcAddress(h, n); };
#else
        void * h = dlopen(f.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) { b.motivo = std::string("no se pudo abrir: ") + dlerror(); return b; }
        auto sim = [h](const char * n) { return dlsym(h, n); };
#endif
        b.version_api = (int (*)()) sim("cece_ik_version_api");
        b.commit_f = (const char * (*)()) sim("cece_ik_commit");
        b.abrir = (decltype(b.abrir)) sim("cece_ik_abrir");
        b.cerrar = (decltype(b.cerrar)) sim("cece_ik_cerrar");
        b.leer = (decltype(b.leer)) sim("cece_ik_leer");
        b.copiar = (decltype(b.copiar)) sim("cece_ik_copiar");
        b.poner = (decltype(b.poner)) sim("cece_ik_poner");
        b.olvidar = (decltype(b.olvidar)) sim("cece_ik_olvidar");
        b.motivo_f = (decltype(b.motivo_f)) sim("cece_ik_motivo");
        if (!b.version_api || !b.abrir || !b.cerrar || !b.leer || !b.copiar || !b.poner || !b.olvidar || !b.motivo_f || !b.commit_f) {
            b.motivo = "biblioteca incompleta";
            return b;
        }
        if (b.version_api() != CECE_IK_VERSION_API) { b.motivo = "biblioteca de otra versión: recompila con el instalador"; return b; }
        b.commit = b.commit_f();
        b.ok = true;
        return b;  // (la biblioteca se queda abierta hasta salir)
    }
};

// Arquitecturas cuya caché pasa entre ik_llama.cpp y el motor propio (atención normal, como el lector de llama.cpp).
inline bool lector_ik_sabe(const std::string & arch) { return lector_llama_sabe(arch); }

class LectorIk : public Lector {
  public:
    ~LectorIk() override { cerrar(); }

    bool abrir(const fs::path & archivo, int n_ctx, int hilos, int lote, std::string & err) {
        cerrar();
        BibliotecaIk & b = BibliotecaIk::una();
        if (!b.ok) { err = "ik_llama.cpp: " + b.motivo; return false; }
        char e[512] = {0};
        ik_ = b.abrir(ruta_txt(archivo).c_str(), n_ctx, hilos, lote, e, (int) sizeof e);
        if (!ik_) { err = std::string("ik_llama.cpp: ") + e; return false; }
        return true;
    }
    void cerrar() {
        if (ik_) BibliotecaIk::una().cerrar(ik_);
        ik_ = nullptr;
        en_cache_.clear();
        formato_ = false;
    }
    bool abierto() const override { return ik_ != nullptr; }
    const char * nombre() const override { return "ik_llama.cpp"; }

    bool leer(const std::vector<int32_t> & prompt, int desde, int hasta, nucleo::Estado & st) override {
        BibliotecaIk & b = BibliotecaIk::una();
        if (!ik_ || desde < 0 || hasta <= desde || hasta > (int) prompt.size() || hasta >= st.n_ctx) return fallo("rango");
        const auto t0 = std::chrono::steady_clock::now();
        size_t comun = 0;
        while (comun < en_cache_.size() && comun < (size_t) hasta && en_cache_[comun] == prompt[comun]) ++comun;
        // Si le falta un trozo grande que el motor propio ya tiene, se lo pasa en vez de leerlo otra vez.
        if ((int) comun < desde && desde - (int) comun >= 256 && formato_) pasar_al_lector(prompt, desde, st);
        std::vector<float *> k, v;
        std::vector<int64_t> dk, dv;
        punteros(st, k, dk, v, dv);
        static volatile int parar = 0;
        parar = 0;
        int leidos = 0;
        std::atomic<bool> fin{false};
        std::thread vigia([&] {  // Ctrl+C mientras lee
            while (!fin.load()) {
                if (g_parar.load()) parar = 1;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        });
        const int rc = b.leer(ik_, prompt.data(), desde, hasta, &parar, &leidos);
        fin = true;
        vigia.join();
        if (rc != 0) { en_cache_.clear(); formato_ = false; return fallo(b.motivo_f(ik_)); }
        en_cache_.assign(prompt.begin(), prompt.begin() + hasta);
        if (b.copiar(ik_, desde, hasta, (int) k.size(), k.data(), dk.data(), v.data(), dv.data()) != 0) {
            const std::string m = b.motivo_f(ik_);
            olvidar();
            return fallo(m.c_str());
        }
        formato_ = true;
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        leidos_ = leidos;
        tok_s_ = s > 0 ? (hasta - desde) / s : 0;
        return true;
    }
    void reiniciar() override { if (ik_) olvidar(); }

  private:
    cece_ik * ik_ = nullptr;
    std::vector<int32_t> en_cache_;
    bool formato_ = false;  // ya leyó una vez: sabe el formato y se le puede pasar una caché

    void olvidar() {
        BibliotecaIk::una().olvidar(ik_);
        en_cache_.clear();
    }
    static void punteros(nucleo::Estado & st, std::vector<float *> & k, std::vector<int64_t> & dk, std::vector<float *> & v,
                         std::vector<int64_t> & dv) {
        for (size_t il = 0; il < st.k.size(); ++il) {
            k.push_back(st.k[il].data());
            v.push_back(st.v[il].data());
            dk.push_back((int64_t) (st.k[il].size() / (size_t) st.n_ctx));
            dv.push_back((int64_t) (st.v[il].size() / (size_t) st.n_ctx));
        }
    }
    void pasar_al_lector(const std::vector<int32_t> & prompt, int hasta, nucleo::Estado & st) {
        std::vector<float *> k, v;
        std::vector<int64_t> dk, dv;
        punteros(st, k, dk, v, dv);
        std::vector<const float *> kc(k.begin(), k.end()), vc(v.begin(), v.end());
        if (BibliotecaIk::una().poner(ik_, prompt.data(), hasta, (int) k.size(), kc.data(), dk.data(), vc.data(), dv.data()) == 0)
            en_cache_.assign(prompt.begin(), prompt.begin() + hasta);
        else
            en_cache_.clear();
    }
};

}  // namespace cece
