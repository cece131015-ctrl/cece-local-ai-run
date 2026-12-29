// gguf_info.hpp - "lee el archivo y entiende qué necesita": arquitectura, tamaño, expertos, contexto, tablas
// que pueden quedarse en el SSD... sin cargar los pesos.
#pragma once

#include "util.hpp"

#include "common.h"
#include "gguf.h"
#include "llama.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <regex>

namespace cece {

// Hay plantillas que solo admiten algunos niveles de razonamiento y con otro dan un error (Qwen4: xhigh, high, low y off;
// «medium» no).  De menos a más; vacío si no pone límites.
inline std::vector<std::string> esfuerzos_de_plantilla(const std::string & t) {
    std::vector<std::string> v;
    if (!contiene(t, "reasoning_effort") || !contiene(t, "raise_exception")) return v;
    for (const char * e : {"minimal", "low", "medium", "high", "xhigh", "max"})
        if (contiene(t, "'" + std::string(e) + "'") || contiene(t, "\"" + std::string(e) + "\"")) v.push_back(e);
    if (v.size() < 2) v.clear();  // (uno solo suele ser el valor por defecto, no una lista)
    return v;
}
// El nivel pedido o, si la plantilla no lo admite, el más cercano (a igual distancia, el de más: el presupuesto ya limita
// cuánto razona).
inline std::string esfuerzo_admitido(const std::vector<std::string> & admite, const std::string & e) {
    static const std::vector<std::string> kOrden = {"minimal", "low", "medium", "high", "xhigh", "max"};
    if (admite.empty() || std::find(admite.begin(), admite.end(), e) != admite.end()) return e;
    const auto sitio = [&](const std::string & x) { return (int) (std::find(kOrden.begin(), kOrden.end(), x) - kOrden.begin()); };
    std::string mejor = admite.front();
    for (const auto & x : admite)
        if (std::abs(sitio(x) - sitio(e)) <= std::abs(sitio(mejor) - sitio(e))) mejor = x;
    return mejor;
}

struct InfoModelo {
    bool ok = false;
    std::string error;
    std::vector<fs::path> archivos;  // todas las partes (split)
    std::string arch = "?", nombre, etiqueta_tamano, tipo_principal;
    bool tiene_plantilla = false;
    uint64_t bytes_total = 0, bytes_expertos = 0, bytes_tablas = 0;  // tablas = n-grama/Engram (lectura perezosa)
    uint64_t bytes_mtp = 0;     // capas MTP (NextN): solo se cargan si se usa la decodificación especulativa MTP
    double params_total = 0, params_expertos = 0;
    int capas = 0, capas_mtp = 0, expertos = 0, expertos_usados = 0;
    uint64_t contexto_entrenado = 0;
    uint64_t kv_token = 0;      // bytes de memoria K/V por token de contexto, en 16 bits (0: no lleva o no se sabe)
    bool kv_en_8 = false;       // esa memoria se puede guardar en 8 bits (Q8_0: cabezas de 32 en 32 números; sin MLA)
    bool recurrente = false;    // memoria recurrente o híbrida (Qwen3.5+, Mamba...): no se puede recortar a mitad
    bool solo_mtp = false;      // archivo que solo trae la cabeza MTP (se usa junto al modelo, no solo)
    fs::path mtp_aparte;        // cabeza MTP en un archivo aparte (mtp-….gguf en la misma carpeta)
    fs::path mmproj;            // 👁 visión: el proyector de imágenes (mmproj-….gguf en la misma carpeta), si lo hay
    int ancho = 0;              // tamaño de lo que pasa de una capa a otra (para saber si un borrador DFlash es el suyo)
    std::string base;           // el modelo del que sale, según el archivo («Qwen4 35B A3B»)
    bool engram = false;        // 📖 trae tabla Engram (n-gramas → filas): Qwen4, DeepSeek V4.1…  Diccionario en el SSD
    std::vector<std::string> esfuerzos;  // niveles de razonamiento que admite su plantilla (vacío: cualquiera)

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

// Exactamente lo que llama.cpp manda a la RAM con el reparto de expertos (LLM_FFN_EXPS_REGEX): pesos, escalas y
// sesgos de ffn_{up,down,gate,gate_up}_exps y de los expertos por trozos (_chexps).  Así las cuentas del plan
// coinciden con lo que de verdad se coloca en cada sitio.
inline bool es_tensor_experto(const std::string & n) {
    static const std::regex re(LLM_FFN_EXPS_REGEX);
    return std::regex_search(n, re);
}

// Capa de un tensor "blk.N.…" (-1 si no es de una capa).
inline int capa_de(const std::string & n) {
    if (!empieza(n, "blk.")) return -1;
    return std::atoi(n.c_str() + 4);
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

inline fs::path buscar_mtp_aparte(const struct InfoModelo & m);
inline fs::path buscar_mmproj(const struct InfoModelo & m);

inline InfoModelo leer_gguf(const fs::path & primero) {
    InfoModelo m;
    std::map<std::string, uint64_t> por_tipo;
    bool tronco = false;
    gguf_init_params ip{};
    ip.no_alloc = true;
    ip.ctx = nullptr;
    gguf_context * g0 = gguf_init_from_file(ruta_txt(primero).c_str(), ip);
    if (g0 == nullptr) {
        m.error = "isn't a valid GGUF or can't be opened";
        return m;
    }
    const int partes = (int) std::max<int64_t>(1, gguf_entero(g0, "split.count", 1));
    m.arch = gguf_texto(g0, "general.architecture");
    m.nombre = gguf_texto(g0, "general.name");
    m.etiqueta_tamano = gguf_texto(g0, "general.size_label");
    m.base = gguf_texto(g0, "general.base_model.0.name");
    m.ancho = (int) gguf_entero(g0, m.arch + ".embedding_length");
    m.tiene_plantilla = gguf_find_key(g0, "tokenizer.chat_template") >= 0;
    if (m.tiene_plantilla) m.esfuerzos = esfuerzos_de_plantilla(gguf_texto(g0, "tokenizer.chat_template"));
    m.capas = (int) gguf_entero(g0, m.arch + ".block_count");
    m.capas_mtp = (int) gguf_entero(g0, m.arch + ".nextn_predict_layers");
    m.expertos = (int) gguf_entero(g0, m.arch + ".expert_count");
    m.expertos_usados = (int) gguf_entero(g0, m.arch + ".expert_used_count");
    m.contexto_entrenado = (uint64_t) gguf_entero(g0, m.arch + ".context_length");
    // Estado recurrente (SSM / delta net / RWKV / conv corta): esos modelos no pueden borrar el final de su memoria.
    m.recurrente = gguf_entero(g0, m.arch + ".ssm.state_size") > 0 || gguf_entero(g0, m.arch + ".ssm.conv_kernel") > 0 ||
                   gguf_entero(g0, m.arch + ".wkv.head_size") > 0 || gguf_entero(g0, m.arch + ".shortconv.l_cache") > 0;
    const int primera_mtp = m.capas_mtp > 0 ? m.capas - m.capas_mtp : INT32_MAX;
    // K/V por capa con atención: cabezas K/V × (clave + valor) × 2 bytes.  (Las capas recurrentes no llevan: se cuentan
    // solo las que tienen su matriz de claves.)
    const uint64_t cabezas = (uint64_t) std::max<int64_t>(1, gguf_entero(g0, m.arch + ".attention.head_count", 1));
    const uint64_t cabezas_kv = (uint64_t) std::max<int64_t>(1, gguf_entero(g0, m.arch + ".attention.head_count_kv", (int64_t) cabezas));
    const uint64_t por_cabeza = (uint64_t) gguf_entero(g0, m.arch + ".embedding_length") / cabezas;
    const uint64_t d_k = (uint64_t) gguf_entero(g0, m.arch + ".attention.key_length", (int64_t) por_cabeza),
                   d_v = (uint64_t) gguf_entero(g0, m.arch + ".attention.value_length", (int64_t) por_cabeza);
    const uint64_t kv_capa = cabezas_kv * 2 * (d_k + d_v);
    m.kv_en_8 = d_k >= 32 && d_v >= 32 && d_k % 32 == 0 && d_v % 32 == 0 && gguf_entero(g0, m.arch + ".attention.kv_lora_rank") <= 0 &&
                gguf_entero(g0, m.arch + ".attention.q_lora_rank") <= 0;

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
            m.error = "missing part " + ruta_txt(rutas[k].filename());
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
            const int capa = capa_de(n);
            if (contiene(n, ".attn_k.weight") || contiene(n, ".attn_k_b.weight") || contiene(n, ".attn_qkv.weight")) m.kv_token += kv_capa;
            if (capa >= primera_mtp) m.bytes_mtp += b;
            else if (capa >= 0) tronco = true;
            if (es_tensor_tabla(n)) { m.bytes_tablas += b; m.engram = true; }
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
    // Un archivo con capas MTP pero sin ninguna capa del tronco es solo la cabeza MTP.
    m.solo_mtp = m.capas_mtp > 0 && m.bytes_mtp > 0 && !tronco;
    if (!m.solo_mtp && m.capas_mtp == 0) m.mtp_aparte = buscar_mtp_aparte(m);
    m.mmproj = buscar_mmproj(m);
    m.ok = true;
    return m;
}

// Lee solo la cabecera (sin tensores): arquitectura, capas MTP y si es solo la cabeza MTP (sin capas del tronco).
inline bool cabecera_mtp(const fs::path & p, std::string & arch, int & capas_mtp, bool & solo_mtp) {
    gguf_init_params ip{};
    ip.no_alloc = true;
    ip.ctx = nullptr;
    gguf_context * g = gguf_init_from_file(ruta_txt(p).c_str(), ip);
    if (g == nullptr) return false;
    arch = gguf_texto(g, "general.architecture");
    capas_mtp = (int) gguf_entero(g, arch + ".nextn_predict_layers");
    const int primera = (int) gguf_entero(g, arch + ".block_count") - capas_mtp;
    bool tronco = false;
    for (int64_t t = 0; t < gguf_get_n_tensors(g) && !tronco; ++t) {
        const int c = capa_de(gguf_get_tensor_name(g, t));
        tronco = c >= 0 && c < primera;
    }
    solo_mtp = capas_mtp > 0 && !tronco;
    gguf_free(g);
    return true;
}

// Bits aproximados de la cuantización que aparece en un nombre de archivo (Q4_K_M → 4, IQ3_XXS → 3, BF16 → 16).
inline int bits_en_nombre(const std::string & nombre) {
    const std::string n = minus(nombre);
    if (contiene(n, "f32")) return 32;
    if (contiene(n, "f16")) return 16;  // también BF16
    if (contiene(n, "mxfp4") || contiene(n, "nvfp4")) return 4;
    static const std::regex re(R"((?:iq|tq|q)([1-8])_)");
    std::smatch s;
    if (std::regex_search(n, s, re)) return s[1].str()[0] - '0';
    return 0;
}

// Cabeza MTP en un archivo aparte: los repos la publican como "mtp-<modelo>-<cuant>.gguf" junto al modelo (llama.cpp
// la descarga igual con -hf).  Se busca en la carpeta del modelo y se prefiere la misma cuantización.
inline fs::path buscar_mtp_aparte(const InfoModelo & m) {
    if (m.archivos.empty() || m.capas_mtp > 0) return {};
    std::error_code ec;
    const fs::path dir = m.archivos[0].parent_path().empty() ? fs::path(".") : m.archivos[0].parent_path();
    const std::string base = ruta_txt(m.archivos[0].filename());
    const int bits = bits_en_nombre(base);
    fs::path mejor;
    int mejor_dif = 1 << 30;
    for (const auto & e : fs::directory_iterator(dir, ec)) {
        if (!e.is_regular_file(ec)) continue;
        const std::string n = ruta_txt(e.path().filename()), nl = minus(n);
        if (!termina(nl, ".gguf") || !contiene(nl, "mtp") || e.path() == m.archivos[0]) continue;
        std::string arch;
        int capas = 0;
        bool solo = false;
        if (!cabecera_mtp(e.path(), arch, capas, solo) || !solo || arch != m.arch) continue;
        const int dif = std::abs(bits_en_nombre(n) - bits);
        if (dif < mejor_dif) { mejor_dif = dif; mejor = e.path(); }
    }
    return mejor;
}

// 👁 El proyector de imágenes del modelo (mmproj-….gguf en su carpeta; con varios, el de más bits, que suele ser F16).
inline fs::path buscar_mmproj(const InfoModelo & m) {
    if (m.archivos.empty()) return {};
    std::error_code ec;
    const fs::path dir = m.archivos[0].parent_path().empty() ? fs::path(".") : m.archivos[0].parent_path();
    fs::path mejor;
    for (const auto & e : fs::directory_iterator(dir, ec)) {
        const std::string n = minus(ruta_txt(e.path().filename()));
        if (!e.is_regular_file(ec) || !termina(n, ".gguf") || !contiene(n, "mmproj")) continue;
        if (mejor.empty() || contiene(n, "f16") || contiene(n, "bf16")) mejor = e.path();
    }
    return mejor;
}

// ¿Sabe esta versión de llama.cpp ejecutar la arquitectura?  Carga solo el vocabulario (rápido).
inline bool arquitectura_soportada(const InfoModelo & m, std::string & error) {
    if (arch_de_borrador(m.arch) || (m.capas_mtp > 0 && m.archivos.size() == 1 && es_acompanante(ruta_txt(m.archivos[0].filename())))) {
        error = "«" + ruta_txt(m.archivos.at(0).filename()) + "» isn't the model: it's the draft (" + m.arch +
                ") that speeds up another model, and alone it's useless. Install it again («cece-local-ai-run install NAME»: "
                "now it downloads the real model) or pick the big .gguf.";
        return false;
    }
    llama_model_params p = llama_model_default_params();
    p.vocab_only = true;
    {
        std::lock_guard<std::mutex> l(g_mu_error_llama);
        g_error_llama.clear();
    }
    g_silenciar_llama = true;
    llama_model * mod = llama_model_load_from_file(ruta_txt(m.archivos.at(0)).c_str(), p);
    g_silenciar_llama = false;
    if (mod != nullptr && std::getenv("CECE_PRUEBA_NO_ABRE")) { llama_model_free(mod); mod = nullptr; }  // (solo pruebas: como un modelo más nuevo que llama.cpp)
    if (mod == nullptr) {
        std::string por_que;
        {
            std::lock_guard<std::mutex> l(g_mu_error_llama);
            por_que = g_error_llama;
        }
        // (antes decía siempre «no reconoce la arquitectura», aunque fuera el tokenizador: Qwen4 trae uno nuevo, «qwen4»)
        error = "llama.cpp " + std::string(CECE_LLAMA_TAG) + " can't open this model (" + m.arch +
                (por_que.empty() ? std::string(")") : "): " + por_que);
        return false;
    }
    llama_model_free(mod);
    return true;
}

}  // namespace cece
