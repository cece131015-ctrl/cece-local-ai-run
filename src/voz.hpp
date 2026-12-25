// voz.hpp - 🎤🔊 Hablar con la IA: tu voz a texto y el texto a voz, en este equipo y sin conexión.
//
// Escucha Qwen3-ASR 0.6B (Alibaba, Apache 2.0) y habla Kokoro 82M (hexgrad, Apache 2.0), con los GGUF oficiales de llama.cpp.
// Van con el mismo motor que lo demás y solo con el procesador: la gráfica es para el modelo con el que hablas.  Se abren con
// la primera frase y se cierran tras un rato sin usarlos.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "catalogo.hpp"
#include "fonemas.hpp"

#include "chat.h"
#include "common.h"
#include "llama.h"
#include "mtmd-helper.h"
#include "mtmd.h"

namespace cece::voz {

struct Pieza { const char * repo; const char * archivo; double mb; };
inline const Pieza kOir[2] = {{"ggml-org/Qwen3-ASR-0.6B-GGUF", "Qwen3-ASR-0.6B-Q8_0.gguf", 805}, {"ggml-org/Qwen3-ASR-0.6B-GGUF", "mmproj-Qwen3-ASR-0.6B-Q8_0.gguf", 214}};
inline const Pieza kDecir[2] = {{"ggml-org/Kokoro-82M-GGUF", "Kokoro-82M-F32.gguf", 62}, {"ggml-org/Kokoro-82M-GGUF", "mmproj-Kokoro-82M-F16.gguf", 209}};

inline fs::path carpeta() { return carpeta_datos() / "voz"; }
inline bool instalada(const Pieza (&p)[2]) {
    std::error_code ec;
    for (const auto & x : p) if (!fs::exists(carpeta() / x.archivo, ec)) return false;
    return true;
}
inline std::string prueba() { const char * e = std::getenv("CECE_PRUEBA_VOZ"); return e ? e : ""; }  // (pruebas: sin modelos)
inline double mb_que_faltan() {
    double r = 0;
    std::error_code ec;
    for (const auto * p : {kOir, kDecir}) for (int i = 0; i < 2; ++i) if (!fs::exists(carpeta() / p[i].archivo, ec)) r += p[i].mb;
    return r;
}

// Cuánto hay ya en el disco, de 0 a 100 (también lo que está a medias).
inline double avance() {
    double hay = 0, todo = 0;
    for (const auto * p : {kOir, kDecir})
        for (int i = 0; i < 2; ++i) {
            std::error_code ec, ec2;
            const fs::path f = carpeta() / p[i].archivo;
            todo += p[i].mb;
            if (fs::exists(f, ec)) { hay += p[i].mb; continue; }
            const uint64_t b = fs::file_size(ruta(ruta_txt(f) + ".part"), ec2);
            if (!ec2) hay += std::min(p[i].mb, (double) b / 1e6);
        }
    return todo > 0 ? 100 * hay / todo : 0;
}

inline bool instalar(std::string & err) {
    for (const auto * p : {kDecir, kOir}) {
        std::vector<ArchivoRepo> hay;
        for (int i = 0; i < 2; ++i) {
            const fs::path destino = carpeta() / p[i].archivo;
            std::error_code ec;
            if (fs::exists(destino, ec)) continue;
            if (hay.empty() && !hf_archivos(p[i].repo, hay, err)) return false;
            const uint64_t bytes = bytes_en(hay, p[i].archivo);
            if (bytes == 0) { err = std::string(p[i].archivo) + " isn't in " + p[i].repo + " any more"; return false; }
            std::printf("⬇ %s (%s)\n", p[i].archivo, gb(bytes).c_str());
            std::fflush(stdout);
            if (!descargar(p[i].repo, p[i].archivo, destino, bytes, err)) return false;
        }
    }
    return true;
}

// Un modelo con su parte de sonido, abiertos solo con el procesador.
struct Abierto {
    llama_model * m = nullptr;
    llama_context * c = nullptr;
    mtmd_context * s = nullptr;
    common_chat_templates_ptr plantilla;
    std::chrono::steady_clock::time_point usado;

