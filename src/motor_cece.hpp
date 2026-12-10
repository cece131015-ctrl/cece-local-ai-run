// motor_cece.hpp - el motor propio (nucleo/) con la misma forma que Motor (llama.cpp), para que el chat y el banco
// de pruebas funcionen igual con los dos:  --motor cece  |  --motor llama  |  (auto: el propio si sabe ese modelo).
#pragma once

#include "motor.hpp"

#include "../nucleo/src/charla/charla.hpp"
#include "hardware.hpp"
#include "lector_llama.hpp"

#include <memory>

namespace cece {

// ¿Sabe el motor propio ejecutar este modelo?
inline bool motor_cece_sabe(const InfoModelo & m) {
    return nucleo::arq_soportada(m.arch);
}

struct OpcionesCece {
    double ram_expertos_gb = 0;  // 0 = la mitad de la RAM libre
    bool adivino = true;
    int adivino_extra = 4;
    int gpu = -1;                // -1 automático (todas las dedicadas), -2 ninguna, -3 todas
    std::vector<int> gpus;       // una lista concreta (--gpu 0,1)
    double vram_gb = 0;          // 0 = automático
    bool perfil = true;          // recordar los expertos más usados de cada modelo
    int lote = 0;                // tokens por trozo al leer el prompt (0 = plan automático)
    bool especulativa = true;    // comprobar de golpe lo que ya se escribió antes (n-gramas)
    int borrador = 6;
    std::string leer = "auto";   // 🔀 quién lee el prompt: llama (llama.cpp) | cece (el propio) | auto (el más rápido)
};

class MotorCece {
  public:
    Muestreo muestreo;

    uint32_t contexto() const { return ch_ ? (uint32_t) ch_->contexto() : 0; }
    bool especulativa() const { return espec_; }
    const std::string & aviso_especulativa() const { return aviso_; }
    std::string descripcion() const { return ch_ ? ch_->descripcion() : ""; }

    bool cargar(const InfoModelo & m, Plan & p, std::string & err, const OpcionesCece & oc = {}) {
        try {
            nucleo::OpcionesCharla o;
            o.contexto = (int) p.cp.n_ctx;
            o.hilos = p.cp.n_threads > 0 ? p.cp.n_threads : 0;
            o.ram_expertos_gb = oc.ram_expertos_gb;
            o.adivino = oc.adivino;
            o.adivino_extra = oc.adivino_extra;
            o.gpu = oc.gpu;
            o.gpus = oc.gpus;
            o.vram_gb = oc.vram_gb;
            o.trozo_prompt = oc.lote;
            o.especulativa = oc.especulativa;
            o.borrador = oc.borrador;
            espec_ = oc.especulativa;
            // Perfil de expertos de este modelo (#477): qué expertos usa más, para tenerlos listos la próxima vez.
            if (oc.perfil) o.perfil = carpeta_datos() / "perfiles" / (m.archivos.at(0).stem().string() + ".perfil");
            ch_ = std::make_unique<nucleo::Charla>(m.archivos.at(0), o);
            if (!ch_->aviso_gpu().empty()) aviso_ = "gráfica: " + ch_->aviso_gpu() + " (sigo en la CPU)";
            preparar_lector(m, p, oc);
            rehacer_muestreo();
            return true;
        } catch (const std::exception & e) {
            err = std::string("motor propio: ") + e.what();
            return false;
        }
    }

    void rehacer_muestreo() {
        if (!ch_) return;
        nucleo::MuestreoCharla & s = ch_->muestreo;
        s.temp = muestreo.temp;
        s.top_p = muestreo.top_p;
        s.top_k = muestreo.top_k;
        s.min_p = muestreo.min_p;
        s.repeticion = muestreo.repeticion;
        s.semilla = muestreo.semilla;
        s.ignorar_fin = muestreo.ignorar_fin;
    }

