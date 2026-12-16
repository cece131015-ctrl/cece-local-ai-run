// cece_ik.cpp - el lector ik_llama.cpp (ver cece_ik.h).  Solo usa la API pública de ik_llama.cpp: lee con llama_decode
// y saca/pone la caché con llama_state_seq_get_data / set_data, cuyo formato se interpreta aquí, junto a la biblioteca
// que lo escribe (así el programa no depende de él).
//
// Formato (el de la secuencia pedida, commit fijado en CMakeLists.txt):
//   celdas · [pos, n_seq(=0)] por celda · v_estado (0: V normal, 2: sin V, como en MLA) · capas
//   · por capa: tipo K, bytes por fila, filas (tipo -1: capa sin K, recurrente)       · si v_estado 0: lo mismo con V
//   · qnext (1: hay estado recurrente) · si 1: por capa tipo, bytes por fila, filas (0 o 1), datos   · el resto (cola)
// El estado recurrente de una capa de Qwen3-Next / Qwen3.5 es una fila: la ventana de la convolución (por canal, los
// K-1 pasos seguidos) y luego el estado de la delta-net (hv × hv por cabeza).
#define CECE_IK_CONSTRUYENDO
#include "cece_ik.h"

#include "ggml.h"
#include "llama.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef CECE_IK_COMMIT
#define CECE_IK_COMMIT "?"
#endif

namespace {

std::once_flag g_inicio;

void silenciar(ggml_log_level nivel, const char * texto, void *) {
    static const bool ver = std::getenv("CECE_DEPURAR") != nullptr;
    if (ver || nivel == GGML_LOG_LEVEL_ERROR) std::fputs(texto, stderr);
}

struct Cursor {
    const uint8_t * p;
    const uint8_t * fin;
    template <class T> bool leer(T & v) {
        if ((size_t) (fin - p) < sizeof(T)) return false;
        std::memcpy(&v, p, sizeof(T));
        p += sizeof(T);
        return true;
    }
    const uint8_t * tomar(size_t n) {
        if ((size_t) (fin - p) < n) return nullptr;
        const uint8_t * r = p;
        p += n;
        return r;
    }
};

bool a_float(int32_t tipo, const uint8_t * src, float * dst, int64_t n) {
    if (tipo == GGML_TYPE_F32) { std::memcpy(dst, src, (size_t) n * 4); return true; }
    if (tipo == GGML_TYPE_F16) { ggml_fp16_to_fp32_row((const ggml_fp16_t *) src, dst, n); return true; }
    return false;
}
int64_t por_elemento(int32_t tipo) { return tipo == GGML_TYPE_F16 ? 2 : 4; }

// El estado de la delta-net, cabeza a cabeza: ik lo guarda como S[v + k·hv] y el motor propio como M[v·hv + k].
// (Trasponer dos veces deja lo mismo: vale para ir y para volver.)
void trasponer_estado(const float * src, float * dst, int64_t n, int hv) {
    const int64_t lado = hv > 0 ? hv : 1, cab = n / (lado * lado);
    for (int64_t h = 0; h < cab; ++h) {
        const float * a = src + h * lado * lado;
        float * b = dst + h * lado * lado;
        for (int64_t i = 0; i < lado; ++i)
            for (int64_t j = 0; j < lado; ++j) b[j * lado + i] = a[i * lado + j];
    }
}

}  // namespace

struct cece_ik {
    llama_model * modelo = nullptr;
    llama_context * ctx = nullptr;
    llama_batch lote{};
    int n_lote = 0;
    bool recurrente = false;  // Qwen3-Next / Qwen3.5: capas con estado recurrente
    std::vector<llama_token> en_cache;
    std::vector<uint8_t> buf;
    std::string motivo;
    // Formato de su caché (sabido tras la primera lectura).
    bool formato = false;
    uint32_t n_capas = 0, v_estado = 0;
    std::vector<int32_t> tk, tv, ts;
    std::vector<uint64_t> fk, fv, fs;  // bytes por fila: K y V por posición; el estado recurrente, uno por capa
    std::vector<uint8_t> cola;         // lo que va detrás del estado recurrente (o de qnext = 0): se repite tal cual
    // La última lectura, ya interpretada (punteros dentro de `buf`).
    std::vector<int32_t> pos;
    std::vector<const uint8_t *> datos_k, datos_v, datos_s;

