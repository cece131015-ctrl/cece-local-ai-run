// lector_ik.hpp - 🔀 lector ik_llama.cpp: ik_llama.cpp lee el prompt y el motor propio escribe la respuesta.
//
// ik_llama.cpp tiene núcleos de CPU muy rápidos leyendo muchos tokens a la vez.  Está en una biblioteca aparte (cece_ik,
// ver lector-ik/) que se abre al arrancar si está junto al programa: tiene sus propios ggml y llama, escondidos, así que
// no choca con el llama.cpp de respaldo del programa.  Si no está, o la CPU no tiene lo que se usó al compilarla, o no
// sabe leer el modelo, lee el motor propio.
#pragma once

#include "lector.hpp"

#include "../lector-ik/cece_ik.h"

#include <atomic>
#include <condition_variable>
#include <mutex>

#if defined(_MSC_VER)
#include <intrin.h>
#elif defined(__x86_64__) || defined(__i386__)
#include <cpuid.h>  // (también con MinGW en Windows)
#endif
#if !defined(_WIN32)
#include <dlfcn.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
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

// Ruta completa del programa (para lanzarse a sí mismo).
inline fs::path ruta_del_programa() {
#if defined(_WIN32)
    std::wstring b(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, b.data(), (DWORD) b.size());
    b.resize(n);
    return fs::path(b);
#elif defined(__APPLE__)
    char b[4096];
    uint32_t n = sizeof b;
    if (_NSGetExecutablePath(b, &n) != 0) return fs::path();
    std::error_code ec;
    return fs::canonical(fs::path(b), ec);
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#endif
}

// ¿Tiene esta CPU lo que pide la biblioteca? (cece_ik.cpu: una marca por línea, de cuando se compiló)
inline bool cpu_tiene(const std::string & marca) {
#if defined(_M_X64) || defined(__x86_64__)
    auto cpuid = [](int hoja, int sub, unsigned r[4]) {
#if defined(_MSC_VER)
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
    if (marca == "AVX512VBMI") return avx512_so && (b0[2] & (1u << 1));
    if (marca == "AVX512BF16") return avx512_so && (b1[0] & (1u << 5));
    return false;
#else
    (void) marca;
    return true;
#endif
}

// 📦 Dónde está ik_llama.cpp: junto al programa o, en los paquetes ya compilados, su copia para AVX-512 (carpeta «avx512») si
// esta CPU lo tiene.
inline fs::path carpeta_ik() {
    static const fs::path d = [] {
        const fs::path base = carpeta_del_programa(), alta = base / "avx512";
        std::string marcas;
        if (!leer_archivo(alta / "cece_ik.cpu", marcas) || recortar(marcas).empty()) return base;
        for (const std::string & m : partir(marcas, '\n'))
            if (!recortar(m).empty() && !cpu_tiene(recortar(m))) return base;
        return alta;
    }();
    return d;
}

// La biblioteca, abierta una vez para todo el programa.
struct BibliotecaIk {
    bool ok = false;
    std::string motivo, commit;
    int (*version_api)() = nullptr;
    const char * (*commit_f)() = nullptr;
    cece_ik * (*abrir)(const char *, int, int, int, int, char *, int) = nullptr;
    void (*cerrar)(cece_ik *) = nullptr;
    int (*leer)(cece_ik *, const int32_t *, int, int, const volatile int *, int *) = nullptr;
    decltype(&cece_ik_posiciones) posiciones = nullptr;
    decltype(&cece_ik_filas) filas = nullptr;
    decltype(&cece_ik_copiar_estado) copiar_estado = nullptr;
    decltype(&cece_ik_poner) poner = nullptr;
    int (*recurrente)(const cece_ik *) = nullptr;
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
        const fs::path dir = carpeta_ik();
#if defined(_WIN32)
        const fs::path f = dir / "cece_ik.dll";
#elif defined(__APPLE__)
        const fs::path f = dir / "libcece_ik.dylib";
#else
        const fs::path f = dir / "libcece_ik.so";
#endif
        std::error_code ec;
        if (!fs::exists(f, ec)) { b.motivo = "isn't built (" + ruta_txt(f.filename()) + ")"; return b; }
        std::string marcas;
        if (leer_archivo(dir / "cece_ik.cpu", marcas))
            for (const std::string & m : partir(marcas, '\n'))
                if (!recortar(m).empty() && !cpu_tiene(recortar(m))) {
                    b.motivo = "was built for another CPU (this one lacks " + recortar(m) + "): rebuild with the installer";
                    return b;
                }
#if defined(_WIN32)
        HMODULE h = LoadLibraryW(f.wstring().c_str());
        if (!h) { b.motivo = "couldn't open " + ruta_txt(f.filename()); return b; }
        auto sim = [h](const char * n) { return (void *) GetProcAddress(h, n); };
#else
        void * h = dlopen(f.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!h) { b.motivo = std::string("couldn't open: ") + dlerror(); return b; }
        auto sim = [h](const char * n) { return dlsym(h, n); };
#endif
        b.version_api = (int (*)()) sim("cece_ik_version_api");
        b.commit_f = (const char * (*)()) sim("cece_ik_commit");
        b.abrir = (decltype(b.abrir)) sim("cece_ik_abrir");
        b.cerrar = (decltype(b.cerrar)) sim("cece_ik_cerrar");
        b.leer = (decltype(b.leer)) sim("cece_ik_leer");
        b.posiciones = (decltype(b.posiciones)) sim("cece_ik_posiciones");
        b.filas = (decltype(b.filas)) sim("cece_ik_filas");
        b.copiar_estado = (decltype(b.copiar_estado)) sim("cece_ik_copiar_estado");
        b.poner = (decltype(b.poner)) sim("cece_ik_poner");
        b.olvidar = (decltype(b.olvidar)) sim("cece_ik_olvidar");
        b.recurrente = (decltype(b.recurrente)) sim("cece_ik_recurrente");
        b.motivo_f = (decltype(b.motivo_f)) sim("cece_ik_motivo");
        if (!b.version_api || b.version_api() != CECE_IK_VERSION_API) { b.motivo = "library from another version: rebuild with the installer"; return b; }
        if (!b.abrir || !b.cerrar || !b.leer || !b.posiciones || !b.filas || !b.copiar_estado || !b.poner || !b.olvidar || !b.motivo_f || !b.commit_f || !b.recurrente) {
            b.motivo = "the library is incomplete";
            return b;
        }
        b.commit = b.commit_f();
        b.ok = true;
        return b;  // (la biblioteca se queda abierta hasta salir)
    }
};

