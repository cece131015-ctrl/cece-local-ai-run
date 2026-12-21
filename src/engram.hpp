// engram.hpp - 📖 Diccionario Engram de texto, para todos los modelos.
//
// Lo que escribes en los chats, el código y los documentos que lee o escribe el agente y los que le das (RAG) se guardan
// en el disco (<datos>/engram/corpus.txt) y se indexan por n-gramas de bytes: «tras estos 32 (o 12) bytes vino esto».
// Mientras un modelo escribe, se busca el final de lo escrito en el diccionario y lo que vino detrás la última vez se le
// propone como borrador (escritura especulativa): si coincide (un nombre de función, una ruta, una frase que repites,
// el código que acaba de leer), el modelo lo confirma de una vez en lugar de token a token.  Si no coincide, se descarta:
// el texto es siempre el que el modelo habría escrito.
//
// Funciona con cualquier modelo porque guarda texto, no tokens: cada modelo lo trocea con su propio tokenizador.  Es la
// misma idea que la tabla Engram de Qwen4 o DeepSeek V4.1 (n-gramas → filas que se leen del SSD sin cargarlas), pero
// con lo tuyo y para el borrador.  Todo se queda en tu equipo; «cece engram borrar» lo vacía y «cece config engram no»
// lo apaga.
#pragma once

#include "util.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

namespace cece {

class Engram {
  public:
    static constexpr char kSep = '\x1e';                // separa lo aprendido (un mensaje, un archivo…)
    static constexpr int kN = 3;
    static constexpr size_t kLargos[kN] = {64, 32, 12};  // bytes de contexto de cada clave: la más larga primero
    static constexpr size_t kTopeArchivo = 1u << 20;    // de cada archivo, como mucho 1 MB
    static constexpr size_t kMinContinuacion = 4;

    struct Estado {
        uint64_t bytes = 0, tope = 0, entradas = 0, claves = 0;
        uint64_t busquedas = 0, encontradas = 0;  // (de esta sesión) veces que se miró y que tenía continuación
        uint64_t propuestos = 0, aceptados = 0;  // (de esta sesión, con llama.cpp) tokens propuestos y aceptados
        std::string carpeta;
    };

    static Engram & global() {
        static Engram e;
        return e;
    }

    void activar(bool si) { activo_ = si; }
    bool activo() const { return activo_.load(); }
    // Para las pruebas: otra carpeta (CECE_ENGRAM_DIR) o un tope más pequeño (CECE_ENGRAM_TOPE_MB).
    fs::path carpeta() const {
        const std::string e = entorno("CECE_ENGRAM_DIR");
        return e.empty() ? carpeta_datos() / "engram" : ruta(e);
    }

    // Aprende un texto (se guarda al final del diccionario, en el disco).  Lo repetido (el mismo texto entero) se salta.
    // `minimo`: más corto que esto no merece la pena (un «sí»).
    bool aprender(std::string texto, size_t minimo = 24) {
        if (!activo_) return false;
        for (char & c : texto)
            if (c == kSep || c == '\0') c = ' ';
        if (texto.size() > kTopeArchivo) texto.resize(kTopeArchivo);
        if (texto.size() < minimo || parece_binario(texto)) return false;
        std::lock_guard<std::mutex> lk(mu_);
        cargar_();
        const uint64_t h = fnv(texto.data(), texto.size());
        if (!vistos_.insert(h).second) return false;
        const size_t desde = corpus_.size();
        corpus_ += texto;
        corpus_.push_back(kSep);
        ++entradas_;
        // Al disco: el texto y la huella (para no volver a aprenderlo en otra sesión).
        std::error_code ec;
        fs::create_directories(carpeta(), ec);
        if (FILE * f = abrir_archivo(carpeta() / "corpus.txt", "ab")) {
            std::fwrite(corpus_.data() + desde, 1, corpus_.size() - desde, f);
            std::fclose(f);
        }
        if (FILE * f = abrir_archivo(carpeta() / "vistos.bin", "ab")) {
            std::fwrite(&h, sizeof h, 1, f);
            std::fclose(f);
        }
        if (corpus_.size() > tope_()) compactar_();
        else if (corpus_.size() > base_tabla_ * 2) indexar_();
        else indexar_desde_(desde);
        return true;
    }

    // Un archivo de texto (código, documentos): si parece binario, nada.
    bool aprender_archivo(const fs::path & p) {
        std::error_code ec;
        if (!fs::is_regular_file(p, ec)) return false;
        const auto n = fs::file_size(p, ec);
        if (ec || n == 0 || n > 8 * kTopeArchivo) return false;
        std::string t;
        if (!leer_archivo(p, t)) return false;
        return aprender(t, 64);
    }

