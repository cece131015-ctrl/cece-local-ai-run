// borrador.hpp - ⚡ DFlash-2: el adivinador que viene entrenado para cada modelo.
//
// Un borrador DFlash lee lo que «piensa» el modelo grande en varias de sus capas y propone de golpe los tokens que siguen; el
// modelo los comprueba todos en una sola pasada, así que el texto es el mismo y solo cambia la velocidad.  Por eso cada
// borrador sirve únicamente para el modelo con el que se entrenó: el de Muse Glimmer 1.5 no vale para Qwen4, pero Qwen4 tiene
// el suyo.  Aquí se busca el de cada modelo (en su repo o en uno aparte), se baja una sola vez y se mira en su cabecera que
// encaje de verdad (mismo ancho y capas que existen) antes de usarlo.  Lo usan ik_llama.cpp y Magnitude.
#pragma once

#include "catalogo.hpp"
#include "gguf_info.hpp"

#include <ctime>

namespace cece {
namespace borrador {

struct Cabecera {
    bool ok = false, v2 = false, vocab = false;  // vocab: trae su vocabulario (sin él, ik_llama.cpp no lo abre)
    std::string arch, toma;  // toma: de dónde lee cada capa («attn_input», «output» o vacío si no lo dice)
    int ancho = 0, capa_max = 0, bloque = 0;
};

inline Cabecera leer(const fs::path & f) {
    Cabecera c;
    gguf_init_params ip{};
    ip.no_alloc = true;
    ip.ctx = nullptr;
    gguf_context * g = gguf_init_from_file(ruta_txt(f).c_str(), ip);
    if (g == nullptr) return c;
    c.arch = gguf_texto(g, "general.architecture");
    c.v2 = c.arch == "dflash2" || gguf_find_key(g, (c.arch + ".selector_rank").c_str()) >= 0;
    c.ancho = (int) gguf_entero(g, c.arch + ".target_hidden_size", gguf_entero(g, c.arch + ".embedding_length"));
    c.bloque = (int) gguf_entero(g, c.arch + ".block_size");
    c.toma = gguf_texto(g, c.arch + ".target_tap");
    c.vocab = gguf_find_key(g, "tokenizer.ggml.tokens") >= 0 && gguf_find_key(g, "tokenizer.ggml.model") >= 0;
    if (const int64_t id = gguf_find_key(g, (c.arch + ".target_layers").c_str()); id >= 0 && gguf_get_kv_type(g, id) == GGUF_TYPE_ARRAY) {
        const auto t = gguf_get_arr_type(g, id);
        const void * d = gguf_get_arr_data(g, id);
        for (size_t i = 0; i < gguf_get_arr_n(g, id); ++i) {
            const int64_t v = t == GGUF_TYPE_UINT32 ? (int64_t) ((const uint32_t *) d)[i] : t == GGUF_TYPE_INT32 ? ((const int32_t *) d)[i] : 0;
            if (v < 1000) c.capa_max = std::max(c.capa_max, (int) v);  // (1000: la norma final, no es una capa)
        }
    }
    gguf_free(g);
    c.ok = contiene(c.arch, "dflash") && c.ancho > 0 && c.capa_max > 0;
    return c;
}

// ¿Es el borrador de este modelo?
inline bool encaja(const InfoModelo & m, const Cabecera & c, std::string * pq = nullptr) {
    std::string por;
    if (!c.ok) por = "it isn't a DFlash drafter";
    else if (m.ancho > 0 && c.ancho != m.ancho) por = fmt("it's for a model of width %d and this one is %d", c.ancho, m.ancho);
    else if (m.capas > 0 && c.capa_max > m.capas - m.capas_mtp) por = fmt("it reads layer %d and this model has %d", c.capa_max, m.capas - m.capas_mtp);
    if (pq) *pq = por;
    return por.empty();
}

// 📖 Algunos se publican sin vocabulario (es el del modelo grande): se le copia de él, en el mismo archivo.  Los pesos no se tocan:
// solo se reescribe la cabecera.  true: ya lo tiene.
inline bool completar(const InfoModelo & m, const fs::path & f, std::string & err) {
    if (leer(f).vocab) return true;
    gguf_init_params solo{};
    solo.no_alloc = true;
    ggml_context * tensores = nullptr;
    gguf_init_params con = solo;
    con.ctx = &tensores;
    gguf_context * g = gguf_init_from_file(ruta_txt(f).c_str(), con), * t = gguf_init_from_file(ruta_txt(m.archivos.at(0)).c_str(), solo);
    gguf_context * n = gguf_init_empty();
    fs::path nuevo = f;
    nuevo += ".nuevo";
    bool bien = g != nullptr && t != nullptr && tensores != nullptr;
    if (bien) {
        gguf_set_kv(n, t);
        std::vector<std::string> fuera;
        for (int64_t i = 0; i < gguf_get_n_kv(n); ++i)
            if (const std::string k = gguf_get_key(n, i); !empieza(k, "tokenizer.") || k == "tokenizer.chat_template") fuera.push_back(k);
        for (const auto & k : fuera) gguf_remove_key(n, k.c_str());
        gguf_set_kv(n, g);  // (lo suyo manda)
        // Los tensores, en el orden en que están en el archivo: así sus datos se copian tal cual.
        std::vector<int64_t> orden((size_t) gguf_get_n_tensors(g));
        for (size_t i = 0; i < orden.size(); ++i) orden[i] = (int64_t) i;
        std::sort(orden.begin(), orden.end(), [&](int64_t a, int64_t b) { return gguf_get_tensor_offset(g, a) < gguf_get_tensor_offset(g, b); });
        for (const int64_t i : orden) gguf_add_tensor(n, ggml_get_tensor(tensores, gguf_get_tensor_name(g, i)));
        for (size_t k = 0; bien && k < orden.size(); ++k) bien = gguf_get_tensor_offset(n, (int64_t) k) == gguf_get_tensor_offset(g, orden[k]);
        bien = bien && gguf_get_n_tensors(n) > 0 && gguf_find_key(n, "tokenizer.ggml.tokens") >= 0;
    }
    std::error_code ec;
    if (bien) {
        std::vector<char> cabeza(gguf_get_meta_size(n));
        gguf_get_meta_data(n, cabeza.data());
        std::ifstream de(f, std::ios::binary);
        std::ofstream a(nuevo, std::ios::binary | std::ios::trunc);
        a.write(cabeza.data(), (std::streamsize) cabeza.size());
        de.seekg((std::streamoff) gguf_get_data_offset(g));
        std::vector<char> b(4 << 20);
        while (de && a) {
            de.read(b.data(), (std::streamsize) b.size());
            a.write(b.data(), de.gcount());
        }
        bien = de.eof() && (bool) a;
        a.close();
        bien = bien && (bool) a;
    }
    if (g) gguf_free(g);
    if (t) gguf_free(t);
    gguf_free(n);
    if (tensores) ggml_free(tensores);
    if (bien) bien = encaja(m, leer(nuevo)) && leer(nuevo).vocab;
    if (bien) { fs::rename(nuevo, f, ec); bien = !ec; }
    if (!bien) {
        fs::remove(nuevo, ec);
        err = "it comes without its vocabulary and it couldn't be added";
    }
    return bien;
}

// Lo que se sabe del borrador de cada modelo: cuándo se buscó y si aquí iba más lento con él.
inline fs::path nota(const InfoModelo & m) { return carpeta_datos() / "perfiles" / ruta(ruta_txt(m.archivos.at(0).stem()) + ".dflash.json"); }
inline json leer_nota(const InfoModelo & m) {
    std::string t;
    if (leer_archivo(nota(m), t)) try {
        json j = json::parse(t);
        if (j.is_object()) return j;
    } catch (const std::exception &) {}
    return json::object();
}
inline void apuntar(const InfoModelo & m, const char * clave, const json & v) {
    json j = leer_nota(m);
    j[clave] = v;
    std::error_code ec;
    fs::create_directories(nota(m).parent_path(), ec);
    (void) escribir_archivo(nota(m), j.dump(2));
}

// El que ya está en la carpeta del modelo y le sirve (un DFlash-2 antes que un DFlash).
inline fs::path instalado(const InfoModelo & m) {
    if (m.archivos.empty()) return {};
    std::error_code ec;
    const fs::path dir = m.archivos[0].parent_path().empty() ? fs::path(".") : m.archivos[0].parent_path();
    fs::path mejor;
    for (const auto & f : fs::directory_iterator(dir, ec)) {
        const std::string n = minus(ruta_txt(f.path().filename()));
        if (!termina(n, ".gguf") || !contiene(n, "dflash")) continue;
        const Cabecera c = leer(f.path());
        if (encaja(m, c) && (mejor.empty() || c.v2)) mejor = f.path();
    }
    return mejor;
}

// El archivo que conviene de un repo: Q4_K_M (pesa la mitad que Q8 y acierta igual); si no, el siguiente.  0-size: ninguno.
inline ArchivoRepo elegir(const std::vector<ArchivoRepo> & todos, bool repo_dedicado, uint64_t max_bytes) {
    static const std::vector<std::string> orden = {"Q4_K_M", "Q4_K_S", "Q4_K", "Q5_K_M", "Q5_K_S", "Q6_K", "Q8_0", "Q4_K_L", "Q5_K_L", "Q4_0", "IQ4_XS", "IQ4_NL", "BF16", "F16"};
    ArchivoRepo mejor;
    int mejor_p = 1 << 30;
    for (const auto & f : todos) {
        const std::string n = minus(f.ruta), b = n.substr(n.rfind('/') == std::string::npos ? 0 : n.rfind('/') + 1);
        if (!termina(b, ".gguf") || contiene(b, "mmproj") || contiene(b, "imatrix") || contiene(b, "-of-")) continue;
        if (!contiene(b, "dflash") && !repo_dedicado) continue;
        if (max_bytes > 0 && f.bytes > max_bytes) continue;
        std::string q = etiqueta_cuant(f.ruta);
        if (empieza(q, "UD-")) q = q.substr(3);
        const auto it = std::find(orden.begin(), orden.end(), q);
        const int p = (int) (it - orden.begin()) * 2 + (q.empty() ? 1 : 0) + (contiene(b, "dflash2") || contiene(b, "dflash-2") ? 0 : 1);
        if (it == orden.end() && !q.empty()) continue;  // (NVFP4 y otros que no leen los dos motores)
        if (p < mejor_p) { mejor_p = p; mejor = f; }
    }
    return mejor;
}

// Los nombres con los que se conoce el modelo (el suyo, el del modelo base, el del repo…), sin adornos.
inline std::vector<std::string> nombres(const InfoModelo & m, const std::string & repo, const std::string & otro) {
    std::vector<std::string> r;
    const auto poner = [&](std::string s) {
        s = s.substr(s.rfind('/') == std::string::npos ? 0 : s.rfind('/') + 1);
        for (const char * fin : {"-gguf", "_gguf", ".gguf"})
            if (termina(minus(s), fin)) s = s.substr(0, s.size() - std::string(fin).size());
        const std::string n = normalizar(s);
        if (n.size() < 5) return;
        for (const auto & x : r) if (normalizar(x) == n) return;
        r.push_back(s);
    };
    poner(m.base);
    poner(repo);
    poner(otro);
    poner(m.nombre);
    return r;
}

// Un repo que se llama justo «<modelo> DFlash…»: con cualquier otra palabra es el borrador de una variante y no sirve.
inline bool es_su_repo(const std::string & id, const std::vector<std::string> & de) {
    const std::string n = normalizar(id.substr(id.rfind('/') == std::string::npos ? 0 : id.rfind('/') + 1));
    if (!contiene(n, "dflash")) return false;
    for (const auto & x : de) {
        const std::string b = normalizar(x);
        const size_t p = n.find(b);
        if (p == std::string::npos) continue;
        std::string resto = n.substr(0, p) + "|" + n.substr(p + b.size());
        for (const char * k : {"dflash2", "dflash", "gguf", "drafter", "draft", "b16", "b8", "qwen", "|"})
            for (size_t q; (q = resto.find(k)) != std::string::npos;) resto.erase(q, std::string(k).size());
        if (resto.empty()) return true;
    }
    return false;
}

struct Pedido {
    std::string repo, otro_nombre;                // el repo del modelo y cómo se llama en el catálogo
    const std::vector<ArchivoRepo> * todos = nullptr;  // los archivos de ese repo, si ya se saben
    uint64_t max_bytes = 3ull << 30;
    bool insistir = true;                         // false: si falla la red, se deja para otro día
    std::function<void(const std::string &)> contar;
};

// Busca y baja el borrador del modelo a su carpeta.  Devuelve dónde quedó, o vacío (y por qué, en `err`).
inline fs::path conseguir(const InfoModelo & m, const Pedido & p, std::string & err) {
    const fs::path dir = m.archivos.at(0).parent_path().empty() ? fs::path(".") : m.archivos[0].parent_path();
    const PocaPaciencia prisa(!p.insistir);
    const auto bajar = [&](const std::string & repo, const ArchivoRepo & f) -> fs::path {
        std::string base = f.ruta.substr(f.ruta.rfind('/') == std::string::npos ? 0 : f.ruta.rfind('/') + 1);
        if (!contiene(minus(base), "dflash")) base = "dflash-" + base;
        const uint64_t libre = disco_libre(dir);
        if (libre > 0 && libre < f.bytes + (1ull << 30)) { err = "there's no room on the disk for its drafter (" + gb(f.bytes) + ")"; return {}; }
        const std::string que = "⚡ Downloading its DFlash drafter (" + gb(f.bytes) + ", only once): it makes it write faster";
        if (p.contar) p.contar(que);
        std::printf("⬇️  %s %s(%s: guesses the next words, only once)%s\n", base.c_str(), TENUE, repo.c_str(), RESET);
        std::fflush(stdout);
        const fs::path destino = dir / ruta(base);
        if (!descargar(repo, f.ruta, destino, f.bytes, err)) return {};
        std::string pq;
        if (encaja(m, leer(destino), &pq)) {
            std::string nada;
            (void) completar(m, destino, nada);
            return destino;
        }
        err = base + " doesn't fit this model (" + pq + ")";
        std::error_code ec;
        fs::remove(destino, ec);
        return {};
    };
    // 1. En su propio repo (unsloth y Meta lo ponen junto al modelo).
    std::vector<ArchivoRepo> suyos;
    if (p.todos) suyos = *p.todos;
    else if (!p.repo.empty() && !hf_archivos(p.repo, suyos, err) && g_parar.load()) return {};
    if (const ArchivoRepo f = elegir(suyos, false, p.max_bytes); !f.ruta.empty())
        if (const fs::path r = bajar(p.repo, f); !r.empty()) return r;
    // 2. En un repo aparte: «<modelo> DFlash2», y si no, «<modelo> DFlash».
    const std::vector<std::string> de = nombres(m, p.repo, p.otro_nombre);
    int probados = 0;
    std::set<std::string> vistos;
    for (const char * cola : {" DFlash2", " DFlash"})
        for (const auto & n : de) {
            if (g_parar.load() || probados >= 3) break;
            std::string e2;
            for (const auto & r : hf_buscar(n + cola, e2, 20)) {
                if (g_parar.load() || probados >= 3) break;
                if (!es_su_repo(r.id, de) || !vistos.insert(r.id).second) continue;
                std::vector<ArchivoRepo> fs_;
                if (!hf_archivos(r.id, fs_, e2)) continue;
                const ArchivoRepo f = elegir(fs_, true, p.max_bytes);
                if (f.ruta.empty()) continue;
                ++probados;
                if (const fs::path x = bajar(r.id, f); !x.empty()) return x;
            }
            if (!e2.empty()) err = e2;
        }
    if (err.empty()) err = "nobody has published a DFlash drafter for this model yet";
    return {};
}

}  // namespace borrador
}  // namespace cece