    ~Abierto() { cerrar(); }
    void cerrar() {
        plantilla.reset();
        if (s) mtmd_free(s);
        if (c) llama_free(c);
        if (m) llama_model_free(m);
        s = nullptr; c = nullptr; m = nullptr;
    }
    static int hilos() { return std::clamp((int) std::thread::hardware_concurrency() / 2, 1, 8); }
    bool abrir(const Pieza (&p)[2], uint32_t n_ctx, bool habla, std::string & err) {
        usado = std::chrono::steady_clock::now();
        if (s) return true;
        if (!instalada(p)) { err = "the voice isn't installed: cece voice install"; return false; }
        static ggml_backend_dev_t ninguna[] = {nullptr};
        llama_model_params mp = llama_model_default_params();
        mp.devices = ninguna;
        mp.n_gpu_layers = 0;
        m = llama_model_load_from_file(ruta_txt(carpeta() / p[0].archivo).c_str(), mp);
        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = n_ctx;
        cp.n_batch = cp.n_ubatch = 512;
        cp.n_threads = cp.n_threads_batch = hilos();
        cp.offload_kqv = cp.op_offload = false;
        cp.embeddings = habla;
        cp.no_perf = true;
        if (m) c = llama_init_from_model(m, cp);
        if (c) {
            mtmd_context_params vp = mtmd_context_params_default();
            vp.use_gpu = false;
            vp.n_threads = hilos();
            vp.print_timings = false;
            vp.warmup = false;
            s = mtmd_init_from_file(ruta_txt(carpeta() / p[1].archivo).c_str(), m, vp);
        }
        if (s && (habla ? mtmd_gen_audio_get_info(s).type != MTMD_GEN_AUDIO_TYPE_NONE : mtmd_support_audio(s))) {
            try { plantilla = common_chat_templates_init(m, ""); } catch (const std::exception &) {}
            if (plantilla) return true;
        }
        cerrar();
        err = std::string("couldn't open ") + p[0].archivo + " (not enough free memory, or a broken download: delete " + ruta_txt(carpeta()) + " and install the voice again)";
        return false;
    }
};

// ------------------------------------------------------------------ 🎤 escuchar
struct Oido { std::string texto, idioma, error; double dura = 0, tardo = 0; };

// Lo que escribe el modelo: «language Spanish<asr_text>Hola.»
inline void entender(const std::string & dicho, std::string & texto, std::string & idioma) {
    std::string t = dicho;
    if (const size_t k = t.find("<asr_text>"); k != std::string::npos) {
        std::string i = recortar(t.substr(0, k));
        if (empieza(minus(i), "language ")) idioma = recortar(i.substr(9));
        t = t.substr(k + 10);
    }
    for (size_t a; (a = t.find("<|")) != std::string::npos;) {
        const size_t b = t.find("|>", a);
        t = t.substr(0, a) + (b == std::string::npos ? "" : t.substr(b + 2));
    }
    t = recortar(t);
    bool algo = false;
    for (unsigned char x : t) algo = algo || std::isalnum(x) || x >= 0xC3;
    texto = algo && minus(idioma) != "none" ? t : "";
}

// ¿Hay alguien hablando?  Lo más fuerte que suena durante una décima de segundo.
inline float volumen(const float * x, size_t n, size_t tramo) {
    float mejor = 0;
    for (size_t i = 0; i < n; i += tramo) {
        double e = 0;
        const size_t f = std::min(n, i + tramo);
        for (size_t k = i; k < f; ++k) e += (double) x[k] * x[k];
        mejor = std::max(mejor, (float) std::sqrt(e / (double) (f - i)));
    }
    return mejor;
}

class Escucha {
  public:
    // `audio`: un archivo entero (WAV, MP3 o FLAC).  `pista`: nombres que pueden salir, para escribirlos bien.
    Oido oir(const std::string & audio, const std::string & pista = "", const std::function<bool()> & seguir = {}) {
        std::lock_guard<std::mutex> l(mu_);
        Oido r;
        const auto t0 = std::chrono::steady_clock::now();
        if (!a_.abrir(kOir, 2048, false, r.error)) return r;
        const mtmd_helper_bitmap_wrapper w = mtmd_helper_bitmap_init_from_buf(a_.s, (const unsigned char *) audio.data(), audio.size(), false, mtmd_helper_init_opt_default());
        const std::unique_ptr<mtmd_bitmap, void (*)(mtmd_bitmap *)> suelta(w.bitmap, [](mtmd_bitmap * b) { if (b) mtmd_bitmap_free(b); });
        if (!w.bitmap || !mtmd_bitmap_is_audio(w.bitmap)) { r.error = "that isn't a sound I can read (WAV, MP3 or FLAC)"; return r; }
        const float * x = (const float *) mtmd_bitmap_get_data(w.bitmap);
        const size_t n = mtmd_bitmap_get_n_bytes(w.bitmap) / sizeof(float);
        const size_t s = (size_t) std::max(8000, mtmd_get_audio_sample_rate(a_.s));
        r.dura = (double) n / (double) s;
        for (size_t i = 0; i < n;) {  // de 30 en 30 segundos, cortando donde menos suena
            size_t f = std::min(n, i + 30 * s);
            if (f < n) {
                size_t mejor = f;
                float menos = 1e9f;
                for (size_t k = f - 6 * s; k + s / 5 < f; k += s / 10)
                    if (const float v = volumen(x + k, s / 5, s / 5); v < menos) { menos = v; mejor = k + s / 10; }
                f = mejor;
            }
            if (f - i >= s / 4 && volumen(x + i, f - i, s / 10) > 0.003f) {
                std::string t;
                if (!trozo(x + i, f - i, (double) (f - i) / (double) s, pista, t, r)) return r;
                if (!t.empty()) r.texto += (r.texto.empty() ? "" : " ") + t;
            }
            i = f;
            if (seguir && !seguir()) break;
        }
        a_.usado = std::chrono::steady_clock::now();
        r.tardo = std::chrono::duration<double>(a_.usado - t0).count();
        return r;
    }
    bool calentar(std::string & err) { std::lock_guard<std::mutex> l(mu_); return a_.abrir(kOir, 2048, false, err); }
    void soltar(std::chrono::seconds sin_usar) {
        std::unique_lock<std::mutex> l(mu_, std::try_to_lock);
        if (l && a_.s && std::chrono::steady_clock::now() - a_.usado >= sin_usar) a_.cerrar();
    }