// Arquitecturas cuya caché pasa entre ik_llama.cpp y el motor propio: las de atención normal, DeepSeek/Kimi (MLA: solo
// la K comprimida) y los Qwen híbridos (Qwen3-Next, Qwen3.5/3.6: también el estado de sus capas recurrentes).
inline bool lector_ik_sabe(const std::string & arch) {
    return lector_atencion_normal(arch) || arch == "deepseek2" || arch == "qwen3next" || arch == "qwen35" || arch == "qwen35moe";
}

// 🔀 Prueba en otro proceso que ik_llama.cpp abre este modelo y lee: con algunos modelos que no conoce, ik_llama.cpp
// se para del todo (abort) y no se puede capturar; así no tira el programa.  (El otro proceso es este mismo programa con
// la orden escondida «__probar-ik», que imprime IK-OK si fue bien.)
inline bool probar_ik_aparte(const fs::path & modelo, std::string & motivo, bool reordenar = false, bool kv8 = false) {
    const std::string exe = ruta_txt(ruta_del_programa()), mod = ruta_txt(modelo), extra = std::string(reordenar ? " --reordenar" : "") + (kv8 ? " --kv8" : "");
#if defined(_WIN32)
    const std::string orden = "\"\"" + exe + "\" __probar-ik \"" + mod + "\"" + extra + " 2>&1\"";
#else
    auto sh = [](const std::string & x) {
        std::string r = "'";
        for (char c : x) r += c == '\'' ? std::string("'\\''") : std::string(1, c);
        return r + "'";
    };
    const std::string orden = sh(exe) + " __probar-ik " + sh(mod) + extra + " 2>&1";
#endif
    FILE * f = abrir_proceso(orden, "r");
    if (!f) { motivo = "couldn't test it apart"; return false; }
    std::string salida, ultima;
    char b[4096];
    while (std::fgets(b, sizeof b, f)) {
        salida += b;
        const std::string l = recortar(b);
        if (!l.empty() && l.find_first_not_of("=-") != std::string::npos) ultima = l;
    }
    cerrar_proceso(f);
    if (salida.find("IK-OK") != std::string::npos) return true;
    const size_t no = salida.find("IK-NO ");
    motivo = no != std::string::npos ? recortar(salida.substr(no + 6, salida.find('\n', no) - no - 6))
                                     : "it stopped while opening this model (" + ultima.substr(0, 120) + ")";
    return false;
}