    // Lo que vino detrás de lo último de `contexto` la última vez (hasta `max` bytes), o "".
    std::string continuar(const std::string & contexto, size_t max = 96) {
        if (!activo_ || contexto.size() < kLargos[kN - 1]) return "";
        std::lock_guard<std::mutex> lk(mu_);
        cargar_();
        if (corpus_.empty()) return "";
        ++busquedas_;
        std::string r = continuar_(contexto, max);
        if (!r.empty()) ++encontradas_;
        return r;
    }

  private:
    std::string continuar_(const std::string & contexto, size_t max) const {
        // 1) Lo escrito acaba donde acaba una clave del diccionario.
        for (int k = 0; k < kN; ++k) {
            const size_t L = kLargos[k];
            if (contexto.size() < L) continue;
            const size_t p = buscar_(k, contexto.data() + contexto.size() - L);
            if (!p) continue;
            std::string t = tramo_(p, max);
            if (!t.empty()) return t;
        }
        // 2) Acaba a mitad de palabra («funcion_car»): se busca hasta el último corte y lo que sigue debe empezar igual.
        size_t b = contexto.size() - 1;
        while (b > 0 && !(corte(contexto, b) && !(clase((unsigned char) contexto[b - 1]) == 1 && clase((unsigned char) contexto[b]) == 0))) --b;
        const size_t resto = contexto.size() - b;
        if (b == 0 || resto == 0 || resto > 24) return "";
        for (int k = 0; k < kN; ++k) {
            const size_t L = kLargos[k];
            if (b < L) continue;
            const size_t p = buscar_(k, contexto.data() + b - L);
            if (p && p + resto <= corpus_.size() && std::memcmp(corpus_.data() + p, contexto.data() + b, resto) == 0) {
                std::string t = tramo_(p + resto, max);
                if (!t.empty()) return t;
            }
        }
        return "";
    }

  public:
    // Lo más reciente (los últimos textos aprendidos, en orden), hasta `max` bytes: para los motores que llevan su
    // propio borrador a partir de un corpus (ik_llama.cpp).
    std::vector<std::string> recientes(size_t max) {
        std::vector<std::string> r;
        if (!activo_) return r;
        std::lock_guard<std::mutex> lk(mu_);
        cargar_();
        size_t f = corpus_.size(), total = 0;
        while (f > 0 && total < max) {
            const size_t fin = corpus_[f - 1] == kSep ? f - 1 : f;
            const size_t ini = corpus_.rfind(kSep, fin == 0 ? 0 : fin - 1);
            const size_t a = ini == std::string::npos ? 0 : ini + 1;
            if (fin > a) {
                std::string t = corpus_.substr(a, fin - a);
                if (total + t.size() > max) t.erase(0, t.size() - (max - total));  // (el final, que es lo último)
                total += t.size();
                r.push_back(std::move(t));
            }
            f = a;
        }
        std::reverse(r.begin(), r.end());
        return r;
    }

    void anotar(int propuestos, int aceptados) {
        propuestos_ += (uint64_t) std::max(0, propuestos);
        aceptados_ += (uint64_t) std::max(0, aceptados);
    }

    Estado estado() {
        std::lock_guard<std::mutex> lk(mu_);
        cargar_();
        Estado e;
        e.bytes = corpus_.size();
        e.tope = tope_();
        e.entradas = entradas_;
        for (const auto & t : tabla_) for (uint32_t x : t) e.claves += x != 0;
        e.busquedas = busquedas_;
        e.encontradas = encontradas_;
        e.propuestos = propuestos_;
        e.aceptados = aceptados_;
        e.carpeta = ruta_txt(carpeta());
        return e;
    }

    void borrar() {
        std::lock_guard<std::mutex> lk(mu_);
        std::error_code ec;
        fs::remove(carpeta() / "corpus.txt", ec);
        fs::remove(carpeta() / "vistos.bin", ec);
        corpus_.clear();
        vistos_.clear();
        entradas_ = 0;
        for (auto & t : tabla_) t.clear();
        base_tabla_ = 0;
        cargado_ = true;
    }

    // Para que la primera respuesta no espere a leerlo: se carga en otro hilo al cargar un modelo.
    void precargar() {
        if (!activo_ || precargando_.exchange(true)) return;
        std::thread([this] {
            std::lock_guard<std::mutex> lk(mu_);
            cargar_();
        }).detach();
    }