  private:
    std::mutex mu_;
    Abierto a_;

    bool trozo(const float * x, size_t n, double seg, const std::string & pista, std::string & texto, Oido & r) {
        const common_chat_prompt_preset como = common_chat_get_asr_prompt(a_.plantilla.get(), "", seg, pista);
        common_chat_templates_inputs en;
        const auto mete = [&](const char * rol, const std::string & t) { common_chat_msg m; m.role = rol; m.content = t; en.messages.push_back(m); };
        if (!como.system.empty()) mete("system", como.system);
        mete("user", como.media_first ? mtmd_get_marker(a_.s) + como.user : como.user + mtmd_get_marker(a_.s));
        en.add_generation_prompt = true;
        std::string p;
        try { p = common_chat_templates_apply(a_.plantilla.get(), en).prompt.str(); } catch (const std::exception & e) { r.error = e.what(); return false; }
        mtmd_bitmap * b = mtmd_bitmap_init_from_audio(n, x);
        mtmd_input_chunks * trozos = mtmd_input_chunks_init();
        const mtmd_input_text entrada{p.c_str(), p.size(), true, true};
        const mtmd_bitmap * bs[] = {b};
        llama_memory_clear(llama_get_memory(a_.c), true);
        llama_pos pos = 0;
        const bool bien = b && mtmd_tokenize(a_.s, trozos, &entrada, bs, 1) == 0 &&
                          mtmd_helper_eval_chunks(a_.s, a_.c, trozos, 0, 0, (int32_t) llama_n_batch(a_.c), true, &pos) == 0;
        mtmd_input_chunks_free(trozos);
        if (b) mtmd_bitmap_free(b);
        if (!bien) { r.error = "the model couldn't listen to it"; return false; }
        const llama_vocab * v = llama_model_get_vocab(a_.m);
        const std::unique_ptr<llama_sampler, void (*)(llama_sampler *)> elige(llama_sampler_init_greedy(), llama_sampler_free);
        const int tope = std::min((int) llama_n_ctx(a_.c) - (int) pos - 1, 40 + (int) (seg * 14));  // (nadie habla más deprisa: si sigue, se repite)
        std::string dicho;
        common_batch lote(a_.c);
        for (int i = 0; i < tope; ++i) {
            const llama_token t = llama_sampler_sample(elige.get(), a_.c, -1);
            if (llama_vocab_is_eog(v, t)) break;
            dicho += common_token_to_piece(v, t, true);
            lote.clear();
            lote.add(t, pos++, 0, true);
            if (llama_process(a_.c, LLAMA_PROCESS_TYPE_DECODE, lote.get()) != 0) break;
        }
        entender(dicho, texto, r.idioma);
        return true;
    }
};

// ------------------------------------------------------------------ 🔊 hablar
struct Dicho { std::string wav, error, idioma, voz; double dura = 0, tardo = 0; bool no_se = false; };  // no_se: en un idioma que esta voz no habla

class Habla {
  public:
    // `idioma`: «es» o «en»; vacío, el del texto.  `voz`: «mujer», «hombre» o el nombre de una de las suyas.
    Dicho decir(const std::string & escrito, const std::string & idioma = "", const std::string & voz = "", float ritmo = 1.0f) {
        std::lock_guard<std::mutex> l(mu_);
        Dicho r;
        const auto t0 = std::chrono::steady_clock::now();
        const std::string texto = para_decir(escrito);
        const std::string i = idioma_de(texto);
        r.idioma = i == "es" || i == "en" ? i : i == "?" ? (!ultimo_.empty() ? ultimo_ : empieza(idioma, "es") ? "es" : "en") : "";
        if (r.idioma.empty()) { r.no_se = true; r.error = "this voice only speaks Spanish and English"; return r; }
        if (i != "?") ultimo_ = i;
        if (!a_.abrir(kDecir, 512, true, r.error)) return r;
        const bool es = r.idioma == "es", hombre = voz == "hombre" || voz == "man";
        r.voz = voz.size() > 3 && voz[2] == '_' ? voz : es ? (hombre ? "em_alex" : "ef_dora") : hombre ? "am_michael" : "af_heart";
        std::string sonidos;
        if (es) sonidos = fonemas_es(texto);
        else try {
            sonidos = common_chat_get_tts_prompt(a_.plantilla.get(), texto, "en-us", r.voz, [&](const std::string & p) {
                char b[512];
                return mtmd_gen_audio_g2p(a_.s, p.c_str(), b, sizeof(b)) > 0 ? std::string(b) : std::string();
            });
        } catch (const std::exception & e) { r.error = e.what(); return r; }
        if (recortar(sonidos).empty()) {  // nada que decir (solo signos o código), o un modelo sin su paso de inglés
            if (!es && !recortar(texto).empty()) { r.no_se = true; r.error = "this voice only speaks Spanish here"; }
            return r;
        }
        mtmd_helper::gen_audio g;
        g.init(a_.c, a_.s);
        mtmd_helper::gen_audio::inp p;
        p.set_prompt(sonidos);
        p.set_speaker_ref(mtmd::bitmap_ptr(mtmd_gen_audio_get_voice(a_.s, r.voz.c_str())));
        p.data.speed = std::clamp(ritmo, 0.6f, 1.8f);
        p.data.seed = 7;
        p.data.out_type = MTMD_HELPER_GEN_AUDIO_OUTTYPE_WAV;
        if (!p.speaker_ref_ptr) { r.error = "there's no voice «" + r.voz + "»"; return r; }
        llama_memory_t mem = llama_get_memory(a_.c);
        if (mem) llama_memory_clear(mem, true);
        int queda = g.valid() && g.set_input(p.get()) == 0 ? 1 : -1;
        while (queda > 0) queda = g.step_prompt((int32_t) llama_n_batch(a_.c));
        const float * h = nullptr;
        bool fin = false;
        int32_t hz = 0;
        const char * d = nullptr;
        size_t n = 0;
        int64_t muestras = 0;
        if (queda < 0 || g.step_gen(LLAMA_TOKEN_NULL, nullptr, &h, &fin) != 0 || g.get_output(&hz, &d, &n, &muestras) != 0 || n == 0) { r.error = "the voice failed"; return r; }
        r.wav.assign(d, n);
        r.dura = hz > 0 ? (double) muestras / hz : 0;
        a_.usado = std::chrono::steady_clock::now();
        r.tardo = std::chrono::duration<double>(a_.usado - t0).count();
        return r;
    }
    bool calentar(std::string & err) { std::lock_guard<std::mutex> l(mu_); return a_.abrir(kDecir, 512, true, err); }
    void soltar(std::chrono::seconds sin_usar) {
        std::unique_lock<std::mutex> l(mu_, std::try_to_lock);
        if (l && a_.s && std::chrono::steady_clock::now() - a_.usado >= sin_usar) a_.cerrar();
    }

  private:
    std::mutex mu_;
    Abierto a_;
    std::string ultimo_;
};

inline std::string pitido(double seg, int hz = 24000) {  // un WAV de prueba
    const uint32_t n = (uint32_t) (std::clamp(seg, 0.05, 30.0) * hz), bytes = n * 2;
    std::string w = "RIFF";
    const auto pon = [&](uint32_t x, int k) { for (int i = 0; i < k; ++i) w += (char) ((x >> (8 * i)) & 255); };
    pon(36 + bytes, 4); w += "WAVEfmt "; pon(16, 4); pon(1, 2); pon(1, 2); pon((uint32_t) hz, 4); pon((uint32_t) hz * 2, 4); pon(2, 2); pon(16, 2); w += "data"; pon(bytes, 4);
    for (uint32_t i = 0; i < n; ++i) pon((uint32_t) (uint16_t) (int16_t) (3000 * std::sin(i * 0.1152)), 2);
    return w;
}

}  // namespace cece::voz