    Respuesta responder(const std::vector<Mensaje> & mensajes, const std::string & sistema, const NivelPensar & nivel,
                        int max_tokens, int & olvidados) {
        Respuesta r;
        std::vector<nucleo::MensajeCharla> h;
        for (const auto & m : mensajes) h.push_back({m.rol, m.texto, m.razonamiento});
        nucleo::PensarCharla pz;
        pz.activo = nivel.activo();
        pz.presupuesto = nivel.presupuesto();
        pz.repasos = nivel.repasos();
        if (const char * e = nivel.esfuerzo()) pz.esfuerzo = e;
        if (nivel.xmax()) pz.instruccion = NivelPensar::kInstruccionXmax;
        pz.texto_repaso = NivelPensar::kRepaso;
        bool en_razon = false;
        g_parar = false;
        g_generando = true;
        const nucleo::ResultadoCharla x = ch_->responder(h, sistema, pz, max_tokens, olvidados, [&](const std::string & s, bool razon) {
            if (razon) {
                if (!en_razon) { std::printf("%s💭 ", TENUE); en_razon = true; }
                std::printf("%s%s", TENUE, s.c_str());
            } else {
                if (en_razon) { std::printf("%s\n\n", RESET); en_razon = false; }
                std::printf("%s", s.c_str());
            }
            std::fflush(stdout);
            return !g_parar.load();
        });
        if (en_razon) std::printf("%s", RESET);
        g_generando = false;
        r.texto = recortar(x.texto);
        r.razonamiento = recortar(x.razonamiento);
        r.error = x.error;
        r.tokens = x.tokens;
        r.olvidados = x.olvidados;
        r.leidos = x.leidos;
        r.reutilizados = x.reutilizados;
        r.tok_s = x.tok_s;
        r.lectura_tok_s = x.lectura_tok_s;
        r.segundos = x.segundos;
        r.parada = x.parada;
        r.razon_recortada = x.razon_recortada;
        r.tokens_razon = x.tokens_razon;
        r.repasos = x.repasos;
        r.propuestos = x.propuestos;
        r.aceptados = x.aceptados;
        apuntar_lectura(x);
        r.lector = x.lector_externo ? "llama.cpp" : "cece";
        return r;
    }

    Respuesta medir(int n_prompt, int n_gen, bool) {
        if (lector_) lector_->reiniciar();  // el banco mide la lectura entera cada vez
        const nucleo::ResultadoCharla x = ch_->medir(n_prompt, n_gen);
        apuntar_lectura(x);
        Respuesta r;
        r.lector = x.lector_externo ? "llama.cpp" : "cece";
        r.tokens = x.tokens;
        r.tok_s = x.tok_s;
        r.leidos = x.leidos;
        r.lectura_tok_s = x.lectura_tok_s;
        r.segundos = x.segundos;
        r.huella = x.huella;
        r.propuestos = x.propuestos;
        r.aceptados = x.aceptados;
        return r;
    }

    bool tiene_expertos() const { return ch_ && ch_->tiene_expertos(); }
    bool usa_cocina() const { return ch_ && ch_->cocina(); }

    std::string estadisticas() const {
        if (!ch_) return "";
        std::string r = ch_->cocina() ? ch_->cocina()->estadisticas().resumen() : "";
        const std::string adiv = ch_->resumen_adivino();
        if (!adiv.empty()) r += (r.empty() ? "" : " · ") + adiv;
        for (const auto & c : ch_->cocineros())
            r += fmt("%sgráfica %s: %llu envíos, %.0f ms calculando, %.1f MB subidos", r.empty() ? "" : " · ", c->gpu().nombre.c_str(),
                     (unsigned long long) c->est.envios, c->est.ms_esperando, c->est.bytes_subidos / 1048576.0);
        return r;
    }

    // ⚡ El contexto del chat se guarda en disco (K/V y estado recurrente): al continuarlo no se vuelve a leer.
    std::string huella_estado() const { return ch_ ? "cece-" + ch_->huella() : "cece"; }
    bool guardar_estado(const fs::path & f) { return ch_ && ch_->guardar_estado(f); }
    size_t cargar_estado(const fs::path & f) { return ch_ ? ch_->cargar_estado(f) : 0; }

    // 🔀 Motor mixto: quién lee el prompt ("llama", "cece" o "auto") y por qué no se usa llama.cpp si se pidió.
    const std::string & modo_lectura() const { return modo_leer_; }
    const std::string & aviso_lectura() const { return aviso_leer_; }
    double velocidad_lectura_llama() const { return vel_llama_; }
    double velocidad_lectura_cece() const { return vel_cece_; }