class LectorIk : public Lector {
  public:
    ~LectorIk() override { cerrar(); }

    // `ventana`: pasos de la ventana de convolución de las capas recurrentes (ssm_conv - 1; 0 si no tiene); `hv`: lado de
    // las matrices de su estado (ssm_interno / ssm_dt_rango).
    // `reordenar`: copia de los pesos reordenada para los núcleos de ik_llama.cpp (lee ~10 % más rápido; ocupa el
    // tamaño del modelo en RAM).  `kv8`: su memoria K/V en 8 bits (la mitad de RAM y mucho más rápido con prompts largos).
    bool abrir(const fs::path & archivo, int n_ctx, int hilos, int lote, int ventana, int hv, bool reordenar, bool kv8, std::string & err) {
        ventana_ = ventana;
        hilos_ = hilos;
        hv_ = hv;
        cerrar();
        BibliotecaIk & b = BibliotecaIk::una();
        if (!b.ok) { err = "ik_llama.cpp: " + b.motivo; return false; }
        char e[512] = {0};
        ik_ = b.abrir(ruta_txt(archivo).c_str(), n_ctx, hilos, lote, (reordenar ? CECE_IK_REORDENAR : 0) | (kv8 ? CECE_IK_KV8 : 0), e, (int) sizeof e);
        if (!ik_) { err = std::string("ik_llama.cpp: ") + e; return false; }
        recurrente_ = b.recurrente(ik_) != 0;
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
        st.reservar(hasta);  // (la memoria K/V crece al usarse)
        const auto t0 = std::chrono::steady_clock::now();
        size_t comun = 0;
        while (comun < en_cache_.size() && comun < (size_t) hasta && en_cache_[comun] == prompt[comun]) ++comun;
        // Si le falta un trozo grande que el motor propio ya tiene, se lo pasa en vez de leerlo otra vez.  Con capas
        // recurrentes también si lo suyo no es el principio del prompt (no puede volver atrás: tendría que leerlo todo).
        const bool suyo_vale = comun == en_cache_.size();
        if ((int) comun < desde && formato_ && (desde - (int) comun >= 256 || (recurrente_ && !suyo_vale)))
            pasar_al_lector(prompt, desde, st);
        Punteros q(st);
        static volatile int parar = 0;
        parar = 0;
        int leidos = 0;
        // Vigía de Ctrl+C mientras lee.  Duerme en una variable de condición: al acabar se le despierta y no hay que
        // esperar a que termine su siesta (antes, hasta 20 ms por lectura).
        bool fin = false;
        std::mutex mf;
        std::condition_variable cf;
        const bool para_hilo = g_parar_hilo;  // (la señal de parar de quien pide: el vigía es otro hilo)
        std::thread vigia([&] {
            std::unique_lock<std::mutex> l(mf);
            while (!fin) {
                if (g_parar.load() || para_hilo) parar = 1;
                cf.wait_for(l, std::chrono::milliseconds(20));
            }
        });
        const int rc = b.leer(ik_, prompt.data(), desde, hasta, &parar, &leidos);
        {
            std::lock_guard<std::mutex> l(mf);
            fin = true;
        }
        cf.notify_one();
        vigia.join();
        if (rc != 0) { en_cache_.clear(); formato_ = false; return fallo(b.motivo_f(ik_)); }
        en_cache_.assign(prompt.begin(), prompt.begin() + hasta);
        if (b.copiar_estado(ik_, (int) q.dk.size(), q.dk.data(), q.dv.data(), q.conv.data(), q.nconv.data(), q.ssm.data(), q.nssm.data(),
                            ventana_, hv_) != 0) {
            const std::string m = b.motivo_f(ik_);
            olvidar();
            return fallo(m.c_str());
        }
        if (!copiar_filas(desde, hasta, st)) { olvidar(); return fallo("positions are missing"); }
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
    bool formato_ = false;   // ya leyó una vez: sabe el formato y se le puede pasar una caché
    bool recurrente_ = false;
    int ventana_ = 0, hv_ = 0;

    int hilos_ = 1;

    // Cuánto mide la caché del motor propio, capa a capa (0 donde la capa no tiene esa parte), y sus estados recurrentes.
    struct Punteros {
        std::vector<float *> conv, ssm;
        std::vector<int64_t> dk, dv, nconv, nssm;
        explicit Punteros(nucleo::Estado & st) {
            for (size_t il = 0; il < st.k.size(); ++il) {
                dk.push_back(st.k[il].ancho());
                dv.push_back(st.v[il].ancho());
                const bool r = il < st.conv.size() && !st.conv[il].empty();
                conv.push_back(r ? st.conv[il].data() : nullptr);
                ssm.push_back(r ? st.ssm[il].data() : nullptr);
                nconv.push_back(r ? (int64_t) st.conv[il].size() : 0);
                nssm.push_back(r ? (int64_t) st.ssm[il].size() : 0);
            }
        }
    };

    // Un trabajo por lado y capa, repartidos entre los hilos (con pocos tokens, en este mismo).
    template <class F> void por_capas(size_t capas, int tokens, F && f) const {
        std::atomic<size_t> sig{0};
        const auto faena = [&] { for (size_t i; (i = sig.fetch_add(1)) < capas * 2;) f((int) (i % 2), i / 2); };
        std::vector<std::thread> hs;
        for (int h = 1; h < (tokens >= 256 ? std::clamp(hilos_, 1, 8) : 1); ++h) hs.emplace_back(faena);
        faena();
        for (auto & h : hs) h.join();
    }
    bool copiar_filas(int desde, int hasta, nucleo::Estado & st) {
        BibliotecaIk & b = BibliotecaIk::una();
        const int32_t * pos = nullptr;
        const int n = b.posiciones(ik_, &pos);
        int hay = 0;
        for (int i = 0; i < n; ++i) hay += pos[i] >= desde && pos[i] < hasta;
        if (hay != hasta - desde) return false;
        std::atomic<bool> ok{true};
        por_capas(st.k.size(), hay, [&](int lado, size_t il) {
            nucleo::LadoKV & x = lado == 0 ? st.k[il] : st.v[il];
            if (x.vacio()) return;
            int tipo = -1;
            const uint8_t * datos = nullptr;
            uint64_t fila = 0;
            if (b.filas(ik_, lado, (int) il, &tipo, &datos, &fila) != 0 || !datos ||
                fila != nucleo::LadoKV::bytes_fila_ggml(tipo, x.ancho())) { ok = false; return; }
            std::vector<float> tmp;
            for (int i = 0; i < n; ++i)
                if (pos[i] >= desde && pos[i] < hasta) x.poner_ggml(pos[i], tipo, datos + (size_t) i * fila, tmp);
        });
        return ok;
    }

    void olvidar() {
        BibliotecaIk::una().olvidar(ik_);
        en_cache_.clear();
    }
    // (con capas recurrentes, el estado del motor propio es el de la posición `hasta`: preparar_memoria lo deja así)
    void pasar_al_lector(const std::vector<int32_t> & prompt, int hasta, nucleo::Estado & st) {
        Punteros q(st);
        std::vector<const float *> cc(q.conv.begin(), q.conv.end()), sc(q.ssm.begin(), q.ssm.end());
        const auto llenar = [](void * quien, int lado, int capa, int n, int tipo, uint64_t fila, uint8_t * dst) {
            const nucleo::Estado & e = *(const nucleo::Estado *) quien;
            std::vector<float> tmp;
            for (int p = 0; p < n; ++p) (lado == 0 ? e.k : e.v)[(size_t) capa].sacar_ggml(p, tipo, dst + (size_t) p * fila, tmp);
        };
        if (hasta > 0 && BibliotecaIk::una().poner(ik_, prompt.data(), hasta, (int) q.dk.size(), q.dk.data(), q.dv.data(), llenar, &st,
                                                   cc.data(), q.nconv.data(), sc.data(), q.nssm.data(), ventana_, hv_) == 0)
            en_cache_.assign(prompt.begin(), prompt.begin() + hasta);
        else
            en_cache_.clear();
    }
};

}  // namespace cece
