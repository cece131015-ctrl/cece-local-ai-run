// gguf_info.hpp - "lee el archivo y entiende qué necesita": arquitectura, tamaño, expertos, contexto, tablas
// que pueden quedarse en el SSD... sin cargar los pesos.
#pragma once

#include "util.hpp"

#include "gguf.h"
#include "llama.h"

#include <map>

namespace cece {

struct InfoModelo {
    bool ok = false;
    std::string error;
    std::vector<fs::path> archivos;  // todas las partes (split)
    std::string arch = "?", nombre, etiqueta_tamano, tipo_principal;
    bool tiene_plantilla = false;
    uint64_t bytes_total = 0, bytes_expertos = 0, bytes_tablas = 0;  // tablas = n-grama/Engram (lectura perezosa)
    double params_total = 0, params_expertos = 0;
    int capas = 0, expertos = 0, expertos_usados = 0;
    uint64_t contexto_entrenado = 0;

    bool es_moe() const { return expertos > 1 && bytes_expertos > 0; }
    uint64_t bytes_densos() const { return bytes_total - bytes_expertos - bytes_tablas; }
    double params_activos() const {
        if (!es_moe()) return params_total;
        return params_total - params_expertos * (1.0 - (double) expertos_usados / expertos);
    }
    // Bytes que se leen por token: lo denso entero + la parte de los expertos que se usa.
    uint64_t bytes_activos() const {
        if (!es_moe()) return bytes_total - bytes_tablas;
        return bytes_densos() + (uint64_t) ((double) bytes_expertos * expertos_usados / expertos);
    }
};

inline bool es_tensor_experto(const std::string & n) {
    return contiene(n, "_exps.") || contiene(n, "_chexps.") || termina(n, "_exps") || termina(n, "_chexps");
}
inline bool es_tensor_tabla(const std::string & n) { return contiene(n, "per_layer_token_embd"); }

inline int64_t gguf_entero(const gguf_context * g, const std::string & clave, int64_t def = 0) {
    const int64_t id = gguf_find_key(g, clave.c_str());
    if (id < 0) return def;
    switch (gguf_get_kv_type(g, id)) {
        case GGUF_TYPE_UINT8: return gguf_get_val_u8(g, id);
        case GGUF_TYPE_INT8: return gguf_get_val_i8(g, id);
        case GGUF_TYPE_UINT16: return gguf_get_val_u16(g, id);
        case GGUF_TYPE_INT16: return gguf_get_val_i16(g, id);
        case GGUF_TYPE_UINT32: return gguf_get_val_u32(g, id);
        case GGUF_TYPE_INT32: return gguf_get_val_i32(g, id);
        case GGUF_TYPE_UINT64: return (int64_t) gguf_get_val_u64(g, id);
        case GGUF_TYPE_INT64: return gguf_get_val_i64(g, id);
        case GGUF_TYPE_ARRAY: {  // por capa: nos quedamos con el máximo
            const size_t n = gguf_get_arr_n(g, id);
            const auto t = gguf_get_arr_type(g, id);
            const void * d = gguf_get_arr_data(g, id);
            int64_t m = def;
            for (size_t i = 0; i < n; ++i) {
                int64_t v = def;
                if (t == GGUF_TYPE_UINT32) v = ((const uint32_t *) d)[i];
                else if (t == GGUF_TYPE_INT32) v = ((const int32_t *) d)[i];
                else continue;
                m = i == 0 ? v : std::max(m, v);
            }
            return m;
        }
        default: return def;
    }
}

inline std::string gguf_texto(const gguf_context * g, const std::string & clave) {
    const int64_t id = gguf_find_key(g, clave.c_str());
    if (id < 0 || gguf_get_kv_type(g, id) != GGUF_TYPE_STRING) return {};
    return gguf_get_val_str(g, id);
}

inline InfoModelo leer_gguf(const fs::path & primero) {
    InfoModelo m;
    std::map<std::string, uint64_t> por_tipo;
    gguf_init_params ip{};
    ip.no_alloc = true;
    ip.ctx = nullptr;
    gguf_context * g0 = gguf_init_from_file(ruta_txt(primero).c_str(), ip);
    if (g0 == nullptr) {
        m.error = "no es un GGUF válido o no se puede abrir";
        return m;
    }
    const int partes = (int) std::max<int64_t>(1, gguf_entero(g0, "split.count", 1));
    m.arch = gguf_texto(g0, "general.architecture");
    m.nombre = gguf_texto(g0, "general.name");
    m.etiqueta_tamano = gguf_texto(g0, "general.size_label");
    m.tiene_plantilla = gguf_find_key(g0, "tokenizer.chat_template") >= 0;
    m.capas = (int) gguf_entero(g0, m.arch + ".block_count");
    m.expertos = (int) gguf_entero(g0, m.arch + ".expert_count");
    m.expertos_usados = (int) gguf_entero(g0, m.arch + ".expert_used_count");
    m.contexto_entrenado = (uint64_t) gguf_entero(g0, m.arch + ".context_length");

    // Las partes se llaman <prefijo>-0000N-of-0000M.gguf.
    std::vector<fs::path> rutas = {primero};
    if (partes > 1) {
        char prefijo[4096] = {0};
        if (llama_split_prefix(prefijo, sizeof prefijo, ruta_txt(primero).c_str(), 0, partes) > 0) {
            rutas.clear();
            for (int i = 0; i < partes; ++i) {
                char p[4096] = {0};
                llama_split_path(p, sizeof p, prefijo, i, partes);
                rutas.push_back(ruta(p));
            }
        }
    }
    for (size_t k = 0; k < rutas.size(); ++k) {
        gguf_context * g = k == 0 ? g0 : gguf_init_from_file(ruta_txt(rutas[k]).c_str(), ip);
        if (g == nullptr) {
            m.error = "falta la parte " + ruta_txt(rutas[k].filename());
            gguf_free(g0);
            return m;
        }
        m.archivos.push_back(rutas[k]);
        for (int64_t t = 0; t < gguf_get_n_tensors(g); ++t) {
            const std::string n = gguf_get_tensor_name(g, t);
            const uint64_t b = gguf_get_tensor_size(g, t);
            const int64_t * ne = gguf_get_tensor_ne(g, t);
            double elems = 1;
            for (int d = 0; d < GGML_MAX_DIMS; ++d) elems *= (double) ne[d];
            m.bytes_total += b;
            m.params_total += elems;
            if (es_tensor_tabla(n)) m.bytes_tablas += b;
            else if (es_tensor_experto(n)) {
                m.bytes_expertos += b;
                m.params_expertos += elems;
            }
            por_tipo[ggml_type_name(gguf_get_tensor_type(g, t))] += b;
        }
        if (k != 0) gguf_free(g);
    }
    gguf_free(g0);
    uint64_t max = 0;
    for (const auto & [t, b] : por_tipo)
        if (b > max) { max = b; m.tipo_principal = t; }
    m.ok = true;
    return m;
}

// ¿Sabe esta versión de llama.cpp ejecutar la arquitectura?  Carga solo el vocabulario (rápido).
inline bool arquitectura_soportada(const InfoModelo & m, std::string & error) {
    llama_model_params p = llama_model_default_params();
    p.vocab_only = true;
    g_silenciar_llama = true;
    llama_model * mod = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p);
    g_silenciar_llama = false;
    if (mod == nullptr) {
        error = "esta versión del motor (llama.cpp " + std::string(CECE_LLAMA_TAG) + ") no reconoce la arquitectura '" +
                m.arch + "'. Actualiza el motor (instalar.sh / instalar.ps1) o elige otro GGUF.";
        return false;
    }
    llama_model_free(mod);
    return true;
}

}  // namespace cece