    bool fallo(const char * m) { motivo = m; return false; }
    void olvidar() {
        llama_kv_cache_clear(ctx);
        en_cache.clear();
        pos.clear();
    }

    bool interpretar() {
        Cursor c{buf.data(), buf.data() + buf.size()};
        uint32_t celdas = 0;
        if (!c.leer(celdas) || celdas == 0x53574143u) return fallo("cabecera");  // SWAC: caché compactada
        pos.assign(celdas, 0);
        for (uint32_t i = 0; i < celdas; ++i) {
            uint32_t n_seq = 0;
            if (!c.leer(pos[i]) || !c.leer(n_seq) || n_seq != 0) return fallo("celdas");
        }
        uint32_t ve = 0, capas = 0;
        if (!c.leer(ve) || !c.leer(capas) || capas == 0) return fallo("capas");
        if (ve != 0 && ve != 2) return fallo("V traspuesta");
        std::vector<int32_t> k_t(capas, -1), v_t(capas, -1), s_t(capas, -1);
        std::vector<uint64_t> k_f(capas, 0), v_f(capas, 0), s_f(capas, 0);
        datos_k.assign(capas, nullptr);
        datos_v.assign(capas, nullptr);
        datos_s.assign(capas, nullptr);
        for (int lado = 0; lado < (ve == 0 ? 2 : 1); ++lado)
            for (uint32_t il = 0; il < capas; ++il) {
                int32_t & t = lado == 0 ? k_t[il] : v_t[il];
                uint64_t & f = lado == 0 ? k_f[il] : v_f[il];
                if (!c.leer(t) || !c.leer(f)) return fallo("tipo");
                if (t < 0) { f = 0; continue; }  // capa sin K/V (recurrente)
                if (t != GGML_TYPE_F16 && t != GGML_TYPE_F32) return fallo("tipo de caché");
                const uint8_t * d = c.tomar((size_t) celdas * f);
                if (!d) return fallo("datos");
                (lado == 0 ? datos_k : datos_v)[il] = d;
            }
        uint32_t qnext = 0;
        if (!c.leer(qnext) || qnext > 1) return fallo("estado recurrente");
        const uint8_t * ini_cola = c.p - 4;
        if (qnext == 1) {
            for (uint32_t il = 0; il < capas; ++il) {
                uint32_t filas = 0;
                if (!c.leer(s_t[il]) || !c.leer(s_f[il]) || !c.leer(filas)) return fallo("estado recurrente");
                if (s_t[il] < 0 || filas == 0) continue;
                if (s_t[il] != GGML_TYPE_F32 || filas != 1) return fallo("estado recurrente raro");
                if (!(datos_s[il] = c.tomar((size_t) s_f[il]))) return fallo("estado recurrente");
            }
            ini_cola = c.p;  // (la ventana de convolución "estándar" de otros modelos, el indexador…: va tal cual)
        }
        cola.assign(ini_cola, c.fin);
        n_capas = capas;
        v_estado = ve;
        tk = k_t; tv = v_t; ts = s_t; fk = k_f; fv = v_f; fs = s_f;
        formato = true;
        return true;
    }
};

