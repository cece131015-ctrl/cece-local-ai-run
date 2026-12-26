// plan.hpp - el jefe de cocina (el reparto de memoria sobre las piezas de llama.cpp):
//
//   🍳 cocinero   (GPU)  el tronco denso, el KV y una caché de los expertos más usados (moe_cache)
//   🧑‍🍳 ayudante   (RAM)  los expertos y las capas que no caben en la GPU
//   🏃 pasaplatos (CPU)  calcula en la RAM parte de los fallos de la caché (moe_cache_cpu_share)
//   🥫 despensa   (SSD)  el modelo mapeado (mmap) y las tablas n-grama/Engram leídas por filas (lazy)
//
// Las cifras de memoria no se adivinan: se miden con llama.cpp sin reservar nada (common_fit_measure).
#pragma once

#include "borrador.hpp"
#include "gguf_info.hpp"
#include "hardware.hpp"
#include "util.hpp"

#include "common.h"
#include "fit.h"

#include <algorithm>
#include <cmath>

namespace cece {

struct Opciones {
    static constexpr uint32_t kContexto = 65536;  // el de serie, si la memoria da (ver contexto_que_cabe)
    uint32_t contexto = 8192;
    bool contexto_auto = false;    // no se pidió ninguno: se puede bajar si no cabe con holgura
    uint32_t contexto_min = 8192;  // …pero no de aquí (el nivel de razonamiento puede necesitar más)
    bool kv_doble = false;         // el motor propio con la K/V en 16 bits: la suya y la de quien le lee el prompt
    // KV: "auto" (8 bits con GPU, que ahorra VRAM; 16 bits si todo va en la CPU y sobra RAM, porque en la CPU
    // descuantizar el KV de 8 bits frena la lectura del prompt ~15%), "q8" o "f16".
    std::string kv = "auto";
    bool forzar_cpu = false;
    double margen_vram_gb = 0.6;  // lo que se deja libre para el escritorio y el resto de apps
    // Decodificación especulativa: "auto" (cabeza MTP del modelo si la trae + n-gramas), "mtp", "ngram" o "no".
    std::string especulativo = "auto";
    int borrador = 0;             // tokens que puede adivinar la cabeza MTP por paso (0 = automático)
    std::string carga = "auto";   // "auto", "mmap" (el sistema trae el modelo del disco), "ram" (se lee entero) o
                                  // "dio" (se lee entero sin pasar por la caché de disco del sistema)
    int hilos = 0;                // 0 = automático
    int lote = 0;                 // tokens del prompt por pasada (n_ubatch); 0 = automático
};

struct Plan {
    llama_model_params mp{};
    llama_context_params cp{};
    std::vector<llama_model_tensor_buft_override> overrides;  // terminada en {nullptr, nullptr}
    std::vector<float> reparto;
    std::vector<ggml_backend_dev_t> dispositivos;  // las GPUs elegidas, terminada en nullptr
    std::string modo;
    bool expertos_en_ram = false, mapeado = false, ok = false;
    bool kv16 = false;             // la memoria K/V, en 16 bits porque se pidió (--kv f16 o --precision strict)
    // ⚡ Decodificación especulativa
    std::vector<common_speculative_type> tipos_esp;
    fs::path mtp_archivo;          // cabeza MTP aparte (vacío si va dentro del modelo o no hay)
    bool mtp = false;              // se usará una cabeza MTP (dentro del modelo o aparte)
    bool adaptar = true;           // "auto": se mide si compensa y se apaga sola si no
    bool engram = true;            // 📖 borradores del diccionario Engram (no con --sin-especulativa)
    int borrador = 3, ngram_min = 48, ngram_max = 64;
    float p_min = 0.6f;            // la cabeza MTP deja de adivinar cuando duda (probabilidad menor que esta)
    uint64_t gpu_pesos = 0, gpu_kv = 0, gpu_calculo = 0, gpu_cache = 0, gpu_libre = 0;
    uint64_t ram_pesos = 0, ram_kv = 0, desde_ssd = 0;
    double tok_s = 0;
    std::vector<std::string> avisos;
};

constexpr int kBorradorEngram = 12;  // 📖 tokens como mucho de un borrador del diccionario Engram (motor llama.cpp)

// Los punteros de mp apuntan a los vectores del plan: hay que volver a fijarlos si el plan se copia.
inline void fijar(Plan & p) {
    p.mp.tensor_buft_overrides = p.overrides.size() > 1 ? p.overrides.data() : nullptr;
    p.mp.tensor_split = p.reparto.empty() ? nullptr : p.reparto.data();
    p.mp.devices = p.dispositivos.empty() ? nullptr : p.dispositivos.data();
}

// ¿Qué parte de los expertos que faltan en la VRAM calcula la CPU en vez de subirlos a la GPU?  Lo decide quién mueve
// los datos más deprisa: la RAM (medida) o la conexión RAM→GPU (medida).  Con los expertos fijados en memoria la GPU
// los sube a toda velocidad y no hace falta.
inline float reparto_cpu(const Equipo & e, bool mapeado) {
    const double ram = e.ram_gbs > 0 ? e.ram_gbs : 40.0;
    const double enlace = e.enlace_min() > 0 ? e.enlace_min() : 12.0;
    if (!mapeado && enlace * 2 >= ram) return 0.0f;
    const double share = ram / (ram + enlace);
    return share < 0.2 ? 0.0f : (float) std::min(0.85, share);
}

inline double aciertos_cache(double f) { return 1.0 - std::pow(1.0 - std::clamp(f, 0.0, 1.0), 7.0); }

struct Medida {
    bool ok = false;
    std::string error;
    uint64_t gpu_usado = 0, gpu_libre = 0, gpu_pesos = 0, gpu_kv = 0, gpu_calculo = 0, host_pesos = 0, host_kv = 0;
    bool cabe = false;
};

// Si el modelo lo va a ejecutar el motor propio, no se mide con llama.cpp: tarda (con modelos gigantes, segundos) y,
// si esta versión de llama.cpp no sabe preparar alguna operación del modelo, se cerraría el programa entero.
inline bool g_sin_medir_llama = false;

inline Medida medir_una(const InfoModelo & m, const llama_model_params & mp, const llama_context_params & cp, uint64_t margen) {
    Medida r;
    if (g_sin_medir_llama) {
        r.error = "the own engine runs it";
        return r;
    }
    g_silenciar_llama = true;
    try {
        const auto filas = common_fit_measure({ruta_txt(m.archivos.at(0))}, &mp, &cp, nullptr, nullptr, GGML_LOG_LEVEL_ERROR);
        r.cabe = true;
        for (const auto & f : filas) {
            if (f.kind == common_memory_breakdown_row::DEVICE) {
                const uint64_t usado = f.model + f.context + f.compute;
                r.gpu_usado += usado;
                r.gpu_libre += (uint64_t) std::max<int64_t>(0, f.free);
                r.gpu_pesos += f.model;
                r.gpu_kv += f.context;
                r.gpu_calculo += f.compute;
                if ((int64_t) (usado + margen) > f.free) r.cabe = false;
            } else if (f.kind == common_memory_breakdown_row::HOST) {
                r.host_pesos += f.model;
                r.host_kv += f.context + f.compute;
            }
        }
        r.ok = true;
    } catch (const std::exception & e) {
        r.error = e.what();
    }
    g_silenciar_llama = false;
    return r;
}

// Si el KV en 8 bits no encaja con el modelo (cabezas que no son múltiplo de 32...), se vuelve a 16 bits.
inline Medida medir(const InfoModelo & m, const llama_model_params & mp, llama_context_params & cp, uint64_t margen) {
    Medida r = medir_una(m, mp, cp, margen);
    if (!r.ok && cp.type_k != GGML_TYPE_F16) {
        cp.type_k = cp.type_v = GGML_TYPE_F16;
        r = medir_una(m, mp, cp, margen);
    }
    return r;
}

inline void cerrar_overrides(Plan & p) {
    if (p.overrides.empty() || p.overrides.back().pattern != nullptr) p.overrides.push_back({nullptr, nullptr});
    p.mp.tensor_buft_overrides = p.overrides.size() > 1 ? p.overrides.data() : nullptr;
}

// 📏 El contexto de serie son 65536 tokens.  Si nadie pidió otro, se baja a la mitad las veces que haga falta para que su
// memoria K/V no pase de un cuarto de la libre ni saque de la gráfica a un modelo que cabía entero en ella.
inline uint32_t contexto_que_cabe(const InfoModelo & m, const Equipo & e, const Opciones & o) {
    uint32_t ctx = m.contexto_entrenado > 0 ? (uint32_t) std::min<uint64_t>(o.contexto, m.contexto_entrenado) : o.contexto;
    const double vram = e.memoria_unificada ? 0.0 : (double) e.vram_libre(), libre = (double) e.ram_libre + vram;
    if (!o.contexto_auto || m.kv_token == 0 || libre <= 0) return ctx;
    const double token = (double) m.kv_token * (o.kv_doble ? 2 : 1), pesos = (double) (m.bytes_total - m.bytes_tablas);
    const uint32_t suelo = std::min(ctx, std::max(8192u, o.contexto_min));
    const auto vale = [&](uint32_t c) {
        const double kv = token * c;
        if (kv > libre * 0.25) return false;
        return !(vram > 0 && pesos + token * suelo <= vram * 0.9 && pesos + kv > vram * 0.9);
    };
    while (ctx > suelo && !vale(ctx)) ctx = std::max(suelo, ctx / 2);
    return ctx;
}

inline Plan planificar(const InfoModelo & m, const Equipo & e, const Opciones & o) {
    Plan p;
    p.mp = llama_model_default_params();
    p.cp = llama_context_default_params();
    p.cp.n_ctx = contexto_que_cabe(m, e, o);
    p.cp.n_ubatch = o.lote > 0 ? (uint32_t) std::clamp(o.lote, 32, 8192) : 512;
    p.cp.n_batch = std::max<uint32_t>(1024, p.cp.n_ubatch);
    // Hilos: para generar, solo los núcleos rápidos (en Intel híbridos los núcleos E frenan a todos, porque cada
    // paso espera al hilo más lento); para leer el prompt, todos los núcleos físicos.
    const int rapidos = common_cpu_get_num_math();
    p.cp.n_threads = o.hilos > 0 ? o.hilos : std::clamp(rapidos > 0 ? rapidos : e.nucleos, 1, std::max(1, e.nucleos));
    p.cp.n_threads_batch = o.hilos > 0 ? o.hilos : std::max(1, e.nucleos);
    const std::string kv = minus(o.kv);
    p.kv16 = kv == "f16";
    if (kv != "f16") {
        p.cp.type_k = GGML_TYPE_Q8_0;
        p.cp.type_v = GGML_TYPE_Q8_0;
    }
    uint64_t margen = (uint64_t) (o.margen_vram_gb * 1e9);
    // Solo las gráficas elegidas (una por tarjeta física: así una RTX no se usa por CUDA y por Vulkan a la vez).
    if (!o.forzar_cpu)
        for (const auto & g : e.gpus) p.dispositivos.push_back(g.dev);
    p.dispositivos.push_back(nullptr);
    p.mp.devices = p.dispositivos.data();

    // ⚡ Decodificación especulativa (se decide antes de medir: cambia la memoria que hace falta).
    {
        const std::string esp = minus(o.especulativo);
        const bool quiere_mtp = esp == "auto" || esp == "mtp" || esp == "si";
        const bool quiere_ngram = esp == "auto" || esp == "ngram" || esp == "si";
        if (quiere_mtp && m.capas_mtp > 0 && !m.solo_mtp) {
            p.mp.load_mtp = true;  // la cabeza MTP viene dentro del modelo
            p.mtp = true;
        } else if (quiere_mtp && !m.mtp_aparte.empty()) {
            p.mtp_archivo = m.mtp_aparte;
            p.mtp = true;
        }
        // Borrador largo solo cuando la cabeza está segura (p_min): así se adapta solo al texto.  En los modelos con
        // memoria recurrente cada token de borrador cuesta un estado guardado en la GPU, así que allí se queda en 3.
        p.borrador = o.borrador > 0 ? std::clamp(o.borrador, 1, 8) : (m.recurrente ? 3 : 6);
        p.adaptar = esp == "auto";
        p.engram = esp != "no";
        if (p.mtp) {
            p.tipos_esp.push_back(COMMON_SPECULATIVE_TYPE_DRAFT_MTP);
            // Memoria recurrente: guarda borrador+1 estados en la propia GPU para deshacer los tokens rechazados
            // sin copiar nada a la RAM (lo mismo que hace llama-server).
            if (m.recurrente) p.cp.n_rs_seq = (uint32_t) p.borrador;
        }
        if (quiere_ngram) p.tipos_esp.push_back(COMMON_SPECULATIVE_TYPE_NGRAM_MOD);
    }
    // Solo se calculan los logits que se van a usar: el último token al leer el prompt y, con la especulativa, el
    // lote [último + borrador].  Por defecto llama.cpp reserva n_ubatch (512) filas de vocabulario (≈300 MB de VRAM
    // con 150k tokens) que nunca se usan aquí: esa memoria pasa a la caché de expertos.
    auto fijar_salidas = [&p]() {
        int n = 1;
        for (auto t : p.tipos_esp)
            n = std::max(n, 1 + (t == COMMON_SPECULATIVE_TYPE_NGRAM_MOD ? p.ngram_max : p.borrador));
        if (p.engram) n = std::max(n, 1 + kBorradorEngram);  // 📖 los borradores del diccionario Engram
        p.cp.n_outputs_max = p.cp.n_outputs_max_per_seq = (uint32_t) n;
    };
    fijar_salidas();

    // La cabeza MTP tiene su propio contexto (KV de una capa y su cálculo) y, si va aparte, sus pesos: se le guarda sitio.
    if (p.mtp) {
        uint64_t extra = 256ull << 20;
        if (!p.mtp_archivo.empty()) {
            const InfoModelo x = leer_gguf(p.mtp_archivo);
            if (x.ok) extra += x.bytes_total - x.bytes_expertos - x.bytes_tablas;
        }
        margen += extra;
    }

    // 🥫 Despensa: si el modelo no cabe holgado en la RAM, se mapea y el sistema lo trae del SSD según se usa.
    const uint64_t a_cargar = m.bytes_total - (p.mp.load_mtp ? 0 : m.bytes_mtp);
    const bool cabe_ram = (double) a_cargar < (double) e.ram_libre * 0.8;
    const std::string carga = minus(o.carga);
    if (carga == "mmap" || !cabe_ram || m.bytes_tablas > 0) {
        p.mp.load_mode = LLAMA_LOAD_MODE_MMAP;
        p.mp.lazy_mode = LLAMA_LAZY_MODE_ON;  // tablas n-grama/Engram: solo las filas que hagan falta
        p.mapeado = true;
    } else if (carga == "ram") {
        p.mp.load_mode = LLAMA_LOAD_MODE_NONE;
    } else if (carga == "dio") {
        p.mp.load_mode = LLAMA_LOAD_MODE_DIRECT_IO;
    }

    if (e.gpus.empty() || o.forzar_cpu) {
        p.mp.n_gpu_layers = 0;
        p.modo = "CPU only";
        Medida md;
        if (kv == "auto") {  // ¿cabe el KV en 16 bits con holgura?  Entonces va más rápido así.
            p.cp.type_k = p.cp.type_v = GGML_TYPE_F16;
            md = medir(m, p.mp, p.cp, 0);
            if (!md.ok || (double) (md.host_pesos + md.host_kv) > (double) e.ram_libre * 0.75) {
                p.cp.type_k = p.cp.type_v = GGML_TYPE_Q8_0;
                md = medir(m, p.mp, p.cp, 0);
            }
        } else {
            md = medir(m, p.mp, p.cp, 0);
        }
        // Contexto muy grande (xmax pide 32768): si su KV se come más del 40% de la RAM libre, se reduce.
        while (md.ok && p.cp.n_ctx > 8192 && (double) md.host_kv > (double) e.ram_libre * 0.4) {
            p.cp.n_ctx = std::max<uint32_t>(8192, p.cp.n_ctx / 2);
            md = medir(m, p.mp, p.cp, 0);
        }
        p.ok = md.ok;
        if (!md.ok) p.avisos.push_back("couldn't measure: " + md.error);
        p.ram_pesos = md.host_pesos;
        p.ram_kv = md.host_kv;
    } else {
        bool hecho = false;
        // MoE: todos los expertos en la RAM y la VRAM sobrante como caché de los más usados.
        // (En un Mac la VRAM es la misma RAM: una caché de expertos duplicaría memoria, así que allí no se usa.)
        if (m.es_moe() && !e.memoria_unificada) {
            p.overrides.push_back(llm_ffn_exps_cpu_override());
            cerrar_overrides(p);
            p.mp.n_gpu_layers = -1;
            Medida md = medir(m, p.mp, p.cp, margen);
            if (md.ok && md.cabe) {
                hecho = true;
                p.expertos_en_ram = true;
                // Expertos en la RAM que la GPU sube cuando le faltan: leídos a RAM normal (no mapeados) van a memoria
                // fijada ("pinned") y suben al doble de velocidad; llama.cpp lo recomienda con este reparto.  Si el
                // modelo ocupa más de media RAM se lee con E/S directa: no pasa por la caché de disco del sistema (que
                // si no lo duplicaría en la RAM) y va a la velocidad del SSD.
                if (!p.mapeado && carga == "auto")
                    p.mp.load_mode = (double) a_cargar > (double) e.ram_total * 0.5 ? LLAMA_LOAD_MODE_DIRECT_IO : LLAMA_LOAD_MODE_NONE;
                p.modo = "Trunk on the GPU, experts in RAM, expert cache in VRAM";
                // 📖 Leer el prompt: la caché de expertos solo trabaja con lotes de hasta 32 tokens; con más, llama.cpp
                // sube a la GPU los expertos de cada capa en cada pasada.  Con lotes de 2048 tokens en vez de 512 eso
                // pasa 4 veces menos (llama.cpp recomienda -ub 2048 para MoE con expertos en la RAM).  Se usa si el
                // cálculo extra no se come más del 30% de la VRAM que queda para la caché.
                if (o.lote <= 0) {
                    const uint64_t sobra0 = md.gpu_libre > md.gpu_usado + margen ? md.gpu_libre - md.gpu_usado - margen : 0;
                    for (uint32_t ub : {2048u, 1024u}) {
                        llama_context_params cp2 = p.cp;
                        cp2.n_ubatch = ub;
                        cp2.n_batch = std::max<uint32_t>(cp2.n_batch, ub);
                        const Medida m2 = medir(m, p.mp, cp2, margen);
                        if (!m2.ok || !m2.cabe) continue;
                        const uint64_t extra = m2.gpu_usado > md.gpu_usado ? m2.gpu_usado - md.gpu_usado : 0;
                        if (extra * 10 <= sobra0 * 3) {
                            p.cp = cp2;
                            md = m2;
                            break;
                        }
                    }
                }
                p.p_min = 0.75f;  // aquí cada token de más en el lote despierta otros expertos: solo borradores seguros
                const uint64_t sobra = md.gpu_libre > md.gpu_usado + margen ? md.gpu_libre - md.gpu_usado - margen : 0;
                if (sobra >= (256ull << 20)) {
                    p.cp.moe_cache_size = (size_t) std::min<uint64_t>(sobra, m.bytes_expertos);
                    p.cp.moe_cache_cpu_share = reparto_cpu(e, p.mapeado);
                }
                p.gpu_pesos = md.gpu_pesos;
                p.gpu_kv = md.gpu_kv;
                p.gpu_calculo = md.gpu_calculo;
                p.gpu_cache = p.cp.moe_cache_size;
                p.gpu_libre = md.gpu_libre;
                p.ram_pesos = md.host_pesos;
                p.ram_kv = md.host_kv;
                p.ok = true;
            } else {
                p.overrides.clear();
                p.mp.tensor_buft_overrides = nullptr;
            }
        }
        // Denso, o el tronco del MoE no cabe: llama.cpp ajusta capas y expertos a la VRAM (--fit).  (No si lo ejecuta el
        // motor propio, que reparte a su manera.)
        if (!hecho && g_sin_medir_llama) {
            p.modo = "the own engine splits it";
        } else if (!hecho) {
            p.overrides.assign(llama_max_tensor_buft_overrides(), {nullptr, nullptr});
            p.reparto.assign(llama_max_devices(), 0.0f);
            std::vector<size_t> margenes(llama_max_devices(), (size_t) margen);
            p.mp.n_gpu_layers = -1;
            p.mp.tensor_buft_overrides = nullptr;
            g_silenciar_llama = true;
            auto st = common_fit_params({ruta_txt(m.archivos.at(0))}, &p.mp, &p.cp, p.reparto.data(),
                                        p.overrides.data(), margenes.data(), 2048, nullptr, GGML_LOG_LEVEL_ERROR);
            if (st == COMMON_PARAMS_FIT_STATUS_ERROR && p.cp.type_k != GGML_TYPE_F16) {  // KV en 8 bits no admitido
                p.cp.type_k = p.cp.type_v = GGML_TYPE_F16;
                p.mp.n_gpu_layers = -1;
                p.mp.tensor_buft_overrides = nullptr;
                std::fill(p.overrides.begin(), p.overrides.end(), llama_model_tensor_buft_override{nullptr, nullptr});
                st = common_fit_params({ruta_txt(m.archivos.at(0))}, &p.mp, &p.cp, p.reparto.data(),
                                       p.overrides.data(), margenes.data(), 2048, nullptr, GGML_LOG_LEVEL_ERROR);
            }
            g_silenciar_llama = false;
            if (st == COMMON_PARAMS_FIT_STATUS_ERROR) {
                p.avisos.push_back("llama.cpp couldn't read the model to split it");
                p.mp.n_gpu_layers = 0;
            } else if (st == COMMON_PARAMS_FIT_STATUS_FAILURE) {
                p.avisos.push_back("not even one layer fits on the GPU: the CPU will be used");
                p.mp.n_gpu_layers = 0;
            }
            // Recorta la lista a lo que fit rellenó (termina en pattern == nullptr).
            size_t n = 0;
            while (n < p.overrides.size() && p.overrides[n].pattern != nullptr) ++n;
            p.overrides.resize(n);
            cerrar_overrides(p);
            p.mp.tensor_split = p.reparto.data();
            const Medida md = medir(m, p.mp, p.cp, margen);
            p.ok = md.ok;
            if (!md.ok) p.avisos.push_back("couldn't measure: " + md.error);
            p.gpu_pesos = md.gpu_pesos;
            p.gpu_kv = md.gpu_kv;
            p.gpu_calculo = md.gpu_calculo;
            p.gpu_libre = md.gpu_libre;
            p.ram_pesos = md.host_pesos;
            p.ram_kv = md.host_kv;
            p.expertos_en_ram = m.es_moe() && n > 0;
            if (p.mp.n_gpu_layers == 0) p.modo = "CPU only";
            else if (n == 0 && md.host_pesos < (uint64_t) 2e9) p.modo = "all on the GPU";
            else p.modo = m.es_moe() ? "experts split between GPU and RAM" : "layers split between GPU and RAM";
            if (m.es_moe() && p.expertos_en_ram && !e.memoria_unificada) {
                const uint64_t sobra = md.gpu_libre > md.gpu_usado + margen ? md.gpu_libre - md.gpu_usado - margen : 0;
                if (sobra >= (256ull << 20)) {
                    p.cp.moe_cache_size = (size_t) sobra;
                    p.cp.moe_cache_cpu_share = reparto_cpu(e, p.mapeado);
                    p.gpu_cache = sobra;
                }
            }
        }
    }

    // n-gramas con expertos en la RAM y GPU: un lote de 32 tokens o más hace que llama.cpp suba los expertos a la GPU
    // (op_offload), y eso cuesta más que lo que se gana; por debajo los calcula la CPU a la velocidad de la RAM.
    if (p.expertos_en_ram && p.mp.n_gpu_layers != 0 && !e.gpus.empty() && !o.forzar_cpu) {
        p.ngram_max = 30;
        p.ngram_min = 12;
    }
    fijar_salidas();

    // Lo que no cabe en la RAM libre (dejando 2 GB al sistema) vendrá del SSD.
    const uint64_t ram_util = e.ram_libre > (uint64_t) 2e9 ? e.ram_libre - (uint64_t) 2e9 : 0;
    const uint64_t host = p.ram_pesos + p.ram_kv;
    p.desde_ssd = host > ram_util ? host - ram_util : 0;
    if (e.memoria_unificada) p.desde_ssd = m.bytes_total > ram_util ? m.bytes_total - ram_util : 0;

    // ⏱️ Estimación muy aproximada (lectura de pesos por token).
    double bw_gpu = 0;
    for (const auto & g : e.gpus) bw_gpu = std::max(bw_gpu, g.ancho_banda * 1e9);
    if (o.forzar_cpu) bw_gpu = 0;
    const double bw_ram = (e.ram_gbs > 0 ? e.ram_gbs : 40.0) * 1e9, bw_ssd = 2.5e9;
    const double bw_enlace = (e.enlace_min() > 0 ? e.enlace_min() : 12.0) * 1e9;
    double t = 0;
    const double total_pesos = std::max<double>(1, (double) (m.bytes_total - m.bytes_tablas));
    const double frac_ssd = host > 0 ? (double) p.desde_ssd / (double) host : 0;
    if (m.es_moe() && p.expertos_en_ram) {
        const double activos_exp = (double) m.bytes_expertos * m.expertos_usados / std::max(1, m.expertos);
        const double h = aciertos_cache((double) p.gpu_cache / std::max<double>(1, (double) m.bytes_expertos));
        const double denso_gpu = std::min<double>((double) p.gpu_pesos, (double) m.bytes_densos());
        t += bw_gpu > 0 ? (denso_gpu + activos_exp * h) / bw_gpu : 0;
        const double fallos = activos_exp * (1 - h) + std::max(0.0, (double) m.bytes_densos() - denso_gpu);
        // Los fallos los calcula la CPU (a la velocidad de la RAM) o se suben por la conexión a la GPU.
        const double share = p.cp.moe_cache_cpu_share;
        const double bw_fallo = bw_gpu > 0 ? 1.0 / (share / bw_ram + (1 - share) / bw_enlace) : bw_ram;
        t += fallos * (1 - frac_ssd) / bw_fallo + fallos * frac_ssd / bw_ssd;
    } else {
        const double activos = (double) m.bytes_activos();
        const double f_gpu = std::clamp((double) p.gpu_pesos / total_pesos, 0.0, 1.0);
        if (bw_gpu > 0) t += activos * f_gpu / bw_gpu;
        t += activos * (1 - f_gpu) * (1 - frac_ssd) / bw_ram + activos * (1 - f_gpu) * frac_ssd / bw_ssd;
    }
    p.tok_s = t > 0 ? 0.6 / t : 0;

    if (p.desde_ssd > 0)
        p.avisos.push_back(fmt("%s of the model don't fit in RAM and will be read from the SSD on every token: it will be slow.",
                               gb(p.desde_ssd).c_str()));
    return p;
}

inline void imprimir_plan(const InfoModelo & m, const Equipo & e, const Plan & p) {
    std::printf("\n%s👨‍🍳 Kitchen plan%s · %s\n", NEGRITA, RESET, p.modo.c_str());
    if (!e.gpus.empty() && p.mp.n_gpu_layers != 0) {
        std::string gpus;
        for (const auto & g : e.gpus) gpus += (gpus.empty() ? "" : " + ") + g.descripcion + " (" + g.backend + ")";
        std::printf("%s🍳 Cook      (GPU)%s %s: weights %s · KV %s · compute %s%s\n", NEGRITA, RESET, gpus.c_str(),
                    gb(p.gpu_pesos).c_str(), gb(p.gpu_kv).c_str(), gb(p.gpu_calculo).c_str(),
                    p.gpu_cache ? fmt(" · %sexpert cache %s%s", CIAN, gb(p.gpu_cache).c_str(), RESET).c_str() : "");
    } else {
        std::printf("%s🍳 Cook      (GPU)%s %s\n", NEGRITA, RESET,
                    e.gpus.empty() ? "no GPU it can use: the CPU cooks" : "not even one layer fits: the CPU cooks");
    }
    std::printf("%s🧑‍🍳 Helper    (RAM)%s %s%s in RAM%s (free now %s%s)\n", NEGRITA, RESET,
                p.expertos_en_ram ? "experts, weights and buffers: " : "weights and buffers: ", gb(p.ram_pesos + p.ram_kv).c_str(),
                p.mapeado ? " (mapped)" : "", gb(e.ram_libre).c_str(),
                e.ram_gbs > 0 ? fmt(", reads at %.0f GB/s", e.ram_gbs).c_str() : "");
    std::printf("%s🏃 Runner    (CPU)%s %s · %d threads%s\n", NEGRITA, RESET, e.cpu.c_str(), p.cp.n_threads,
                p.cp.moe_cache_cpu_share > 0
                    ? fmt(" · computes %.0f%% of the missing experts (link to the GPU: %.0f GB/s)",
                          p.cp.moe_cache_cpu_share * 100, e.enlace_min()).c_str()
                    : "");
    std::printf("%s🥫 Pantry    (SSD)%s %s%s\n", NEGRITA, RESET,
                p.desde_ssd ? fmt("%s%s are read from the SSD as they're used%s", AMARILLO, gb(p.desde_ssd).c_str(), RESET).c_str()
                            : "everything fits in memory; the SSD is only used when loading",
                m.bytes_tablas ? fmt(" · n-gram/Engram table of %s read by rows", gb(m.bytes_tablas).c_str()).c_str() : "");
    std::printf("%s⏱️  Estimate:%s ≈ %.1f tok/s (approximate) · context %u tokens%s%s\n", NEGRITA, RESET, p.tok_s,
                p.cp.n_ctx, p.cp.type_k == GGML_TYPE_Q8_0 ? " (8-bit K/V)" : "",
                p.cp.n_ubatch > 512 ? fmt(" · reads the prompt %u at a time out of %u", p.cp.n_ubatch, p.cp.n_ubatch).c_str() : "");
    if (const fs::path f = borrador::instalado(m); !f.empty())
        std::printf("%s⚡ Guesser:%s %s (with ik_llama.cpp and Cece Gigant Model Motor)\n", NEGRITA, RESET, borrador::leer(f).v2 ? "DFlash-2" : "DFlash");
    if (!p.tipos_esp.empty()) {
        std::string q;
        for (auto t : p.tipos_esp) {
            if (!q.empty()) q += " + ";
            if (t == COMMON_SPECULATIVE_TYPE_DRAFT_MTP)
                q += fmt("MTP head %s(%d tokens per step)", p.mtp_archivo.empty() ? "of the model " : "separate ", p.borrador);
            else q += "n-grams (repeats what's already written)";
        }
        std::printf("%s⚡ Speculative:%s %s\n", NEGRITA, RESET, q.c_str());
    }
    for (const auto & a : p.avisos) std::printf("   %s⚠ %s%s\n", AMARILLO, a.c_str(), RESET);
}

}  // namespace cece
