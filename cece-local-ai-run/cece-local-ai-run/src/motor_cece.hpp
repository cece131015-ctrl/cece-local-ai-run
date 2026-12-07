// motor_cece.hpp - el motor propio (nucleo/) con la misma forma que Motor (llama.cpp), para que el chat y el banco
// de pruebas funcionen igual con los dos:  --motor cece  |  --motor llama  |  (auto: el propio si sabe ese modelo).
#pragma once

#include "motor.hpp"

#include "../nucleo/src/charla/charla.hpp"

#include <memory>

namespace cece {

// ¿Sabe el motor propio ejecutar este modelo?
inline bool motor_cece_sabe(const InfoModelo & m) {
    return nucleo::arq_soportada(m.arch);
}

struct OpcionesCece {
    double ram_expertos_gb = 0;  // 0 = la mitad de la RAM libre
    bool adivino = true;
    int adivino_extra = 2;
    int gpu = -1;                // -1 automático (todas las dedicadas), -2 ninguna, -3 todas
    std::vector<int> gpus;       // una lista concreta (--gpu 0,1)
    double vram_gb = 0;          // 0 = automático
    bool perfil = true;          // recordar los expertos más usados de cada modelo
    int lote = 0;                // tokens por trozo al leer el prompt (0 = plan de Basalt automático)
    bool especulativa = true;    // comprobar de golpe lo que ya se escribió antes (n-gramas)
    int borrador = 6;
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
            // Perfil de expertos de este modelo (Strata #477): qué expertos usa más, para tenerlos listos la próxima vez.
            if (oc.perfil) o.perfil = carpeta_datos() / "perfiles" / (m.archivos.at(0).stem().string() + ".perfil");
            ch_ = std::make_unique<nucleo::Charla>(m.archivos.at(0), o);
            if (!ch_->aviso_gpu().empty()) aviso_ = "gráfica: " + ch_->aviso_gpu() + " (sigo en la CPU)";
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
        return r;
    }

    Respuesta medir(int n_prompt, int n_gen, bool) {
        const nucleo::ResultadoCharla x = ch_->medir(n_prompt, n_gen);
        Respuesta r;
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
        for (const auto & c : ch_->cocineros())
            r += fmt("%sgráfica %s: %llu envíos, %.0f ms calculando, %.1f MB subidos", r.empty() ? "" : " · ", c->gpu().nombre.c_str(),
                     (unsigned long long) c->est.envios, c->est.ms_esperando, c->est.bytes_subidos / 1048576.0);
        return r;
    }

    // ⚡ El contexto del chat se guarda en disco (K/V y estado recurrente): al continuarlo no se vuelve a leer.
    std::string huella_estado() const { return ch_ ? "cece-" + ch_->huella() : "cece"; }
    bool guardar_estado(const fs::path & f) { return ch_ && ch_->guardar_estado(f); }
    size_t cargar_estado(const fs::path & f) { return ch_ ? ch_->cargar_estado(f) : 0; }

  private:
    std::unique_ptr<nucleo::Charla> ch_;
    std::string aviso_;
    bool espec_ = true;
};

}  // namespace cece