extern "C" {

int cece_ik_version_api(void) { return CECE_IK_VERSION_API; }
const char * cece_ik_commit(void) { return CECE_IK_COMMIT; }

cece_ik * cece_ik_abrir(const char * ruta, int n_ctx, int hilos, int lote, int opciones, char * err, int n_err) {
    auto poner_err = [&](const char * m) {
        if (err && n_err > 0) std::snprintf(err, (size_t) n_err, "%s", m);
    };
    try {
        std::call_once(g_inicio, [] {
            llama_log_set(silenciar, nullptr);
            llama_backend_init();
        });
        auto * ik = new cece_ik();
        llama_model_params mp = llama_model_default_params();
        mp.n_gpu_layers = 0;    // en la CPU: la gráfica es del motor propio
        // Lo normal: comparte las páginas del archivo con el motor propio (sin copiar el modelo).  Con
        // CECE_IK_REORDENAR, una copia en RAM con los pesos reordenados para sus núcleos (filas intercaladas).
        const bool reordenar = (opciones & CECE_IK_REORDENAR) != 0;
        mp.use_mmap = !reordenar;
        mp.repack_tensors = reordenar;
        mp.flash_attn = true;
        ik->modelo = llama_model_load_from_file(ruta, mp);
        if (!ik->modelo) { poner_err("ik_llama.cpp no pudo abrir el modelo"); delete ik; return nullptr; }
        ik->recurrente = llama_model_has_recurrent(ik->modelo);
        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = (uint32_t) std::max(512, n_ctx);
        ik->n_lote = std::clamp(lote > 0 ? lote : 512, 32, 4096);
        cp.n_batch = cp.n_ubatch = (uint32_t) ik->n_lote;
        cp.n_seq_max = ik->recurrente ? 1 : 2;  // la 1 solo marca lo que se copia al motor propio
        cp.type_k = cp.type_v = GGML_TYPE_F16;  // sin cuantizar, como la del motor propio
        cp.flash_attn = true;                   // V sin trasponer (y, en MLA, sin V)
        cp.fused_moe_up_gate = true;
        cp.offload_kqv = false;
        // ⚡ Senos y cosenos de RoPE calculados una vez y no en cada lectura: ~6 % más rápido leyendo (medido con
        // 3 rondas alternas; las demás opciones de ik_llama.cpp, como THP, fijar hilos o juntar Q/K/V, no mejoraban).
        cp.rope_cache = true;
        const int h = hilos > 0 ? hilos : (int) std::max(1u, std::thread::hardware_concurrency());
        cp.n_threads = cp.n_threads_batch = (uint32_t) h;
        ik->ctx = llama_init_from_model(ik->modelo, cp);
        if (!ik->ctx) {
            poner_err("ik_llama.cpp no pudo crear su contexto");
            llama_free_model(ik->modelo);
            delete ik;
            return nullptr;
        }
        ik->lote = llama_batch_init(ik->n_lote, 0, 1);
        llama_kv_cache_clear(ik->ctx);
        return ik;
    } catch (const std::exception & e) {
        poner_err(e.what());
        return nullptr;
    } catch (...) {
        poner_err("error desconocido");
        return nullptr;
    }
}

void cece_ik_cerrar(cece_ik * ik) {
    if (!ik) return;
    llama_batch_free(ik->lote);
    if (ik->ctx) llama_free(ik->ctx);
    if (ik->modelo) llama_free_model(ik->modelo);
    delete ik;
}

int cece_ik_recurrente(const cece_ik * ik) { return ik && ik->recurrente ? 1 : 0; }

int cece_ik_leer(cece_ik * ik, const int32_t * prompt, int desde, int hasta, const volatile int * parar, int * leidos) {
    if (!ik || !prompt || hasta <= 0 || desde < 0 || desde >= hasta) return 1;
    if (leidos) *leidos = 0;
    try {
        size_t comun = 0;
        while (comun < ik->en_cache.size() && comun < (size_t) hasta && ik->en_cache[comun] == prompt[comun]) ++comun;
        // Con capas recurrentes no se puede volver atrás: si lo que tiene no es el principio del prompt, desde cero.
        if (comun < ik->en_cache.size() && (ik->recurrente || !llama_kv_cache_seq_rm(ik->ctx, 0, (llama_pos) comun, -1))) {
            llama_kv_cache_clear(ik->ctx);
            comun = 0;
        }
        ik->en_cache.resize(comun);
        for (size_t i = comun; i < (size_t) hasta;) {
            if (parar && *parar) { ik->olvidar(); ik->motivo = "parado"; return 2; }
            const size_t fin = std::min((size_t) hasta, i + (size_t) ik->n_lote);
            llama_batch & b = ik->lote;
            b.n_tokens = (int32_t) (fin - i);
            for (size_t k = i; k < fin; ++k) {
                const size_t j = k - i;
                b.token[j] = prompt[k];
                b.pos[j] = (llama_pos) k;
                b.n_seq_id[j] = 1;
                b.seq_id[j][0] = 0;
                b.logits[j] = 0;  // solo lee: sin logits
            }
            if (llama_decode(ik->ctx, b) != 0) { ik->olvidar(); ik->motivo = "decode"; return 3; }
            ik->en_cache.insert(ik->en_cache.end(), prompt + i, prompt + fin);
            if (leidos) *leidos += (int) (fin - i);
            i = fin;
        }
        bool ok;
        if (ik->recurrente) {
            // Todo de la secuencia 0: así viene también su estado recurrente (el del final).  Solo las capas con
            // atención tienen K/V (una de cada pocas), así que pesa poco.
            const size_t n = llama_state_seq_get_size(ik->ctx, 0, 0);
            ik->buf.resize(n);
            ok = n > 0 && llama_state_seq_get_data(ik->ctx, ik->buf.data(), n, 0, 0) == n;
        } else {
            // Solo [desde, hasta): esas celdas se marcan también con la secuencia 1 (sin copiar datos) y se saca esa.
            // Así un chat largo no copia toda su caché en cada mensaje.
            llama_kv_cache_seq_rm(ik->ctx, 1, -1, -1);
            llama_kv_cache_seq_cp(ik->ctx, 0, 1, (llama_pos) desde, (llama_pos) hasta);
            const size_t n = llama_state_seq_get_size(ik->ctx, 1, 0);
            ik->buf.resize(n);
            ok = n > 0 && llama_state_seq_get_data(ik->ctx, ik->buf.data(), n, 1, 0) == n;
            llama_kv_cache_seq_rm(ik->ctx, 1, -1, -1);
        }
        if (!ok) { ik->olvidar(); ik->motivo = "estado"; return 4; }
        if (!ik->interpretar()) { const std::string m = ik->motivo; ik->olvidar(); ik->motivo = m; return 5; }
        return 0;
    } catch (const std::exception & e) {
        ik->motivo = e.what();
        ik->olvidar();
        return 6;
    }
}

// Comprueba que la caché del motor propio y la de ik miden lo mismo en cada capa.
static bool cuadra(cece_ik * ik, int n_capas, const int64_t * dk, const int64_t * dv, const int64_t * nconv, const int64_t * nssm) {
    if ((uint32_t) n_capas != ik->n_capas) return ik->fallo("capas distintas");
    for (int il = 0; il < n_capas; ++il) {
        const int64_t ek = ik->tk[il] < 0 ? 0 : (int64_t) ik->fk[il] / por_elemento(ik->tk[il]);
        const int64_t ev = ik->v_estado != 0 || ik->tv[il] < 0 ? 0 : (int64_t) ik->fv[il] / por_elemento(ik->tv[il]);
        if (ek != dk[il] || ev != dv[il]) return ik->fallo("tamaño de K/V distinto");
        const int64_t es = ik->ts[il] < 0 ? 0 : (int64_t) ik->fs[il] / 4;
        const int64_t ns = (nconv ? nconv[il] : 0) + (nssm ? nssm[il] : 0);
        if (es != ns) return ik->fallo("tamaño del estado recurrente distinto");
    }
    return true;
}

int cece_ik_copiar(cece_ik * ik, int desde, int hasta, int n_capas, float * const * k, const int64_t * dk, float * const * v,
                   const int64_t * dv, float * const * conv, const int64_t * nconv, float * const * ssm, const int64_t * nssm,
                   int ventana, int hv) {
    if (!ik || !ik->formato) return 1;
    if (!cuadra(ik, n_capas, dk, dv, nconv, nssm)) return 2;
    int copiadas = 0;
    for (size_t i = 0; i < ik->pos.size(); ++i) {
        const int32_t p = ik->pos[i];
        if (p < desde || p >= hasta) continue;
        ++copiadas;
        for (int il = 0; il < n_capas; ++il) {
            if (dk[il] && !a_float(ik->tk[il], ik->datos_k[il] + i * ik->fk[il], k[il] + (size_t) p * dk[il], dk[il])) return ik->fallo("tipo"), 3;
            if (dv[il] && !a_float(ik->tv[il], ik->datos_v[il] + i * ik->fv[il], v[il] + (size_t) p * dv[il], dv[il])) return ik->fallo("tipo"), 3;
        }
    }
    if (copiadas != hasta - desde) return ik->fallo("faltan posiciones"), 4;
    // El estado recurrente del final (el motor propio lo guarda con la ventana por pasos: [paso][canal]).
    for (int il = 0; il < n_capas; ++il) {
        if (!nconv || !nconv[il]) continue;
        if (!ik->datos_s[il] || ventana <= 0) return ik->fallo("falta el estado recurrente"), 5;
        const float * s = (const float *) ik->datos_s[il];
        const int64_t canales = nconv[il] / ventana;
        for (int64_t ch = 0; ch < canales; ++ch)
            for (int t = 0; t < ventana; ++t) conv[il][(size_t) t * canales + ch] = s[(size_t) ch * ventana + t];
        trasponer_estado(s + nconv[il], ssm[il], nssm[il], hv);
    }
    return 0;
}

int cece_ik_poner(cece_ik * ik, const int32_t * prompt, int hasta, int n_capas, const float * const * k, const int64_t * dk,
                  const float * const * v, const int64_t * dv, const float * const * conv, const int64_t * nconv,
                  const float * const * ssm, const int64_t * nssm, int ventana, int hv) {
    if (!ik || !ik->formato || hasta <= 0) return 1;
    if (!cuadra(ik, n_capas, dk, dv, nconv, nssm)) return 2;
    try {
        std::vector<uint8_t> b;
        auto poner = [&b](const void * p, size_t n) { b.insert(b.end(), (const uint8_t *) p, (const uint8_t *) p + n); };
        const uint32_t celdas = (uint32_t) hasta, cero = 0, capas = ik->n_capas, uno = 1;
        const int32_t sin = -1;
        const uint64_t nada = 0;
        poner(&celdas, 4);
        for (int32_t p = 0; p < hasta; ++p) { poner(&p, 4); poner(&cero, 4); }
        poner(&ik->v_estado, 4);
        poner(&capas, 4);
        for (int lado = 0; lado < (ik->v_estado == 0 ? 2 : 1); ++lado)
            for (uint32_t il = 0; il < capas; ++il) {
                const int32_t tipo = lado == 0 ? ik->tk[il] : ik->tv[il];
                const int64_t d = lado == 0 ? dk[il] : dv[il];
                if (tipo < 0 || d == 0) { poner(&sin, 4); poner(&nada, 8); continue; }
                const uint64_t fila = lado == 0 ? ik->fk[il] : ik->fv[il];
                const float * src = lado == 0 ? k[il] : v[il];
                poner(&tipo, 4);
                poner(&fila, 8);
                const size_t ini = b.size();
                b.resize(ini + (size_t) celdas * fila);
                for (int32_t p = 0; p < hasta; ++p) {
                    uint8_t * dst = b.data() + ini + (size_t) p * fila;
                    if (tipo == GGML_TYPE_F16) ggml_fp32_to_fp16_row(src + (size_t) p * d, (ggml_fp16_t *) dst, d);
                    else std::memcpy(dst, src + (size_t) p * d, (size_t) d * 4);
                }
            }
        if (ik->recurrente) {
            poner(&uno, 4);  // qnext
            for (uint32_t il = 0; il < capas; ++il) {
                if (ik->ts[il] < 0 || !nconv || !nconv[il]) { poner(&sin, 4); poner(&nada, 8); poner(&cero, 4); continue; }
                poner(&ik->ts[il], 4);
                poner(&ik->fs[il], 8);
                poner(&uno, 4);
                const size_t ini = b.size();
                b.resize(ini + ik->fs[il]);
                float * s = (float *) (b.data() + ini);
                const int64_t canales = nconv[il] / ventana;
                for (int64_t ch = 0; ch < canales; ++ch)
                    for (int t = 0; t < ventana; ++t) s[(size_t) ch * ventana + t] = conv[il][(size_t) t * canales + ch];
                trasponer_estado(ssm[il], s + nconv[il], nssm[il], hv);
            }
        }
        b.insert(b.end(), ik->cola.begin(), ik->cola.end());
        if (llama_state_seq_set_data(ik->ctx, b.data(), b.size(), 0, 0) != b.size()) {
            ik->olvidar();
            ik->motivo = "no aceptó la caché";
            return 3;
        }
        ik->en_cache.assign(prompt, prompt + hasta);
        ik->pos.clear();  // lo copiable es solo lo de una lectura
        return 0;
    } catch (const std::exception & e) {
        ik->motivo = e.what();
        ik->olvidar();
        return 4;
    }
}

void cece_ik_olvidar(cece_ik * ik) {
    if (ik) ik->olvidar();
}
int cece_ik_en_cache(const cece_ik * ik) { return ik ? (int) ik->en_cache.size() : 0; }
const char * cece_ik_motivo(const cece_ik * ik) { return ik ? ik->motivo.c_str() : "sin abrir"; }

}  // extern "C"