  private:
    std::unique_ptr<nucleo::Charla> ch_;
    std::string aviso_;
    bool espec_ = true;
    std::unique_ptr<LectorLlama> lector_;
    std::string modo_leer_ = "cece", aviso_leer_;
    double vel_llama_ = 0, vel_cece_ = 0;  // tok/s medidos al leer prompts (media móvil)
    int lecturas_ = 0, fallos_lector_ = 0;

    void preparar_lector(const InfoModelo & m, const Plan & p, const OpcionesCece & oc) {
        lector_.reset();
        modo_leer_ = "cece";
        aviso_leer_.clear();
        if (oc.leer == "cece") return;
        const bool forzado = oc.leer == "llama";
        uint64_t ram_total = 0, ram_libre = 0;
        leer_ram(ram_total, ram_libre);
        std::string por_que;
        if (ch_->recurrente()) por_que = "el modelo tiene capas recurrentes";
        else if (!lector_llama_sabe(m.arch)) por_que = "esta arquitectura (" + m.arch + ") aún no pasa su memoria entre motores";
        else if (!forzado && ram_libre > 0 && (double) m.bytes_total > (double) ram_libre * 0.9)
            por_que = "el modelo no cabe entero en la RAM libre (leería el disco en cada prompt)";
        if (!por_que.empty()) {
            if (forzado) aviso_leer_ = "--leer llama: " + por_que + "; lee el motor propio";
            return;
        }
        // Reordenar los pesos para la CPU (como hace llama.cpp) solo si sobra RAM para la copia.
        const bool reordenar = ram_libre == 0 || (double) m.bytes_total * 2.2 < (double) ram_libre;
        auto l = std::make_unique<LectorLlama>();
        std::string err;
        if (!l->abrir(m.archivos.at(0), ch_->contexto(), p.cp.n_threads_batch > 0 ? p.cp.n_threads_batch : p.cp.n_threads, reordenar, err)) {
            if (forzado) aviso_leer_ = "--leer llama: " + err + "; lee el motor propio";
            return;
        }
        lector_ = std::move(l);
        modo_leer_ = forzado ? "llama" : "auto";
        ch_->usar_lector([this](const std::vector<int32_t> & pr, int desde, int hasta, nucleo::Estado & st) {
            if (modo_leer_ == "cece") return false;
            if (modo_leer_ == "auto" && vel_llama_ > 0 && vel_cece_ > 0) {
                // Lee el más rápido; cada 12 lecturas prueba el otro por si ha cambiado (gráfica, prompts largos...).
                const bool llama_mejor = vel_llama_ >= vel_cece_;
                const bool probar = ++lecturas_ % 12 == 0;
                if (llama_mejor == probar) return false;
            } else if (modo_leer_ == "auto" && vel_llama_ > 0 && vel_cece_ == 0 && hasta - desde >= 64) {
                return false;  // segunda lectura larga: la hace el propio para poder comparar
            }
            if (lector_->leer(pr, desde, hasta, st)) { fallos_lector_ = 0; return true; }
            // No pudo (formato inesperado, sin sitio...): lee el propio; tras 3 fallos seguidos se deja de intentar.
            aviso_leer_ = "llama.cpp no pudo leer el prompt (" + lector_->motivo() + "): lee el motor propio";
            if (std::getenv("CECE_DEPURAR")) std::fprintf(stderr, "[lector] %s\n", aviso_leer_.c_str());
            if (++fallos_lector_ >= 3) modo_leer_ = "cece";
            return false;
        }, 16);
    }

    void apuntar_lectura(const nucleo::ResultadoCharla & x) {
        if (x.leidos < 16) return;
        auto media = [](double & v, double nuevo) { v = v > 0 ? v * 0.6 + nuevo * 0.4 : nuevo; };
        if (x.lector_externo) { if (lector_ && lector_->tok_s() > 0) media(vel_llama_, lector_->tok_s()); }
        else if (lector_ && x.lectura_tok_s > 0) media(vel_cece_, x.lectura_tok_s);
    }
};

}  // namespace cece