    // ¿Hay un corte entre t[i-1] y t[i]?  (cambio de letra a espacio, a signo, a salto de línea…)
    static int clase(unsigned char c) {
        if (std::isalnum(c) || c == '_' || c >= 0x80) return 0;
        if (c == ' ' || c == '\t') return 1;
        if (c == '\n' || c == '\r') return 2;
        return 3;  // signos: cada uno, un corte
    }
    static bool corte(const std::string & t, size_t i) {
        if (i == 0 || i >= t.size()) return true;
        const int a = clase((unsigned char) t[i - 1]), b = clase((unsigned char) t[i]);
        return a != b || a == 3;
    }

    static bool parece_binario(const std::string & t) {
        const size_t n = std::min<size_t>(t.size(), 8192);
        size_t raros = 0;
        for (size_t i = 0; i < n; ++i) {
            const unsigned char c = (unsigned char) t[i];
            if (c == 0 || c < 9 || (c > 13 && c < 32 && c != 27)) ++raros;
        }
        return raros * 100 > n;
    }

  private:
    static uint64_t fnv(const char * p, size_t n) {
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < n; ++i) { h ^= (unsigned char) p[i]; h *= 1099511628211ull; }
        return h;
    }
    static FILE * abrir_archivo(const fs::path & p, const char * modo) {
#if defined(_WIN32)
        const std::wstring m(modo, modo + std::strlen(modo));
        return _wfopen(p.wstring().c_str(), m.c_str());
#else
        return std::fopen(p.c_str(), modo);
#endif
    }

    size_t tope_() const {
        const std::string t = entorno("CECE_ENGRAM_TOPE_MB");
        const size_t mb = t.empty() ? 16 : (size_t) std::max(1, std::atoi(t.c_str()));
        return mb * 1000000;
    }

    void cargar_() {
        if (cargado_) return;
        cargado_ = true;
        corpus_.clear();
        leer_archivo(carpeta() / "corpus.txt", corpus_);
        if (corpus_.size() > tope_()) corpus_.erase(0, corpus_.size() - tope_());
        entradas_ = (uint64_t) std::count(corpus_.begin(), corpus_.end(), kSep);
        std::string v;
        leer_archivo(carpeta() / "vistos.bin", v);
        for (size_t i = 0; i + 8 <= v.size(); i += 8) {
            uint64_t h;
            std::memcpy(&h, v.data() + i, 8);
            vistos_.insert(h);
        }
        indexar_();
    }

