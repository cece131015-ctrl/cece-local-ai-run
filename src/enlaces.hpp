// enlaces.hpp - 🧭 De la página de un modelo en Hugging Face al GGUF que le toca a este equipo.
//
// Lo que se suele pegar es la página del modelo original, que no trae ningún GGUF (son «safetensors», para otros programas),
// o la de una versión para otra cosa (AWQ, MLX…).  Hugging Face sabe qué repos son versiones comprimidas de cuál
// («base_model:quantized:…»): de ahí salen sus GGUF.  Nunca se instala otro modelo que se llame parecido.
#pragma once

#include "catalogo.hpp"
#include "gguf_info.hpp"
#include "hardware.hpp"
#include "util.hpp"

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace cece {

// 📖 Cuánto de un GGUF son tablas (Engram, n-gramas), que se leen del disco y no ocupan memoria.  Se sabe por su cabecera: se
// bajan los primeros megas, no el modelo.  0 si no tiene o no se puede saber.
inline uint64_t tabla_de(const std::string & repo, const Cuant & c) {
    static std::mutex mu;
    static std::map<std::string, uint64_t> sabidas;
    if (c.archivos.empty() || c.archivos.size() > 12) return 0;
    const std::string clave = repo + "|" + c.archivos[0];
    {
        std::lock_guard<std::mutex> l(mu);
        if (const auto it = sabidas.find(clave); it != sabidas.end()) return it->second;
    }
    std::error_code ec;
    const fs::path dir = carpeta_datos() / "tmp" / fmt("cabecera-%llu", (unsigned long long) std::chrono::steady_clock::now().time_since_epoch().count());
    fs::create_directories(dir, ec);
    struct Borrar { fs::path d; ~Borrar() { std::error_code e; fs::remove_all(d, e); } } borrar{dir};
    const auto [r, rama] = partir_rama(repo);
    ggml_log_callback antes = nullptr;
    void * suyo = nullptr;
    ggml_log_get(&antes, &suyo);
    ggml_log_set([](ggml_log_level, const char *, void *) {}, nullptr);  // (una cabecera a medias no es un error)
    struct Volver { ggml_log_callback c; void * d; ~Volver() { ggml_log_set(c, d); } } volver{antes, suyo};
    fs::path primero;
    for (size_t i = 0; i < c.archivos.size(); ++i) {
        const std::string & a = c.archivos[i];
        const fs::path f = dir / ruta(a.substr(a.rfind('/') == std::string::npos ? 0 : a.rfind('/') + 1));
        if (i == 0) primero = f;
        bool entera = false;
        uint64_t hay = 0;
        for (const uint64_t mb : i == 0 ? std::vector<uint64_t>{4, 8, 16, 32, 64} : std::vector<uint64_t>{1, 8}) {
            const fs::path trozo = dir / "trozo";
            auto o = args_curl();
            for (const std::string & x : {std::string("-sS"), std::string("--max-time"), std::string("150"), std::string("--max-filesize"), std::to_string((mb << 20) + 4096), std::string("-r"),
                                          std::to_string(hay) + "-" + std::to_string((mb << 20) - 1), std::string("-o"), ruta_txt(trozo),
                                          hf_base() + "/" + url_codificar(r, true) + "/resolve/" + url_codificar(rama, false) + "/" + url_codificar(a, true)}) o.push_back(x);
            std::string d;
            if (ejecutar(o) != 0 || !leer_archivo(trozo, d) || d.empty()) break;
            {
                std::ofstream s(f, std::ios::binary | std::ios::app);
                s.write(d.data(), (std::streamsize) d.size());
            }
            fs::remove(trozo, ec);
            hay += d.size();
            gguf_init_params ip{};
            ip.no_alloc = true;
            if (gguf_context * g = gguf_init_from_file(ruta_txt(f).c_str(), ip)) { gguf_free(g); entera = true; break; }
            if (hay < (mb << 20)) break;  // (se acabó el archivo)
        }
        if (!entera) return 0;
    }
    const InfoModelo m = leer_gguf(primero);
    const uint64_t t = m.ok ? m.bytes_tablas : 0;
    std::lock_guard<std::mutex> l(mu);
    return sabidas[clave] = t;
}

// La cuantización para este equipo.  Si el modelo no cabe en la memoria con toda su calidad, se mira si parte es tabla: esa
// parte no cuenta, y toca una mejor.
inline const Cuant * elegir_mirando(const std::string & repo, const std::vector<Cuant> & cs, const Equipo & e, uint64_t disco, const std::string & pedida, bool & desde_ssd,
                                    std::string & motivo, uint64_t & tabla) {
    tabla = 0;
    const Cuant * c = elegir_cuant(cs, e, disco, pedida, desde_ssd, motivo);
    if (!c || !pedida.empty()) return c;
    const bool hay_mejor = std::any_of(cs.begin(), cs.end(), [&](const Cuant & x) { return x.bytes > c->bytes && bits_cuant(x.nombre) <= 8.6; });
    if (!hay_mejor || (tabla = tabla_de(repo, *c)) == 0) return c;
    return elegir_cuant(cs, e, disco, pedida, desde_ssd, motivo, tabla);
}

// Los repos con los GGUF de un modelo, el mejor primero: los de su autor, los de quien se dedica a esto y los más bajados.
struct RepoGguf {
    std::string id;
    long long descargas = 0;
    double puntos = 0;
};
inline std::vector<RepoGguf> gguf_de(const std::string & original, std::string & err) {
    const std::string autor = minus(original.substr(0, original.find('/') + 1)), nombre = original.substr(original.find('/') + 1), q = normalizar(nombre);
    std::vector<RepoGguf> r;
    const auto anadir = [&](const json & lista, bool por_nombre) {
        for (const auto & m : lista) {
            RepoGguf x;
            x.id = m.value("id", m.value("modelId", ""));
            if (!contiene(x.id, "/") || m.value("private", false)) continue;
            std::string suyo = normalizar(x.id.substr(x.id.find('/') + 1));
            if (por_nombre) {  // (sin decir de qué modelo es: solo si se llama igual)
                bool de_otro = false;
                if (m.contains("tags") && m["tags"].is_array())
                    for (const auto & t : m["tags"]) if (t.is_string() && empieza(t.get<std::string>(), "base_model:")) de_otro = true;
                if (de_otro || !contiene(suyo, q + "gguf")) continue;
            }
            x.descargas = m.value("downloads", 0LL);
            x.puntos = std::log10(1.0 + (double) x.descargas) + (contiene(suyo, q + "gguf") ? 4 : 0) + (cuantizador_conocido(x.id) ? 3 : 0) + (empieza(minus(x.id), autor) ? 100 : 0);
            r.push_back(x);
        }
    };
    json j;
    const std::string cola = "&filter=gguf&sort=downloads&direction=-1&limit=30";
    if (!hf_json(hf_base() + "/api/models?filter=base_model:quantized:" + url_codificar(original, true) + cola, j, err)) return r;
    if (j.is_array()) anadir(j, false);
    if (r.empty() && hf_json(hf_base() + "/api/models?search=" + url_codificar(nombre, false) + cola, j, err) && j.is_array()) anadir(j, true);
    std::stable_sort(r.begin(), r.end(), [](const auto & a, const auto & b) { return a.puntos > b.puntos; });
    return r;
}

// `repo` (user/repo[@rama]) → el que tiene los GGUF: él mismo o, si es la página del original, el de su versión en GGUF
// (entonces `original` dice cuál era).  false: no hay; `err` dice por qué.  `decir`: lo que se va haciendo.
inline bool a_sus_gguf(std::string & repo, const Equipo & e, uint64_t disco, std::string & original, std::string & err, const std::function<void(const std::string &)> & decir) {
    original.clear();
    std::vector<ArchivoRepo> suyos;
    json ficha;
    if (!hf_archivos(repo, suyos, err, &ficha)) { err = repo + ": " + err; return false; }
    bool con_gguf = false;
    uint64_t pesa = 0;
    for (const auto & f : suyos) {
        const std::string n = minus(f.ruta);
        if (termina(n, ".gguf")) con_gguf = true;
        else if (termina(n, ".safetensors") || termina(n, ".bin")) pesa += f.bytes;
    }
    if (con_gguf) return true;
    std::string id = ficha.value("id", partir_rama(repo).first), de;
    if (ficha.contains("tags") && ficha["tags"].is_array())
        for (const auto & t : ficha["tags"]) {
            const std::string x = t.is_string() ? t.get<std::string>() : "";
            if (empieza(x, "base_model:adapter:")) { err = id + " isn't a whole model: it's an adapter (LoRA) for " + x.substr(19); return false; }
            if (empieza(x, "base_model:quantized:")) de = x.substr(21);
        }
    const std::string del = de.empty() ? id : de;  // (la página de un AWQ o un MLX: los GGUF son del modelo del que sale)
    decir("🧭 " + id + (de.empty() ? " is the original model" : " is a version for other programs, of " + de) + (pesa ? " (" + gb(pesa) + ", not GGUF)" : ", without GGUF") + ": looking for its GGUF version…");
    const std::vector<RepoGguf> cands = gguf_de(del, err);
    std::string primero;
    size_t mirados = 0;
    const auto elegido = [&](const std::string & cual) {
        for (const auto & c : cands)
            if (c.id == cual) decir("   ✓ " + c.id + " (" + (c.puntos >= 100 ? "same author · " : "") + std::to_string(c.descargas) + " downloads)");
        original = id;
        repo = cual;
        err.clear();
        return true;
    };
    for (const auto & c : cands) {
        if (++mirados > 6) break;
        std::vector<ArchivoRepo> fs_;
        std::string e2, motivo;
        if (!hf_archivos(c.id, fs_, e2)) continue;
        const std::vector<Cuant> cs = agrupar_cuant(fs_);
        if (cs.empty()) continue;
        bool ssd = false;
        uint64_t tabla = 0;
        // (el primero manda; se pasa a otro solo si de ese no cabe ninguna en la memoria y del otro sí)
        const Cuant * q = primero.empty() ? elegir_mirando(c.id, cs, e, disco, "", ssd, motivo, tabla) : elegir_cuant(cs, e, disco, "", ssd, motivo);
        if (q && !ssd) return elegido(c.id);
        if (primero.empty()) primero = c.id;
    }
    if (!primero.empty()) return elegido(primero);
    err = cands.empty() && !err.empty() ? del + ": " + err : "nobody has published a GGUF version of " + del + " yet, and Cece can't open the original. Look for a similar one: cece search " + del.substr(del.find('/') + 1);
    return false;
}

}  // namespace cece