    // Tabla de cada largo: posición+1 de lo que viene tras la clave (0: vacía).  Directa: lo nuevo pisa lo viejo, que
    // es lo que interesa (lo último que escribiste).  Se comprueba siempre contra el texto (sin falsos aciertos).
    void indexar_() {
        // Huecos: unos 2 por cada 3 bytes (hay una clave cada 3-5 bytes), como mucho 4 M por largo (16 MB cada tabla).
        base_tabla_ = std::max<size_t>(corpus_.size(), 1u << 16);
        size_t n = 1u << 16;
        while (n < base_tabla_ * 2 / 3 && n < (1u << 22)) n <<= 1;
        for (auto & t : tabla_) t.assign(n, 0);
        indexar_desde_(0);
    }
    void indexar_desde_(size_t desde) {
        if (tabla_[0].empty()) return;
        size_t ult_sep = 0;  // posición+1 del último separador (las claves no lo cruzan)
        for (size_t i = desde; i-- > 0 && desde - i <= kLargos[0];)
            if (corpus_[i] == kSep) { ult_sep = i + 1; break; }
        size_t prox_sep = corpus_.find(kSep, desde);
        for (size_t p = desde; p < corpus_.size(); ++p) {
            if (corpus_[p] == kSep) {
                ult_sep = p + 1;
                prox_sep = corpus_.find(kSep, p + 1);
                continue;
            }
            if (p == 0 || (!cada_byte_ && !fin_de_algo(p))) continue;
            // (casi al final de lo aprendido no hay nada que proponer: no pisa una clave igual de antes que sí lo tiene)
            if (prox_sep != std::string::npos && prox_sep - p < 16) continue;
            for (int k = 0; k < kN; ++k) {
                const size_t L = kLargos[k];
                if (p < L || p - L < ult_sep) continue;
                tabla_[k][hueco_(k, corpus_.data() + p - L)] = (uint32_t) (p + 1);
            }
        }
    }
    // Donde puede acabar lo escrito: tras una palabra o un signo (los tokens suelen llevar el espacio delante, así que
    // lo escrito casi nunca acaba en un espacio justo antes de una palabra: esas posiciones no se guardan).
    bool fin_de_algo(size_t p) const {
        if (!corte(corpus_, p)) return false;
        return !(clase((unsigned char) corpus_[p - 1]) == 1 && clase((unsigned char) corpus_[p]) == 0);
    }
    size_t hueco_(int k, const char * clave) const {
        const uint64_t h = fnv(clave, kLargos[k]);
        return (size_t) ((h ^ (h >> 29)) & (tabla_[k].size() - 1));
    }
    size_t buscar_(int k, const char * clave) const {
        if (tabla_[k].empty()) return 0;
        const uint32_t x = tabla_[k][hueco_(k, clave)];
        if (x == 0) return 0;
        const size_t p = x - 1, L = kLargos[k];
        if (p < L || p > corpus_.size() || std::memcmp(corpus_.data() + p - L, clave, L) != 0) return 0;
        return p;
    }
    // Desde `p`: hasta el separador o `max` bytes, cortado en el último corte (sin media palabra al final).
    std::string tramo_(size_t p, size_t max) const {
        size_t f = p;
        while (f < corpus_.size() && f - p < max && corpus_[f] != kSep) ++f;
        if (f < corpus_.size() && corpus_[f] != kSep) {
            size_t c = f;
            while (c > p && !corte(corpus_, c)) --c;
            if (c - p >= kMinContinuacion) f = c;
        }
        return f - p >= kMinContinuacion ? corpus_.substr(p, f - p) : std::string();
    }
    // Pasado el tope: se queda con los 3/4 más nuevos (desde un separador) y se reescribe.
    void compactar_() {
        size_t desde = corpus_.size() - tope_() * 3 / 4;
        const size_t s = corpus_.find(kSep, desde);
        desde = s == std::string::npos ? desde : s + 1;
        corpus_.erase(0, desde);
        entradas_ = (uint64_t) std::count(corpus_.begin(), corpus_.end(), kSep);
        std::error_code ec;
        const fs::path f = carpeta() / "corpus.txt", tmp = carpeta() / "corpus.txt.tmp";
        if (FILE * o = abrir_archivo(tmp, "wb")) {
            std::fwrite(corpus_.data(), 1, corpus_.size(), o);
            std::fclose(o);
            fs::rename(tmp, f, ec);
        }
        indexar_();
    }

    std::mutex mu_;
    std::atomic<bool> activo_{true}, precargando_{false};
    std::atomic<uint64_t> propuestos_{0}, aceptados_{0};
    uint64_t busquedas_ = 0, encontradas_ = 0;
    bool cargado_ = false;
    const bool cada_byte_ = !entorno("CECE_ENGRAM_CADA_BYTE").empty();  // (pruebas: claves en cada byte, no solo en los cortes)
    std::string corpus_;
    std::unordered_set<uint64_t> vistos_;
    uint64_t entradas_ = 0;
    size_t base_tabla_ = 0;
    std::vector<uint32_t> tabla_[kN];
};

// 📖 El borrador para un motor de tokens: el texto de los últimos tokens (con `pieza`), lo que el diccionario dice que
// viene detrás y eso troceado con el tokenizador del modelo (`tokenizar`).  El último token se quita (puede ir a medias).
template <class Pieza, class Tokenizar>
std::vector<int32_t> engram_borrador(const std::vector<int32_t> & hist, int32_t siguiente, int max, Pieza && pieza, Tokenizar && tokenizar) {
    std::vector<int32_t> d;
    Engram & en = Engram::global();
    if (max <= 0 || !en.activo()) return d;
    std::string ctx = siguiente >= 0 ? pieza(siguiente) : std::string();
    for (size_t i = hist.size(); i-- > 0 && ctx.size() < 96 && hist.size() - i <= 64;) {
        if (hist[i] < 0) break;  // (una imagen u otra cosa que no es texto: el contexto acaba ahí)
        ctx = pieza(hist[i]) + ctx;
    }
    if (ctx.size() < Engram::kLargos[Engram::kN - 1]) return d;
    const std::string cont = en.continuar(ctx, 96);
    if (cont.empty()) return d;
    d = tokenizar(cont);
    if (d.size() > 1) d.pop_back();
    if ((int) d.size() > max) d.resize((size_t) max);
    return d;
}

}  // namespace cece
